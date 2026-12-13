/* Host audio output: SDL3 playback stream fed from a ring of mixed sound frames.
 *
 * Timing model. The game's sound thread produces one 160-sample frame (4.8887 ms at 32728 Hz)
 * per loop iteration. aud_out_wait() blocks it until the ring holds less than the target
 * latency, so the sound thread runs exactly at the rate the audio device consumes samples
 * (no drift between the game's sound clock and the host clock). The SDL stream callback pulls
 * from the ring (SDL resamples 32728 Hz to the device rate) and wakes the sound thread.
 * Without a device (ALBW_AUDIO=0, no audio driver, open failure) frames are paced by
 * CLOCK_MONOTONIC at the 3DS frame period instead.
 *
 * env: ALBW_AUDIO=0            no device
 *      ALBW_AUDIO_LATENCY_MS   ring target (default 40 ms)
 *      ALBW_AUDIO_WAV=path      also write everything pushed to a 32728 Hz WAV (debugging)
 *      ALBW_AUDIO_STATS=1       once a second: device underruns, lowest ring level, sound-thread timing */
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include "fastround.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <SDL3/SDL.h>

#include "audio.h"

#define RING_FRAMES 16384   /* stereo sample frames (~0.5 s) */

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv;
static bool g_cv_init;
static float g_ring[RING_FRAMES * 2];
static size_t g_rd, g_count;     /* in stereo frames */
static size_t g_target = 1309;   /* 40 ms */
static SDL_AudioStream *g_stream;
static bool g_open;
static uint64_t g_underruns;
static struct timespec g_next;    /* wall-clock pacing */
static FILE *g_wav;
static uint32_t g_wav_frames;
/* ALBW_AUDIO_STATS (under g_mu): per-period counters, printed and reset by aud_out_stats_tick */
static int g_stats = -1;
static uint64_t g_st_underrun_ev, g_st_silent, g_st_cb;
static size_t g_st_min_level = (size_t)-1;
static uint64_t g_st_last_push_ns, g_st_max_gap_ns, g_st_max_enter_ns, g_st_max_frame_ns, g_st_frames;
static uint64_t g_st_t0_ns;
/* Master volume and background mute (layout.cfg volume / background_mute, set by the platform's
 * Esc menu): applied in the stream callback to every sample the device pulls. Plain atomics: the
 * callback never takes a game lock or waits for the sound thread, so neither can deadlock against
 * albw_ss_host_enter / leave. */
static int g_gain_milli = -1;   /* unconfigured; amplitude x 1000 thereafter */
static int g_muted;
static char g_dev_name[128];      /* playback device by name, "" = the system default (g_dev_mu) */
/* The stream's life (aud_out_open on the game thread that starts the sound, aud_out_set_device from
 * the Esc menu, aud_out_close): g_dev_mu, never taken by the callback, so destroying a stream (which
 * waits for a running callback) cannot deadlock; order g_dev_mu then g_mu. g_open is read by the
 * sound thread (aud_out_wait / _push) without a lock: atomic. g_started: aud_out_open reached the
 * device (SDL audio up, ALBW_AUDIO not 0), so a device switch may open a stream even after a failed one. */
static pthread_mutex_t g_dev_mu = PTHREAD_MUTEX_INITIALIZER;
#ifndef ALBW_ANDROID
static bool g_started;   /* Android: the system routes the one stream, no device switch */
#define OUT_STARTED(v) (g_started = (v))
#else
#define OUT_STARTED(v) ((void)0)
#endif

static void cv_init(void) {
    if (g_cv_init) return;
    pthread_condattr_t a;
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    pthread_cond_init(&g_cv, &a);
    pthread_condattr_destroy(&a);
    g_cv_init = true;
}

static void SDLCALL stream_cb(void *user, SDL_AudioStream *s, int additional, int total) {
    (void)user;
    (void)total;
    int need = additional / (int)(2 * sizeof(float));
    float tmp[512 * 2];
    int gm = __atomic_load_n(&g_muted, __ATOMIC_RELAXED) ? 0 : __atomic_load_n(&g_gain_milli, __ATOMIC_RELAXED);
    if (gm < 0) gm = 0; /* no full-volume startup before settings */
    float gain = (float)gm / 1000.0f;
    pthread_mutex_lock(&g_mu);
    g_st_cb++;
    if (g_count < g_st_min_level) g_st_min_level = g_count;
    while (need > 0) {
        int n = need > 512 ? 512 : need;
        int have = (int)(g_count < (size_t)n ? g_count : (size_t)n);
        for (int i = 0; i < have; i++) {
            tmp[2 * i] = g_ring[2 * g_rd];
            tmp[2 * i + 1] = g_ring[2 * g_rd + 1];
            g_rd = (g_rd + 1) % RING_FRAMES;
        }
        g_count -= (size_t)have;
        if (have < n) {
            memset(tmp + 2 * have, 0, (size_t)(n - have) * 2 * sizeof(float));
            g_underruns++;
            g_st_underrun_ev++;
            g_st_silent += (uint64_t)(n - have);
        }
        if (gm != 1000)
            for (int i = 0; i < 2 * n; i++) tmp[i] *= gain;
        SDL_PutAudioStreamData(s, tmp, n * (int)(2 * sizeof(float)));
        need -= n;
    }
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
}

static void wav_header(FILE *f, uint32_t frames) {
    uint32_t data = frames * 4, rate = AUD_RATE, br = AUD_RATE * 4;
    uint8_t h[44];
    memcpy(h, "RIFF", 4);
    uint32_t riff = 36 + data;
    memcpy(h + 4, &riff, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    uint32_t fmt_size = 16;
    uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
    memcpy(h + 16, &fmt_size, 4);
    memcpy(h + 20, &pcm, 2);
    memcpy(h + 22, &ch, 2);
    memcpy(h + 24, &rate, 4);
    memcpy(h + 28, &br, 4);
    memcpy(h + 32, &ba, 2);
    memcpy(h + 34, &bits, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data, 4);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
    fseek(f, 0, SEEK_END);
}

/* Unique, stable key (<= 127 bytes) for playback device ids[idx]: unique short names stay verbatim,
 * overlong names truncate identically across list and lookup, and duplicate names get " (2)", ...
 * (avoid '#' so layout.cfg comment filtering accepts the saved name). */
static void out_format_device_key(const SDL_AudioDeviceID *ids, int idx, char *out, size_t cap) {
    const char *nm = SDL_GetAudioDeviceName(ids[idx]);
    if (!nm || !*nm) {
        if (cap) out[0] = 0;
        return;
    }
    char base[128];
    snprintf(base, sizeof base, "%s", nm);
    int occ = 1;
    for (int j = 0; j < idx; j++) {
        const char *prev = SDL_GetAudioDeviceName(ids[j]);
        if (!prev || !*prev) continue;
        char pbase[128];
        snprintf(pbase, sizeof pbase, "%s", prev);
        if (!strcmp(pbase, base)) occ++;
    }
    if (occ == 1) {
        snprintf(out, cap, "%s", base);
        return;
    }
    char suf[24];
    int sl = snprintf(suf, sizeof suf, " (%d)", occ);
    size_t keep = cap > (size_t)sl + 1 ? cap - 1 - (size_t)sl : 0;
    size_t bl = strlen(base);
    if (bl > keep) bl = keep;
    memcpy(out, base, bl);
    snprintf(out + bl, cap - bl, "%s", suf);
}

/* If name ends with " (<digits>)", copy the base prefix into out and return 1. */
static int out_strip_dup_suffix(const char *name, char *out, size_t cap) {
    size_t len = strlen(name);
    if (len < 5 || name[len - 1] != ')') return 0;
    size_t i = len - 2;
    while (i > 0 && name[i] >= '0' && name[i] <= '9') i--;
    if (i == len - 2 || i < 2 || name[i] != '(' || name[i - 1] != ' ') return 0;
    size_t bl = i - 1;
    if (!bl || bl >= cap) return 0;
    memcpy(out, name, bl);
    out[bl] = 0;
    return 1;
}

/* the playback device named name ("" or not found: the system default) */
static SDL_AudioDeviceID out_find_device(const char *name) {
    SDL_AudioDeviceID r = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (!name[0]) return r;
    int n = 0;
    SDL_AudioDeviceID *ids = SDL_GetAudioPlaybackDevices(&n);
    for (int i = 0; ids && i < n; i++) {
        char key[128];
        out_format_device_key(ids, i, key, sizeof key);
        if (key[0] && !strcmp(key, name)) {
            r = ids[i];
            break;
        }
    }
    /* Graceful fallback when one of multiple identical endpoints was unplugged */
    if (r == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK && ids) {
        char prefix[128];
        if (out_strip_dup_suffix(name, prefix, sizeof prefix)) {
            size_t pl = strlen(prefix);
            for (int i = 0; i < n; i++) {
                const char *nm = SDL_GetAudioDeviceName(ids[i]);
                if (nm && !strncmp(nm, prefix, pl)) {
                    r = ids[i];
                    break;
                }
            }
        }
    }
    SDL_free(ids);
    if (r == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) fprintf(stderr, "audio: no device '%s', using the default\n", name);
    return r;
}

void aud_out_set_volume(float gain) {
    int g = (int)lrintf((gain < 0 ? 0 : gain > 1 ? 1 : gain) * 1000.0f);
    __atomic_store_n(&g_gain_milli, g, __ATOMIC_RELAXED);
}

void aud_out_set_mute(int on) { __atomic_store_n(&g_muted, on ? 1 : 0, __ATOMIC_RELAXED); }

int aud_out_list_devices(char (*names)[128], int max) {
    if (!SDL_WasInit(SDL_INIT_AUDIO)) return 0;
    int n = 0, k = 0;
    SDL_AudioDeviceID *ids = SDL_GetAudioPlaybackDevices(&n);
    for (int i = 0; ids && i < n && k < max; i++) {
        char key[128];
        out_format_device_key(ids, i, key, sizeof key);
        if (key[0]) snprintf(names[k++], 128, "%s", key);
    }
    SDL_free(ids);
    return k;
}

int aud_out_set_device(const char *name) {
    pthread_mutex_lock(&g_dev_mu);
    snprintf(g_dev_name, sizeof g_dev_name, "%s", name ? name : "");
#ifdef ALBW_ANDROID
    pthread_mutex_unlock(&g_dev_mu);
    return 0;   /* Android: the system routes the one stream */
#else
    if (!g_started) {   /* not open yet (or no sound at all): aud_out_open picks the name up */
        pthread_mutex_unlock(&g_dev_mu);
        return 0;
    }
    /* the callback takes g_mu only around the ring and never g_dev_mu: destroying the old stream
     * (which waits for a running callback) cannot deadlock. A stream lost by an earlier failed switch
     * (or a failed open) is simply opened again. */
    if (g_stream) SDL_DestroyAudioStream(g_stream);
    SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, AUD_RATE};
    SDL_AudioDeviceID dev = out_find_device(g_dev_name);
    g_stream = SDL_OpenAudioDeviceStream(dev, &spec, stream_cb, NULL);
    if (!g_stream && dev != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
        dev = SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;   /* the chosen one failed: the default */
        g_stream = SDL_OpenAudioDeviceStream(dev, &spec, stream_cb, NULL);
    }
    if (!g_stream) {
        fprintf(stderr, "audio: cannot reopen the playback device: %s (no sound)\n", SDL_GetError());
        __atomic_store_n(&g_open, false, __ATOMIC_RELEASE);   /* aud_out_wait paces by the clock from here */
        pthread_mutex_lock(&g_mu);
        pthread_cond_broadcast(&g_cv);   /* a sound thread waiting for room: wake it to see that */
        pthread_mutex_unlock(&g_mu);
        pthread_mutex_unlock(&g_dev_mu);
        return -1;
    }
    /* VR must never emit a full-gain startup burst while the persistent
       owner volume is still loading. Stock keeps its original default.
       Compare-exchange cannot overwrite an already applied user gain. */
    int unset=-1;
    int fallback=getenv("ALBW_DVR_RING_PID") ? 0 : 1000;
    __atomic_compare_exchange_n(&g_gain_milli,&unset,fallback,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED);
    SDL_ResumeAudioStreamDevice(g_stream);
    __atomic_store_n(&g_open, true, __ATOMIC_RELEASE);
    fprintf(stderr, "audio: playback device %s\n",
            dev != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK ? g_dev_name : "(system default)");
    pthread_mutex_unlock(&g_dev_mu);
    return 0;
#endif
}

bool aud_out_open(void) {
    pthread_mutex_lock(&g_mu);
    cv_init();
    pthread_mutex_unlock(&g_mu);
    const char *lat = getenv("ALBW_AUDIO_LATENCY_MS");
    if (lat && atoi(lat) > 0) g_target = (size_t)atoi(lat) * AUD_RATE / 1000;
    if (g_target < AUD_FRAME) g_target = AUD_FRAME;
    if (g_target > RING_FRAMES - 2 * AUD_FRAME) g_target = RING_FRAMES - 2 * AUD_FRAME;
    const char *wav = getenv("ALBW_AUDIO_WAV");
    if (wav && *wav && !g_wav) {
        g_wav = fopen(wav, "wb");
        if (g_wav) wav_header(g_wav, 0);
    }
    clock_gettime(CLOCK_MONOTONIC, &g_next);
    const char *en = getenv("ALBW_AUDIO");
    if (en && strcmp(en, "0") == 0) return false;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        fprintf(stderr, "audio: SDL audio init failed: %s (no sound)\n", SDL_GetError());
        return false;
    }
    SDL_AudioSpec spec = {SDL_AUDIO_F32, 2, AUD_RATE};
    pthread_mutex_lock(&g_dev_mu);
    OUT_STARTED(true);
#ifdef ALBW_ANDROID
    /* Android: the device at its own rate (48 kHz), so SDL's stream is the one resampler; asked for
     * 32728 Hz, AAudio resampled a second time behind SDL (a tenth of a core on a Pixel 6) */
    {
        SDL_AudioSpec dev = {SDL_AUDIO_F32, 2, 48000};
        SDL_AudioDeviceID id = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dev);
        if (id) {
            g_stream = SDL_CreateAudioStream(&spec, NULL);
            if (g_stream && SDL_SetAudioStreamGetCallback(g_stream, stream_cb, NULL) && SDL_BindAudioStream(id, g_stream)) {
                SDL_ResumeAudioDevice(id);
            } else {
                if (g_stream) SDL_DestroyAudioStream(g_stream);
                g_stream = NULL;
                SDL_CloseAudioDevice(id);
            }
        }
    }
    if (!g_stream)
#endif
    {
        SDL_AudioDeviceID dev = out_find_device(g_dev_name);
        g_stream = SDL_OpenAudioDeviceStream(dev, &spec, stream_cb, NULL);
        if (!g_stream && dev != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK)   /* the chosen one failed: the default */
            g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, stream_cb, NULL);
    }
    if (!g_stream) {
        fprintf(stderr, "audio: no playback device: %s (no sound)\n", SDL_GetError());
        pthread_mutex_unlock(&g_dev_mu);
        return false;
    }
    /* VR must never emit a full-gain startup burst while the persistent
       owner volume is still loading. Stock keeps its original default.
       Compare-exchange cannot overwrite an already applied user gain. */
    int unset=-1;
    int fallback=getenv("ALBW_DVR_RING_PID") ? 0 : 1000;
    __atomic_compare_exchange_n(&g_gain_milli,&unset,fallback,0,__ATOMIC_RELAXED,__ATOMIC_RELAXED);
    SDL_ResumeAudioStreamDevice(g_stream);
    __atomic_store_n(&g_open, true, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_dev_mu);
    fprintf(stderr, "audio: SDL3 '%s', %d Hz stereo source, target latency %zu samples\n",
            SDL_GetCurrentAudioDriver(), AUD_RATE, g_target);
    return true;
}

void aud_out_close(void) {
    pthread_mutex_lock(&g_dev_mu);
    if (g_stream) {
        SDL_DestroyAudioStream(g_stream);
        g_stream = NULL;
    }
    if (g_open && g_underruns)
        fprintf(stderr, "audio: %llu device underruns\n", (unsigned long long)g_underruns);
    __atomic_store_n(&g_open, false, __ATOMIC_RELEASE);
    OUT_STARTED(false);
    pthread_mutex_lock(&g_mu);
    if (g_cv_init) pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
    pthread_mutex_unlock(&g_dev_mu);
    if (g_wav) {
        wav_header(g_wav, g_wav_frames);
        fclose(g_wav);
        g_wav = NULL;
    }
}

static void timespec_add_ns(struct timespec *t, long ns) {
    t->tv_nsec += ns;
    while (t->tv_nsec >= 1000000000L) {
        t->tv_nsec -= 1000000000L;
        t->tv_sec++;
    }
}

void aud_out_wait(void) {
    static double acc;
    static bool was_open;
    bool open = __atomic_load_n(&g_open, __ATOMIC_ACQUIRE);
    if (open) {
        was_open = true;
        pthread_mutex_lock(&g_mu);
        while (__atomic_load_n(&g_open, __ATOMIC_ACQUIRE) && g_count + AUD_FRAME > g_target) {
            struct timespec t;
            clock_gettime(CLOCK_MONOTONIC, &t);
            timespec_add_ns(&t, 50 * 1000 * 1000);   /* device stalled: still progress at 20 Hz */
            if (pthread_cond_timedwait(&g_cv, &g_mu, &t) == ETIMEDOUT) break;
        }
        open = __atomic_load_n(&g_open, __ATOMIC_ACQUIRE);
        pthread_mutex_unlock(&g_mu);
        if (open) return;
    }
    if (was_open) {
        /* transitioned from audio device to wall-clock pacing: rebase deadline to avoid catch-up bursts */
        clock_gettime(CLOCK_MONOTONIC, &g_next);
        acc = 0.0;
        was_open = false;
    }
    /* wall clock: one frame period = 160 / 32728.498 s */
    acc += (double)AUD_FRAME * 1.0e9 / (double)AUD_RATE_EXACT;
    long ns = (long)acc;
    acc -= (double)ns;
    timespec_add_ns(&g_next, ns);
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    if (now.tv_sec - g_next.tv_sec > 1) g_next = now;   /* stalled: do not catch up */
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &g_next, NULL) == EINTR) {
    }
}

static uint64_t mono_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

/* ALBW_AUDIO_STATS: the sound thread reports how long it waited to enter game code (save-state
 * hold) and how long the game's sound frame took; every ~1 s one line goes to stderr. */
void aud_out_stats_frame(uint64_t enter_ns, uint64_t frame_ns) {
    if (g_stats < 0) {
        const char *e = getenv("ALBW_AUDIO_STATS");
        g_stats = e && *e && strcmp(e, "0") != 0;
    }
    if (!g_stats) return;
    uint64_t now = mono_ns();
    char line[320];
    line[0] = 0;
    pthread_mutex_lock(&g_mu);   /* the device callback takes g_mu: format here, print after unlock */
    if (!g_st_t0_ns) g_st_t0_ns = now;
    if (g_st_last_push_ns && now - g_st_last_push_ns > g_st_max_gap_ns) g_st_max_gap_ns = now - g_st_last_push_ns;
    g_st_last_push_ns = now;
    if (enter_ns > g_st_max_enter_ns) g_st_max_enter_ns = enter_ns;
    if (frame_ns > g_st_max_frame_ns) g_st_max_frame_ns = frame_ns;
    g_st_frames++;
    if (now - g_st_t0_ns >= 1000000000ull) {
        snprintf(line, sizeof line,
                 "audio-stats: %.2f s %llu frames, %llu callbacks, %llu underruns (%llu silent samples), "
                 "min level %lld, level %zu, max push gap %.1f ms, max enter %.1f ms, max frame %.1f ms\n",
                 (double)(now - g_st_t0_ns) / 1e9, (unsigned long long)g_st_frames, (unsigned long long)g_st_cb,
                 (unsigned long long)g_st_underrun_ev, (unsigned long long)g_st_silent,
                 g_st_min_level == (size_t)-1 ? -1LL : (long long)g_st_min_level, g_count,
                 (double)g_st_max_gap_ns / 1e6, (double)g_st_max_enter_ns / 1e6, (double)g_st_max_frame_ns / 1e6);
        g_st_t0_ns = now;
        g_st_frames = g_st_cb = g_st_underrun_ev = g_st_silent = 0;
        g_st_min_level = (size_t)-1;
        g_st_max_gap_ns = g_st_max_enter_ns = g_st_max_frame_ns = 0;
    }
    pthread_mutex_unlock(&g_mu);
    if (line[0]) fwrite(line, 1, strlen(line), stderr);   /* not fputs (clang turns fprintf "%s" into it): the Windows loader lacks it */
}

void aud_out_push(const float *frame, int samples) {
    if (g_wav) {
        int16_t pcm[AUD_FRAME * 2 * 4];
        int n = samples > AUD_FRAME * 4 ? AUD_FRAME * 4 : samples;
        for (int i = 0; i < n * 2; i++) pcm[i] = (int16_t)lrintf(frame[i] * 32767.0f);
        fwrite(pcm, 4, (size_t)n, g_wav);
        g_wav_frames += (uint32_t)n;
    }
    if (!__atomic_load_n(&g_open, __ATOMIC_ACQUIRE)) return;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < samples; i++) {
        if (g_count >= RING_FRAMES) {   /* overflow: drop the oldest */
            g_rd = (g_rd + 1) % RING_FRAMES;
            g_count--;
        }
        size_t w = (g_rd + g_count) % RING_FRAMES;
        g_ring[2 * w] = frame[2 * i];
        g_ring[2 * w + 1] = frame[2 * i + 1];
        g_count++;
    }
    pthread_mutex_unlock(&g_mu);
}

int aud_write_wav(const char *path, const float *stereo, size_t frames, int rate) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint32_t data = (uint32_t)(frames * 4), r = (uint32_t)rate, br = (uint32_t)rate * 4,
             riff = 36 + data, fs = 16;
    uint16_t pcm = 1, ch = 2, ba = 4, bits = 16;
    fwrite("RIFF", 1, 4, f);
    fwrite(&riff, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fs, 4, 1, f);
    fwrite(&pcm, 2, 1, f);
    fwrite(&ch, 2, 1, f);
    fwrite(&r, 4, 1, f);
    fwrite(&br, 4, 1, f);
    fwrite(&ba, 2, 1, f);
    fwrite(&bits, 2, 1, f);
    fwrite("data", 1, 4, f);
    fwrite(&data, 4, 1, f);
    for (size_t i = 0; i < frames * 2; i++) {
        float x = stereo[i];
        x = x > 1.0f ? 1.0f : (x < -1.0f ? -1.0f : x);
        int16_t s = (int16_t)lrintf(x * 32767.0f);
        fwrite(&s, 2, 1, f);
    }
    fclose(f);
    return 0;
}
