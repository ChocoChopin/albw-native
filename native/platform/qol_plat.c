/* The SDL / GL side of the quality-of-life features (qol.h has the testable parts). #included by
 * platform.c after menu.c, so everything here lives in the save-state-excluded platform module.
 * Every function is noinline: plat_end_frame / plat_poll / menu_run call them, and their stack
 * frames must stay as save states recorded them.
 *
 *   background      layout.cfg background_pause / background_mute / background_input: pause the
 *                   game at the end of a frame while no window has focus (or the app is in the
 *                   background), mute the sound, let controllers keep driving it; focus loss also
 *                   drops hold-to-toggle latches and puts the controller light back to rest
 *   record / replay ALBW_RECORD=<file> writes each frame's input as a step script; ALBW_REPLAY=<file>
 *                   plays one back, and a "mark X Y Z" checkpoint that misses Link's position by more
 *                   than ALBW_REPLAY_TOL (default 0.5) stops the run. ALBW_RECORD_MARK=N (default 60,
 *                   0 = none) writes a checkpoint every N frames.
 *   controller light layout.cfg gamepad_led: red flash on damage, amber breathing at low health
 *   bug report      Esc > Support > Create bug report: bug-reports/albw-report-<time>/ next to the log
 *                   (report.txt, the logs, both screens as PNG); names of the user and the home
 *                   folder are replaced; nothing is uploaded
 *   startup timing  one "startup: rom .. ms, prewarm .. ms, first_frame .. ms" line on stderr
 *   durable files   stale "<file>.tmp" left by a crash between write and rename are removed */

/* builds without native/audio/output.c (the asset viewer, render tests): no sound to control */
__attribute__((weak, noinline)) void aud_out_set_volume(float gain) { (void)gain; }
__attribute__((weak, noinline)) void aud_out_set_mute(int on) { (void)on; }
__attribute__((weak, noinline)) int aud_out_list_devices(char (*names)[128], int max) {
    (void)names;
    (void)max;
    return 0;
}
__attribute__((weak, noinline)) int aud_out_set_device(const char *name) {
    (void)name;
    return 0;
}

static struct {
    int focused, app_bg;          /* a window has input focus; Android: the app is in the background */
    int muted;                    /* background mute applied */
    int hint_bg_input;            /* SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS as last set (-1 = never) */
    QolCursor cursor;             /* auto-hide mouse cursor while a controller is used (#84) */
    QolLed led;
    int led_live;                 /* this run changed a controller light (so it is put back to rest) */
    int led_retry_wait, led_retries;
    FILE *rec;                    /* ALBW_RECORD */
    QolRecorder recorder;
    long rec_mark_every, rec_frames, rec_last_frame;
    char *rp_text;                /* ALBW_REPLAY script */
    QolReplay rp;
    int rp_on, rp_has_cur;
    long rp_frames, rp_last_frame;
    QolFrame rp_cur;
    float rp_tol;
    uint64_t t_prewarm, t_first;
    int startup_printed;
} g_qol = {.focused = 1, .hint_bg_input = -1, .rec_last_frame = -1, .rp_last_frame = -1};

/* ROM header checks passed (native/sdk/fs.c calls this, on whichever thread opens the ROM; its weak
 * default does nothing). Microseconds in 32 bits: a plain atomic on every target (71 minutes). */
static uint32_t g_qol_rom_us;
__attribute__((noinline)) void plat_startup_mark_rom(void) {
    uint64_t us = SDL_GetTicksNS() / 1000u;
    uint32_t zero = 0, v = us > 0 && us < 0xFFFFFFFFu ? (uint32_t)us : 1u;
    __atomic_compare_exchange_n(&g_qol_rom_us, &zero, v, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}

static __attribute__((noinline)) void plat_qol_prewarm_done(void) {
    if (!g_qol.t_prewarm) g_qol.t_prewarm = SDL_GetTicksNS();
}

static __attribute__((noinline)) int qol_app_focused(void) {
    if (g_qol.app_bg) return 0;
    SDL_WindowFlags wf = win ? SDL_GetWindowFlags(win) : 0;
    SDL_WindowFlags bf = win_bottom ? SDL_GetWindowFlags(win_bottom) : 0;
    return ((wf & SDL_WINDOW_INPUT_FOCUS) && !(wf & SDL_WINDOW_MINIMIZED)) ||
           ((bf & SDL_WINDOW_INPUT_FOCUS) && !(bf & SDL_WINDOW_MINIMIZED));
}

/* ------------------------------------------------------------------ controller light */
static __attribute__((noinline)) void qol_led_to_rest(void) {
    if (g_qol.led_live) {
        qol_led_reset(&g_qol.led);
        qol_led_step(&g_qol.led, -1, -1, 0);   /* the resting colour */
        input_set_led(g_qol.led.rgb[0], g_qol.led.rgb[1], g_qol.led.rgb[2]);
        g_qol.led_live = 0;
    }
    g_qol.led_retry_wait = g_qol.led_retries = 0;
    qol_led_reset(&g_qol.led);   /* the next live colour is sent again */
}

static __attribute__((noinline)) void qol_led_frame(void) {
    if (!g_layout_cfg.gamepad_led || !g_qol.focused) {
        if (g_qol.led_live) qol_led_to_rest();
        g_qol.led_retry_wait = g_qol.led_retries = 0;
        return;
    }
    int max = albw_rumble_player_max_hp(), hp = max > 0 ? albw_rumble_player_hp() : -1;
    int send = qol_led_step(&g_qol.led, hp, max, hp > 0 && rumble_hooks_is_low_hp(hp, max));
    if (!send && g_qol.led_retry_wait > 0 && --g_qol.led_retry_wait == 0) send = 1;
    if (send) {
        int cap = 0;
        int ok = input_set_led_checked(g_qol.led.rgb[0], g_qol.led.rgb[1], g_qol.led.rgb[2], &cap);
        if (ok > 0) g_qol.led_live = 1;
        if (ok < cap && g_qol.led_retries < 5) {
            g_qol.led_retries++;
            g_qol.led_retry_wait = 60;   /* bounded 1 Hz retry after transient HID failure */
        } else {
            g_qol.led_retry_wait = 0;
            if (ok == cap) g_qol.led_retries = 0;
        }
    }
}

/* ------------------------------------------------------------------ cursor auto-hide */
static __attribute__((noinline)) void qol_cursor_apply(int hidden) {
#ifndef ALBW_ANDROID
    if (hidden) SDL_HideCursor();
    else SDL_ShowCursor();
#else
    (void)hidden;
#endif
}

static __attribute__((noinline)) void plat_qol_cursor_show(void) {
    if (qol_cursor_force_show(&g_qol.cursor)) qol_cursor_apply(0);
}

static int qol_cursor_suppressed(void) {
    return !g_qol.focused || g_layout_editing || g_layout_edit.mode != LAYOUT_EDIT_NONE ||
           g_slider_drag_mi >= 0 || g_scroll_drag;
}

static __attribute__((noinline)) void qol_cursor_event(const SDL_Event *e) {
#ifndef ALBW_ANDROID
    int changed = 0;
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        changed = qol_cursor_on_pad_button(&g_qol.cursor, qol_cursor_suppressed());
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        changed = qol_cursor_on_pad_axis(&g_qol.cursor, e->gaxis.value, qol_cursor_suppressed());
        break;
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
        if (!SDL_IsGamepad(e->jbutton.which))
            changed = qol_cursor_on_pad_button(&g_qol.cursor, qol_cursor_suppressed());
        break;
    case SDL_EVENT_JOYSTICK_HAT_MOTION:
        if (!SDL_IsGamepad(e->jhat.which) && e->jhat.value != SDL_HAT_CENTERED)
            changed = qol_cursor_on_pad_button(&g_qol.cursor, qol_cursor_suppressed());
        break;
    case SDL_EVENT_JOYSTICK_AXIS_MOTION:
        if (!SDL_IsGamepad(e->jaxis.which))
            changed = qol_cursor_on_pad_axis(&g_qol.cursor, e->jaxis.value, qol_cursor_suppressed());
        break;
    case SDL_EVENT_MOUSE_MOTION:
        changed = qol_cursor_on_mouse_motion(&g_qol.cursor, e->motion.xrel, e->motion.yrel,
                                             e->motion.which == SDL_TOUCH_MOUSEID);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        changed = qol_cursor_on_mouse_button(&g_qol.cursor, e->button.which == SDL_TOUCH_MOUSEID);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (e->wheel.x != 0.0f || e->wheel.y != 0.0f)
            changed = qol_cursor_on_mouse_button(&g_qol.cursor, e->wheel.which == SDL_TOUCH_MOUSEID);
        break;
    default:
        break;
    }
    if (changed) qol_cursor_apply(g_qol.cursor.hidden);
#else
    (void)e;
#endif
}

/* ------------------------------------------------------------------ background */
static __attribute__((noinline)) void plat_qol_bg_sync(void) {
    int focused = qol_app_focused();
    /* The VR headset is the primary display. Its controller must work
     * even when the auxiliary desktop mirror loses keyboard focus. */
    int vr=getenv("ALBW_DVR_RING_PID")!=NULL;
    int bg_input = vr || g_layout_cfg.bg_input;
    if (bg_input != g_qol.hint_bg_input) {
        SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS,
                                bg_input ? "1" : "0",vr?SDL_HINT_OVERRIDE:SDL_HINT_NORMAL);
        g_qol.hint_bg_input = bg_input;
    }
    input_set_bg_blocked(!focused && !bg_input);
    int mute = !focused && g_layout_cfg.bg_mute;
    if (mute != g_qol.muted) {
        aud_out_set_mute(mute);
        g_qol.muted = mute;
    }
    if (!focused) plat_qol_cursor_show();
    if (!focused && g_qol.focused && !vr) {   /* desktop focus lost: no latched input */
        input_toggle_reset();
        qol_led_to_rest();
    }
    if(vr&&focused!=g_qol.focused)
        fprintf(stderr,"DVR_FOCUS: f=%ld focused=%d controller_background=%d\n",g_plat_frames,focused,bg_input);
    g_qol.focused = focused;
}

static __attribute__((noinline)) void plat_qol_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_WINDOW_FOCUS_GAINED: case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WINDOW_MINIMIZED: case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_SHOWN: case SDL_EVENT_WINDOW_HIDDEN:
        plat_qol_bg_sync();
        break;
    case SDL_EVENT_DID_ENTER_BACKGROUND:
        g_qol.app_bg = 1;
        plat_qol_bg_sync();
        break;
    case SDL_EVENT_WILL_ENTER_FOREGROUND: case SDL_EVENT_DID_ENTER_FOREGROUND:
        g_qol.app_bg = 0;
        plat_qol_bg_sync();
        break;
    case SDL_EVENT_GAMEPAD_ADDED: case SDL_EVENT_GAMEPAD_REMOVED:
        g_qol.led_retry_wait = g_qol.led_retries = 0;
        qol_led_reset(&g_qol.led);   /* a new controller gets the colour on the next frame */
        break;
    default:
        qol_cursor_event(e);
        break;
    }
}

/* input topology and release events handled live during background pause so controller hotplug,
 * remaps, and key/button releases are never dropped by a full replay buffer */
static int qol_is_input_bookkeeping(Uint32 t) {
    return t == SDL_EVENT_KEY_UP || t == SDL_EVENT_GAMEPAD_BUTTON_UP || t == SDL_EVENT_GAMEPAD_ADDED ||
           t == SDL_EVENT_GAMEPAD_REMOVED || t == SDL_EVENT_GAMEPAD_REMAPPED || t == SDL_EVENT_JOYSTICK_ADDED ||
           t == SDL_EVENT_JOYSTICK_REMOVED;
}

/* events kept through a background pause and put back afterwards: window / display / audio changes
 * and mouse releases; window/display events coalesce by (type, id) so geometry streams cannot fill
 * the buffer */
static int qol_keep_event(Uint32 t) {
    if (t == SDL_EVENT_WINDOW_MOUSE_ENTER || t == SDL_EVENT_WINDOW_MOUSE_LEAVE || t == SDL_EVENT_WINDOW_EXPOSED)
        return 0;
    return t == SDL_EVENT_QUIT || (t >= SDL_EVENT_DISPLAY_FIRST && t <= SDL_EVENT_DISPLAY_LAST) ||
           (t >= SDL_EVENT_WINDOW_FIRST && t <= SDL_EVENT_WINDOW_LAST) || t == SDL_EVENT_MOUSE_BUTTON_UP ||
           t == SDL_EVENT_AUDIO_DEVICE_ADDED || t == SDL_EVENT_AUDIO_DEVICE_REMOVED;
}

/* the game waits here, between two frames, until a window has focus again. Nothing is locked: the
 * sound thread keeps running (muted), so it never waits on this one. */
static __attribute__((noinline)) void qol_bg_pause_wait(void) {
    SDL_Event keep[128];
    int nkeep = 0;
    fprintf(stderr, "background: paused (no window has focus)\n");
    plat_rumble_pause_set(RMB_PAUSE_FOCUS, 1);
    aud_out_set_mute(1);
    while (!g_quit_req) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            /* either window closed (separate windows send no SDL_EVENT_QUIT), as in plat_poll */
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) g_quit_req = 1;
            plat_qol_event(&e);
            if (qol_is_input_bookkeeping(e.type)) {
                input_handle_event(&e);
                continue;
            }
            if (!qol_keep_event(e.type)) continue;
            int replaced = 0;
            if (e.type >= SDL_EVENT_WINDOW_FIRST && e.type <= SDL_EVENT_WINDOW_LAST) {
                for (int i = 0; i < nkeep; i++)
                    if (keep[i].type == e.type && keep[i].window.windowID == e.window.windowID) {
                        keep[i] = e; replaced = 1; break;
                    }
            } else if (e.type >= SDL_EVENT_DISPLAY_FIRST && e.type <= SDL_EVENT_DISPLAY_LAST) {
                for (int i = 0; i < nkeep; i++)
                    if (keep[i].type == e.type && keep[i].display.displayID == e.display.displayID) {
                        keep[i] = e; replaced = 1; break;
                    }
            }
            if (!replaced && nkeep < (int)(sizeof keep / sizeof *keep)) keep[nkeep++] = e;
        }
        if (g_qol.focused || !g_layout_cfg.bg_pause) break;
        SDL_WaitEventTimeout(NULL, 100);   /* wakes on the next event, leaves it queued */
    }
    for (int i = 0; i < nkeep; i++) SDL_PushEvent(&keep[i]);
    g_qol.muted = -1;   /* re-applied below */
    plat_qol_bg_sync();
    plat_rumble_focus_sync();
    pace_restart();     /* the paused time is not late frames */
    fprintf(stderr, "background: resumed\n");
}

/* ------------------------------------------------------------------ record / replay */
static __attribute__((noinline)) void qol_rec_write(const char *line) {
    if (g_qol.rec && line[0]) fwrite(line, 1, strlen(line), g_qol.rec);
}

static __attribute__((noinline)) void qol_replay_stop(const char *why) {
    fprintf(stderr, "replay: %s\n", why);
    g_qol.rp_on = 0;
    g_qol.rp_has_cur = 0;
}

static __attribute__((noinline)) int plat_qol_replaying(void) { return g_qol.rp_on; }

static __attribute__((noinline)) void plat_qol_input(PlatInput *pi) {
    char line[200];
    if (g_qol.rp_on) {
        if (g_plat_frames != g_qol.rp_last_frame) {
            g_qol.rp_last_frame = g_plat_frames;
            QolFrame f;
            float want[3];
            for (;;) {
                int r = qol_replay_next(&g_qol.rp, &f, want);
                if (r == QOL_RP_MARK) {
                    const float *got = route_player_pos();
                    float d = 0;
                    if (!got) {
                        fprintf(stderr, "replay: diverged at line %ld (frame %ld): mark %.3f %.3f %.3f, no player\n",
                                g_qol.rp.step_line, g_qol.rp_frames, want[0], want[1], want[2]);
                        g_quit_req = 1;
                        g_qol.rp_on = 0;
                        g_qol.rp_has_cur = 0;
                        break;
                    }
                    if (qol_mark_diverged(want, got, g_qol.rp_tol, &d)) {
                        fprintf(stderr, "replay: diverged at line %ld (frame %ld): mark %.3f %.3f %.3f, Link at "
                                "%.3f %.3f %.3f (off by %.3f > %.3f)\n", g_qol.rp.step_line, g_qol.rp_frames, want[0],
                                want[1], want[2], got[0], got[1], got[2], d, g_qol.rp_tol);
                        g_quit_req = 1;
                        g_qol.rp_on = 0;
                        g_qol.rp_has_cur = 0;
                        break;
                    }
                    continue;
                }
                if (r == QOL_RP_FRAME) {
                    g_qol.rp_cur = f;
                    g_qol.rp_has_cur = 1;
                    g_qol.rp_frames++;
                } else if (r == QOL_RP_END) {
                    snprintf(line, sizeof line, "done after %ld frames; the controls are yours", g_qol.rp_frames);
                    qol_replay_stop(line);
                } else {
                    snprintf(line, sizeof line, "stopped: %s", g_qol.rp.err);
                    qol_replay_stop(line);
                    g_quit_req = 1;
                }
                break;
            }
        }
        if (g_qol.rp_on && g_qol.rp_has_cur) {
            const QolFrame *f = &g_qol.rp_cur;
            pi->held = f->held | (f->touch ? KEY_TOUCH : 0);
            pi->cpad_x = f->cx;
            pi->cpad_y = f->cy;
            pi->touch = f->touch;
            pi->touch_x = f->tx;
            pi->touch_y = f->ty;
        }
    }
    if (g_qol.rec && g_plat_frames != g_qol.rec_last_frame) {
        g_qol.rec_last_frame = g_plat_frames;
        /* a checkpoint before this frame's input: a replay compares it at the same point */
        if (g_qol.rec_mark_every > 0 && g_qol.rec_frames > 0 && g_qol.rec_frames % g_qol.rec_mark_every == 0) {
            const float *p = route_player_pos();
            if (p) {
                if (qol_rec_flush(&g_qol.recorder, line, sizeof line)) qol_rec_write(line);
                qol_format_mark(line, sizeof line, p[0], p[1], p[2]);
                qol_rec_write(line);
            }
        }
        QolFrame f = {pi->held & ~(uint32_t)KEY_TOUCH, pi->cpad_x, pi->cpad_y, (uint8_t)(pi->touch != 0),
                      (int16_t)pi->touch_x, (int16_t)pi->touch_y};
        if (qol_rec_push(&g_qol.recorder, &f, line, sizeof line)) qol_rec_write(line);
        if (++g_qol.rec_frames % 600 == 0) fflush(g_qol.rec);
    }
}

static __attribute__((noinline)) void qol_record_replay_init(void) {
    const char *rp = getenv("ALBW_REPLAY"), *rec = getenv("ALBW_RECORD");
    if (rp && *rp) {
        FILE *f = fopen(rp, "rb");
        long n = -1;
        if (f && !fseek(f, 0, SEEK_END)) n = ftell(f);
        if (f && n >= 0 && !fseek(f, 0, SEEK_SET) && (g_qol.rp_text = (char *)malloc((size_t)n + 1))) {
            size_t got = fread(g_qol.rp_text, 1, (size_t)n, f);
            g_qol.rp_text[got] = 0;
            qol_replay_init(&g_qol.rp, g_qol.rp_text);
            const char *tol = getenv("ALBW_REPLAY_TOL");
            g_qol.rp_tol = tol && atof(tol) > 0 ? (float)atof(tol) : 0.5f;
            g_qol.rp_on = 1;
            fprintf(stderr, "replay: %s (%zu bytes, mark tolerance %.3f)\n", rp, got, g_qol.rp_tol);
        } else {
            fprintf(stderr, "replay: cannot read %s\n", rp);
        }
        if (f) fclose(f);
    }
    if (rec && *rec) {
        g_qol.rec = fopen(rec, "w");
        if (!g_qol.rec) {
            fprintf(stderr, "record: cannot write %s\n", rec);
            return;
        }
        qol_rec_init(&g_qol.recorder);
        const char *me = getenv("ALBW_RECORD_MARK");
        g_qol.rec_mark_every = me && *me ? atol(me) : 60;
        fprintf(g_qol.rec, "# ALBW input recording: play it back with ALBW_REPLAY=<this file>\n");
        fprintf(stderr, "record: %s (a mark every %ld frames)\n", rec, g_qol.rec_mark_every);
    }
}

/* ------------------------------------------------------------------ bug report */
static uint32_t qol_png_crc_table[256];

static __attribute__((noinline)) uint32_t qol_png_crc(uint32_t c, const uint8_t *p, size_t n) {
    if (!qol_png_crc_table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            qol_png_crc_table[i] = v;
        }
    for (size_t i = 0; i < n; i++) c = qol_png_crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c;
}

static void qol_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static __attribute__((noinline)) void qol_png_chunk(FILE *f, const char *type, const uint8_t *d, size_t n) {
    uint8_t h[8];
    qol_be32(h, (uint32_t)n);
    memcpy(h + 4, type, 4);
    uint32_t c = qol_png_crc(0xFFFFFFFFu, h + 4, 4);
    c = qol_png_crc(c, d, n) ^ 0xFFFFFFFFu;
    fwrite(h, 1, 8, f);
    if (n) fwrite(d, 1, n, f);
    qol_be32(h, c);
    fwrite(h, 1, 4, f);
}

/* rgba: glReadPixels rows (bottom first). An RGB PNG with "stored" (uncompressed) deflate blocks:
 * no zlib needed; 0 = written */
static __attribute__((noinline)) int qol_write_png(const char *path, const uint8_t *rgba, int w, int h) {
    size_t row = 1 + (size_t)w * 3, raw_n = row * (size_t)h;
    size_t blocks = raw_n / 65535 + 1, z_n = 2 + raw_n + blocks * 5 + 4;
    uint8_t *raw = (uint8_t *)malloc(raw_n), *z = (uint8_t *)malloc(z_n);
    FILE *f = raw && z ? fopen(path, "wb") : NULL;
    if (!f) { free(raw); free(z); return -1; }
    for (int y = 0; y < h; y++) {
        uint8_t *o = raw + (size_t)y * row;
        const uint8_t *s = rgba + (size_t)(h - 1 - y) * w * 4;
        *o++ = 0;   /* filter: none */
        for (int x = 0; x < w; x++, s += 4) { *o++ = s[0]; *o++ = s[1]; *o++ = s[2]; }
    }
    size_t o = 0;
    z[o++] = 0x78; z[o++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_n; i++) { a = (a + raw[i]) % 65521u; b = (b + a) % 65521u; }
    size_t left = raw_n, at = 0;
    do {
        size_t n = left > 65535 ? 65535 : left;
        z[o++] = left == n;   /* BFINAL on the last block, BTYPE 00 = stored */
        z[o++] = (uint8_t)n; z[o++] = (uint8_t)(n >> 8);
        z[o++] = (uint8_t)~n; z[o++] = (uint8_t)(~n >> 8);
        memcpy(z + o, raw + at, n);
        o += n; at += n; left -= n;
    } while (left);
    qol_be32(z + o, (b << 16) | a);
    o += 4;
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    uint8_t ihdr[13];
    qol_be32(ihdr, (uint32_t)w);
    qol_be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = ihdr[11] = ihdr[12] = 0;   /* 8-bit RGB */
    fwrite(sig, 1, 8, f);
    qol_png_chunk(f, "IHDR", ihdr, 13);
    qol_png_chunk(f, "IDAT", z, o);
    qol_png_chunk(f, "IEND", NULL, 0);
    int bad = ferror(f);
    if (fclose(f)) bad = 1;
    free(raw);
    free(z);
    return bad ? -1 : 0;
}

/* the user's home folder and name, as they appear in paths and logs, and what replaces them */
typedef struct {
    const char *secret[6], *repl[6];
    char home_fwd[512];
    int n;
} QolRedactSet;

static __attribute__((noinline)) void qol_redact_set(QolRedactSet *s) {
    memset(s, 0, sizeof *s);
    const char *home = getenv("HOME"), *prof = getenv("USERPROFILE"), *u = getenv("USER"), *un = getenv("USERNAME");
    if (!u || !*u) u = getenv("LOGNAME");
    if (prof && strlen(prof) > 3) {
        s->secret[s->n] = prof; s->repl[s->n++] = "%USERPROFILE%";
        snprintf(s->home_fwd, sizeof s->home_fwd, "%s", prof);
        for (char *c = s->home_fwd; *c; c++) if (*c == '\\') *c = '/';
        s->secret[s->n] = s->home_fwd; s->repl[s->n++] = "%USERPROFILE%";
    }
    if (home && strlen(home) > 1) { s->secret[s->n] = home; s->repl[s->n++] = "~"; }
    if (u && *u) { s->secret[s->n] = u; s->repl[s->n++] = "<user>"; }
    if (un && *un && (!u || strcmp(u, un))) { s->secret[s->n] = un; s->repl[s->n++] = "<user>"; }
}

static __attribute__((noinline)) int qol_write_redacted(const char *path, const char *text, const QolRedactSet *s) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    char *line_in = NULL, *line_out = NULL;
    size_t in_cap = 0, out_cap = 0;
    int bad = 0;
    const char *p = text;
    while (*p && !bad) {
        const char *nl = strchr(p, '\n');
        size_t chunk = nl ? (size_t)(nl - p) + 1 : strlen(p);
        if (chunk + 1 > in_cap) {
            size_t nc = chunk + 1024;
            char *nb = (char *)realloc(line_in, nc);
            if (!nb) { bad = 1; break; }
            line_in = nb; in_cap = nc;
        }
        /* worst case: 1-char username -> "<user>" (6x) or 4-char profile -> "%USERPROFILE%" (3.25x) */
        size_t need = chunk * 7 + 1024;
        if (need > out_cap) {
            char *nb = (char *)realloc(line_out, need);
            if (!nb) { bad = 1; break; }
            line_out = nb; out_cap = need;
        }
        memcpy(line_in, p, chunk);
        line_in[chunk] = 0;
        qol_redact(line_in, line_out, out_cap, s->secret, s->repl, s->n);
        size_t len = strlen(line_out);
        if (fwrite(line_out, 1, len, f) != len) bad = 1;
        p += chunk;
    }
    free(line_in);
    free(line_out);
    if (fclose(f)) bad = 1;
    return bad ? -1 : 0;
}

#define QOL_REPORT_LOG_MAX (8u << 20)
/* a log (its last 8 MB) into the report folder, redacted; 1 = copied */
static __attribute__((noinline)) int qol_copy_log(const char *src, const char *dst, const QolRedactSet *s) {
    FILE *f = fopen(src, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f), from = n > (long)QOL_REPORT_LOG_MAX ? n - (long)QOL_REPORT_LOG_MAX : 0;
    fseek(f, from, SEEK_SET);
    char *buf = n >= 0 ? (char *)malloc((size_t)(n - from) + 1) : NULL;
    size_t got = buf ? fread(buf, 1, (size_t)(n - from), f) : 0;
    fclose(f);
    if (!buf) return 0;
    buf[got] = 0;
    for (size_t i = 0; i < got; i++) if (!buf[i]) buf[i] = ' ';   /* stray NULs would end the text */
    int ok = qol_write_redacted(dst, buf, s) == 0;
    free(buf);
    return ok;
}

/* both game screens as the last frame left them (the menu is drawn over the window, not into them) */
static __attribute__((noinline)) int qol_report_shots(const char *dir) {
    if (!SDL_GL_GetCurrentContext()) return 0;
    int saved = 0;
    GLint prev_draw = 0, prev_read = 0;
    glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &prev_draw);
    glGetIntegerv(0x8CAA /* GL_READ_FRAMEBUFFER_BINDING */, &prev_read);
    for (int i = 0; i < 2; i++) {
        Target *t = &screens[i];
        if (!t->fbo || t->w <= 0 || t->h <= 0) continue;
        glBindFramebuffer(0x8CA8 /* GL_READ_FRAMEBUFFER */, t->fbo);
        if (glCheckFramebufferStatus(0x8CA8 /* GL_READ_FRAMEBUFFER */) != GL_FRAMEBUFFER_COMPLETE) continue;
        uint8_t *px = (uint8_t *)calloc((size_t)t->w * t->h, 4);
        if (!px) continue;
        (void)gl_err_drain();   /* earlier errors are not this read's */
        glReadPixels(0, 0, t->w, t->h, 0x1908 /*GL_RGBA*/, 0x1401 /*GL_UNSIGNED_BYTE*/, px);
        if (gl_err_drain() == 0 /* GL_NO_ERROR */) {
            char path[1200];
            snprintf(path, sizeof path, "%s/screen-%s.png", dir, i ? "bottom" : "top");
            if (!qol_write_png(path, px, t->w, t->h)) saved++;
        }
        free(px);
    }
    glBindFramebuffer(0x8CA9 /* GL_DRAW_FRAMEBUFFER */, (GLuint)prev_draw);
    glBindFramebuffer(0x8CA8 /* GL_READ_FRAMEBUFFER */, (GLuint)prev_read);
    return saved;
}

static __attribute__((noinline)) size_t qol_report_text(char *buf, size_t cap) {
    size_t o = 0;
#define QOL_PUT(...) do { int k_ = snprintf(buf + o, o < cap ? cap - o : 0, __VA_ARGS__); \
                          if (k_ > 0) o = o + (size_t)k_ < cap ? o + (size_t)k_ : cap - 1; } while (0)
    const char *ver = getenv("ALBW_VERSION"), *rev = getenv("ALBW_GIT_REV");
    const char *gv = (const char *)glGetString(GL_VENDOR), *gr = (const char *)glGetString(GL_RENDERER);
    const char *gl = (const char *)glGetString(GL_VERSION);
    int sv = SDL_GetVersion();
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    char when[40];
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tmv);
    QOL_PUT("ALBW native port bug report\n");
    QOL_PUT("Describe the problem in the issue: what you did, what happened, what you expected.\n");
    QOL_PUT("New issue: https://github.com/spacestate1/albw-native/issues/new (attach this folder as a zip)\n\n");
    QOL_PUT("created:   %s\n", when);
    QOL_PUT("version:   %s\n", ver && *ver ? ver : "dev");
    QOL_PUT("git rev:   %s\n", rev && *rev ? rev : "not recorded");
    QOL_PUT("built:     %s\n", __DATE__);
    QOL_PUT("platform:  %s, %d-bit", SDL_GetPlatform(), (int)(sizeof(void *) * 8));
#if defined(__x86_64__) || defined(__i386__)
    QOL_PUT(" x86");
#elif defined(__aarch64__) || defined(__arm__)
    QOL_PUT(" ARM");
#endif
    QOL_PUT("\nSDL:       %d.%d.%d\n", SDL_VERSIONNUM_MAJOR(sv), SDL_VERSIONNUM_MINOR(sv), SDL_VERSIONNUM_MICRO(sv));
    QOL_PUT("GPU:       %s | %s | %s\n", gv ? gv : "?", gr ? gr : "?", gl ? gl : "?");
    int ww = 0, wh = 0;
    if (win) SDL_GetWindowSizeInPixels(win, &ww, &wh);
    QOL_PUT("window:    %dx%d%s, layout %s, render scale %d\n", ww, wh, menu_fullscreen() ? " fullscreen" : "",
            layout_preset_key(g_layout_cfg.preset), g_layout_cfg.render_scale);
    QOL_PUT("frames:    %ld\n", g_plat_frames);
    int c = 0, r = 0;
    if (dbg_in_game() && dbg_area(&c, &r)) QOL_PUT("area:      %s room %d\n", dbg_courses[c].name, r);
    const float *p = route_player_pos();
    if (p) QOL_PUT("Link:      %.2f %.2f %.2f\n", p[0], p[1], p[2]);
    QOL_PUT("controllers: %d\n", in.controllers);
    QOL_PUT("\nchanged settings (value, then the default):\n");
    int any = 0, keep_pad = g_bind_pad;
    for (int i = 0; i < MI_BIND_BASE + 2 * IN_ACTION_COUNT; i++) {
        if (i >= MI_COUNT && i < MI_BIND_BASE) continue;
        int mi = i;
        if (i >= MI_BIND_BASE) {   /* bindings: the keyboard's, then the controller's (Controls shows one) */
            g_bind_pad = i - MI_BIND_BASE >= IN_ACTION_COUNT;
            mi = MI_BIND_BASE + (i - MI_BIND_BASE) % IN_ACTION_COUNT;
        }
        char def[96], lbl[96], val[160];
        if (!menu_item_modified(mi, def, sizeof def)) continue;
        UiRowSpec sp;
        memset(&sp, 0, sizeof sp);
        lbl[0] = val[0] = 0;
        menu_describe_row(mi, lbl, sizeof lbl, val, sizeof val, &sp);
        /* def is "Default: ..." already */
        QOL_PUT("  %s%s: %s%s%s%s\n", mi >= MI_BIND_BASE ? (g_bind_pad ? "controller " : "keyboard ") : "", lbl, val,
                def[0] ? " (" : "", def, def[0] ? ")" : "");
        any = 1;
    }
    g_bind_pad = keep_pad;
    if (!any) QOL_PUT("  none\n");
#undef QOL_PUT
    return o;
}

static __attribute__((noinline)) void plat_qol_report(void) {
    char base[1024], dir[1200], name[64], path[1300];
    const char *lf = log_file();
    if (lf) {
        snprintf(base, sizeof base, "%s", lf);
        for (char *c = base; *c; c++) if (*c == '\\') *c = '/';
        char *sl = strrchr(base, '/');
        if (sl) *sl = 0; else snprintf(base, sizeof base, ".");
    } else {
        const char *home = getenv("HOME"), *xs = getenv("XDG_STATE_HOME");
        if (xs && *xs) snprintf(base, sizeof base, "%s/albw-port", xs);
        else snprintf(base, sizeof base, "%s/.local/state/albw-port", home && *home ? home : ".");
    }
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    qol_report_name(name, sizeof name, tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min,
                    tmv.tm_sec);
    snprintf(dir, sizeof dir, "%s/bug-reports/%s", base, name);
    if (!SDL_CreateDirectory(dir)) {
        menu_set_note("Cannot create %s: %s", dir, SDL_GetError());
        ui_osd_toast("Bug Report", "Failed", 0, 1800);
        return;
    }
    QolRedactSet rs;
    qol_redact_set(&rs);
    fflush(stderr);
    size_t cap = 64 * 1024;
    char *text = (char *)malloc(cap);
    int ok = 0;
    if (text) {
        qol_report_text(text, cap);
        snprintf(path, sizeof path, "%s/report.txt", dir);
        ok = qol_write_redacted(path, text, &rs) == 0;
        free(text);
    }
    int logs = 0;
    if (lf) {
        char old[1100];
        snprintf(path, sizeof path, "%s/last-run.log", dir);
        logs += qol_copy_log(lf, path, &rs);
        snprintf(old, sizeof old, "%s.1", lf);
        snprintf(path, sizeof path, "%s/previous-run.log", dir);
        logs += qol_copy_log(old, path, &rs);
    }
    int shots = qol_report_shots(dir);
    fprintf(stderr, "bug report: %s (report.txt %s, %d logs, %d screenshots)\n", dir, ok ? "written" : "FAILED", logs,
            shots);
    if (!ok) {
        menu_set_note("Cannot write the report in %s", dir);
        ui_osd_toast("Bug Report", "Failed", 0, 1800);
        return;
    }
    char shown[1200];
    qol_redact(dir, shown, sizeof shown, rs.secret, rs.repl, rs.n);
    menu_set_note("Saved %s: attach it at github.com/spacestate1/albw-native/issues/new", shown);
    ui_osd_toast("Bug Report", "Saved", 1, 2200);
#ifndef ALBW_ANDROID
    char url[1300];
    snprintf(url, sizeof url, dir[1] == ':' ? "file:///%s" : "file://%s", dir);
    if (!SDL_OpenURL(url)) fprintf(stderr, "bug report: cannot open the folder: %s\n", SDL_GetError());
#endif
}

/* ------------------------------------------------------------------ save-state pictures */
/* slotN.state.png beside each state (qol.h "save-state thumbnails"): written when a save commits
 * (savestate.c calls albw_ss_committed after its rename), shown by the Esc menu's preview card while
 * the Slot / Save state / Load state row is selected. A picture is shown only when its tEXt digest
 * equals the FNV-1a 64 of the state file now in the slot. */
#include <fcntl.h>
#include <sys/stat.h>
#ifdef ALBW_PLAT_ZLIB
#include <zlib.h>
static int qol_zdeflate(uint8_t *d, size_t *dn, const uint8_t *s, size_t sn) {
    uLongf n = (uLongf)*dn;
    if (compress2(d, &n, s, (uLong)sn, 9) != Z_OK) return -1;
    *dn = (size_t)n;
    return 0;
}
static int qol_zinflate(uint8_t *d, size_t *dn, const uint8_t *s, size_t sn) {
    uLongf n = (uLongf)*dn;
    return uncompress(d, &n, s, (uLong)sn) == Z_OK && (size_t)n == *dn ? 0 : -1;
}
static const QolCodec g_qol_codec = {qol_zdeflate, qol_zinflate};
#else
static const QolCodec g_qol_codec = {NULL, NULL};   /* stored deflate blocks (no zlib in this build) */
#endif

#define QOL_SS_HDR 56   /* savestate.c FileHdr */
typedef struct {        /* a file, as cheaply as it can be told apart from another */
    int exists;
    long long size, mtime, mtime_ns, ino;   /* (the Windows loader's stat leaves ns and inode 0) */
    uint8_t hdr[QOL_SS_HDR];
    int hdr_n;
} QolFileId;

enum { QSP_NONE, QSP_EMPTY, QSP_BAD, QSP_HASHING, QSP_NOPNG, QSP_STALE, QSP_OK };
/* frames a load holds pictures off at most (a screen the loaded game never draws would else stop them) */
#define QOL_SSP_AFTER_LOAD_FRAMES 120
static struct {
    int after_load;     /* a state was loaded and the screens do not show the loaded game yet: frames left */
    struct { QolFileId id; uint64_t digest; int valid; } dig[SS_SLOTS_UI];   /* per-slot digest cache */
    int slot;           /* the slot the card shows (-1: none yet) */
    int state;          /* QSP_* */
    QolFileId sid, pid; /* the state and its picture as last validated */
    char info[96];      /* albw_ss_slot_info */
    GLuint tex[2];
    int tw[2], th[2];
    uint64_t next_check;
    FILE *hf;           /* a digest in progress (QOL_SSP_HASH_STEP bytes per menu frame) */
    uint64_t hacc;
} g_ssp = {.slot = -1};

static __attribute__((noinline)) int qol_ss_paths(int slot, char *state, size_t sn, char *png, size_t pn) {
    if (!albw_ss_slot_path || albw_ss_slot_path(slot, state, sn) != 0) return -1;
    int k = snprintf(png, pn, "%s.png", state);
    return k > 0 && (size_t)k < pn ? 0 : -1;
}

static __attribute__((noinline)) void qol_file_id(const char *path, QolFileId *id, int header) {
    struct stat st;
    memset(id, 0, sizeof *id);
    if (stat(path, &st) != 0) return;
    id->exists = 1;
    id->size = (long long)st.st_size;
    id->mtime = (long long)st.st_mtime;
    id->mtime_ns = (long long)st.st_mtim.tv_nsec;
    id->ino = (long long)st.st_ino;
    if (header) {
        FILE *f = fopen(path, "rb");
        if (f) {
            id->hdr_n = (int)fread(id->hdr, 1, sizeof id->hdr, f);
            fclose(f);
        }
    }
}

static int qol_file_id_eq(const QolFileId *a, const QolFileId *b) {
    return a->exists == b->exists && a->size == b->size && a->mtime == b->mtime && a->mtime_ns == b->mtime_ns &&
           a->ino == b->ino && a->hdr_n == b->hdr_n && !memcmp(a->hdr, b->hdr, (size_t)a->hdr_n);
}

static __attribute__((noinline)) void qol_ssp_textures_free(void) {
    for (int i = 0; i < 2; i++) {
        if (g_ssp.tex[i]) glDeleteTextures(1, &g_ssp.tex[i]);
        g_ssp.tex[i] = 0;
        g_ssp.tw[i] = g_ssp.th[i] = 0;
    }
}

/* the card shows nothing until it is validated again (a commit, a slot change, a GL reset) */
static __attribute__((noinline)) void qol_ssp_invalidate(void) {
    if (g_ssp.hf) fclose(g_ssp.hf);
    g_ssp.hf = NULL;
    qol_ssp_textures_free();
    g_ssp.state = QSP_NONE;
    g_ssp.next_check = 0;
}

/* native/sdk/gfx.c: both screens show the game's image, not a fill colour (1 in builds without it) */
__attribute__((weak)) int albw_gfx_screens_shown(void) { return 1; }

/* a state was loaded (plat_ss_loaded): reset controller light flash and hold off slot picture until the
 * loaded game shows its own frame */
static __attribute__((noinline)) void plat_qol_ss_loaded(void) {
    g_qol.led_retry_wait = g_qol.led_retries = 0;
    qol_led_reset(&g_qol.led);
    g_ssp.after_load = QOL_SSP_AFTER_LOAD_FRAMES;
}

/* ui_gl_reset (plat_shutdown, the context still current): the textures go with the UI's */
static __attribute__((noinline)) void plat_qol_gl_reset(void) { qol_ssp_invalidate(); }

/* one screen target, read back and shrunk to its thumbnail (rgb, rows top first); 0 = ok */
static __attribute__((noinline)) int qol_ss_read_screen(const Target *t, uint8_t **rgb, int *w, int *h) {
    *rgb = NULL;
    if (!t->fbo || t->w <= 0 || t->h <= 0) return -1;
    int th = t->h < QOL_THUMB_ROWS ? t->h : QOL_THUMB_ROWS, tw = qol_thumb_width(t->w, t->h);
    if (tw > t->w) tw = t->w;
    uint8_t *px = (uint8_t *)malloc((size_t)t->w * (size_t)t->h * 4), *out = (uint8_t *)malloc((size_t)tw * th * 3);
    if (!px || !out) { free(px); free(out); return -1; }
    GLint rfb = 0, pbo = 0, al = 4, rl = 0, sr = 0, sp = 0;
    (void)gl_err_drain();   /* earlier errors are not this read's */
    glGetIntegerv(0x8CAA /* READ_FRAMEBUFFER_BINDING */, &rfb);
    glGetIntegerv(0x88ED /* PIXEL_PACK_BUFFER_BINDING */, &pbo);
    glGetIntegerv(0x0D05 /* PACK_ALIGNMENT */, &al);
    glGetIntegerv(0x0D02 /* PACK_ROW_LENGTH */, &rl);
    glGetIntegerv(0x0D03 /* PACK_SKIP_ROWS */, &sr);
    glGetIntegerv(0x0D04 /* PACK_SKIP_PIXELS */, &sp);
    glBindFramebuffer(0x8CA8 /* READ_FRAMEBUFFER */, t->fbo);
    glBindBuffer(0x88EB /* PIXEL_PACK_BUFFER */, 0);
    glPixelStorei(0x0D05, 1);
    glPixelStorei(0x0D02, 0);
    glPixelStorei(0x0D03, 0);
    glPixelStorei(0x0D04, 0);
    glReadPixels(0, 0, t->w, t->h, 0x1908 /* RGBA */, 0x1401 /* UNSIGNED_BYTE */, px);
    int bad = gl_err_drain() != 0;
    glBindFramebuffer(0x8CA8, (GLuint)rfb);
    glBindBuffer(0x88EB, (GLuint)pbo);
    glPixelStorei(0x0D05, al);
    glPixelStorei(0x0D02, rl);
    glPixelStorei(0x0D03, sr);
    glPixelStorei(0x0D04, sp);
    /* GL rows are bottom first: shrinking commutes with the flip, so the small image is flipped */
    if (bad || qol_downscale_rgba(px, t->w, t->h, out, tw, th) != 0) { free(px); free(out); return -1; }
    free(px);
    size_t row = (size_t)tw * 3;
    uint8_t tmp[QOL_THUMB_MAX_W * 3];
    for (int y = 0; y < th / 2; y++) {
        memcpy(tmp, out + (size_t)y * row, row);
        memcpy(out + (size_t)y * row, out + (size_t)(th - 1 - y) * row, row);
        memcpy(out + (size_t)(th - 1 - y) * row, tmp, row);
    }
    *rgb = out;
    *w = tw;
    *h = th;
    return 0;
}

/* both screens as one PNG naming the state by digest; 0 = ok (*png malloc'd) */
static __attribute__((noinline)) int qol_ss_picture(uint64_t digest, uint8_t **png, size_t *pn) {
    uint8_t *s[2] = {NULL, NULL};
    int w[2] = {0, 0}, h[2] = {0, 0};
    for (int i = 0; i < 2; i++) qol_ss_read_screen(&screens[i], &s[i], &w[i], &h[i]);
    int cw = w[0] > w[1] ? w[0] : w[1], ch = h[0] + h[1], rc = -1;
    uint8_t *canvas = cw > 0 && ch > 0 ? (uint8_t *)calloc((size_t)cw * ch * 3, 1) : NULL;
    if (canvas) {
        QolThumbMeta m = {digest, {0, 0, 0, 0}, {0, 0, 0, 0}};
        int y = 0;
        for (int i = 0; i < 2; i++) {
            if (!s[i]) continue;
            QolRect r = {(cw - w[i]) / 2, y, w[i], h[i]};   /* the top over the bottom, each centred */
            for (int row = 0; row < h[i]; row++)
                memcpy(canvas + ((size_t)(y + row) * cw + r.x) * 3, s[i] + (size_t)row * w[i] * 3, (size_t)w[i] * 3);
            if (i == 0) m.top = r;
            else m.bottom = r;
            y += h[i];
        }
        char text[QOL_PNG_TEXT_MAX];
        if (qol_thumb_meta_format(text, sizeof text, &m) == 0)
            rc = qol_png_encode(canvas, cw, ch, QOL_THUMB_KEY, text, &g_qol_codec, png, pn);
    }
    free(canvas);
    free(s[0]);
    free(s[1]);
    return rc;
}

/* path written in place: exclusive <path>.tmp.<pid>.<seq>, synced, renamed over it (and folder synced); 0 = ok */
static __attribute__((noinline)) int qol_write_durable(const char *path, const uint8_t *d, size_t n) {
    static unsigned seq;
    unsigned pid = (unsigned)getpid();
    char tmp[4400];
    FILE *f = NULL;
    for (int tries = 0; tries < 64; tries++) {
        if (snprintf(tmp, sizeof tmp, "%s.tmp.%u.%u", path, pid, ++seq) >= (int)sizeof tmp) return -1;
        int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0666);
        if (fd >= 0) {
            f = fdopen(fd, "wb");
            if (!f) { close(fd); remove(tmp); return -1; }
            break;
        }
        if (errno != EEXIST) return -1;
    }
    if (!f) return -1;
    int ok = fwrite(d, 1, n, f) == n && qol_fsync_file(f) == 0;
    if (fclose(f)) ok = 0;
    if (ok) ok = rename(tmp, path) == 0;
    if (!ok) {
        remove(tmp);
        return -1;
    }
#ifndef ALBW_WINDOWS
    {   /* the rename itself on disk (Windows lx_rename uses MOVEFILE_WRITE_THROUGH) */
        char dir[4400];
        snprintf(dir, sizeof dir, "%s", path);
        char *sl = strrchr(dir, '/');
        if (sl) {
            *sl = 0;
            int fd = open(sl == dir ? "/" : dir, O_RDONLY);
            if (fd >= 0) {
                int r = fsync(fd), err = errno;
                close(fd);
                if (r != 0 && err != EINVAL && err != ENOTSUP
#if defined(EOPNOTSUPP) && EOPNOTSUPP != ENOTSUP
                    && err != EOPNOTSUPP
#endif
                    && err != EBADF && err != EROFS)
                    return -1;
            }
        }
    }
#endif
    return 0;
}

/* savestate.c: slot's state is on disk (do_save, after its rename): its picture beside it. Called on the
 * main thread inside albw_ss_frame_point, which runs after this frame's scanout into screens[] and
 * before anything changes them (composite, swap, resolution changes, the menu). */
__attribute__((noinline)) void albw_ss_committed(const char *path, const void *hdr, const void *payload) {
    albw_perf_ss_saved();   /* perf metrics: this frame saved a state (excluded, V) */
    uint64_t t0 = SDL_GetTicksNS(), pn = 0;
    memcpy(&pn, (const uint8_t *)hdr + 48, 8);   /* FileHdr.packed (little-endian, as written) */
    uint64_t digest = qol_fnv1a64(qol_fnv1a64(QOL_FNV64_INIT, hdr, QOL_SS_HDR), payload, (size_t)pn);
    char png_path[4400], sp[4300], pp[4400];
    if (snprintf(png_path, sizeof png_path, "%s.png", path) >= (int)sizeof png_path) return;
    int slot = -1;   /* which slot that is (savestate.c passes no slot: see albw_ss_committed there) */
    for (int i = 0; i < SS_SLOTS_UI && slot < 0; i++)
        if (qol_ss_paths(i, sp, sizeof sp, pp, sizeof pp) == 0 && !strcmp(sp, path)) slot = i;
    if (slot < 0 || g_ssp.slot == slot) qol_ssp_invalidate();
    /* the file is still this save (another instance may have replaced it since the rename): only then is
     * the digest its digest, and the picture its picture */
    QolFileId cur;
    qol_file_id(path, &cur, 1);
    int ours = cur.exists && cur.size == (long long)(QOL_SS_HDR + pn) && cur.hdr_n == QOL_SS_HDR &&
               !memcmp(cur.hdr, hdr, QOL_SS_HDR);
    if (slot >= 0 && slot < SS_SLOTS_UI) {   /* this run knows the new state's digest: no re-read */
        g_ssp.dig[slot].id = cur;
        g_ssp.dig[slot].digest = digest;
        g_ssp.dig[slot].valid = ours;
    }
    const char *why = NULL;
    uint8_t *png = NULL;
    size_t n = 0;
    if (!ours) {   /* the slot's picture, if any, is the other save's: leave it */
        fprintf(stderr, "savestate: no picture for %s: the file was replaced meanwhile\n", path);
        return;
    }
    if (g_ssp.after_load && !albw_gfx_screens_shown())   /* present_now cleared them to a fill colour */
        why = "the loaded game has not drawn both screens yet";
    else if (!ctx || SDL_GL_GetCurrentContext() != ctx) why = "no GL context on this thread";
    else if (qol_ss_picture(digest, &png, &n) != 0) why = "cannot read the screens";
    else if (qol_write_durable(png_path, png, n) != 0) why = "cannot write the file";
    free(png);
    if (why) {
        remove(png_path);   /* the old picture shows the old state: never shown with the new one */
        fprintf(stderr, "savestate: no picture for %s: %s\n", path, why);
        return;
    }
    fprintf(stderr, "savestate: picture %s (%zu KB, %.1f ms)\n", png_path, (n + 1023) / 1024,
            (double)(SDL_GetTicksNS() - t0) / 1e6);
}

/* the shown slot's picture, decoded and checked against digest, into two textures; 0 = ok */
static __attribute__((noinline)) int qol_ssp_load_picture(const char *png_path, uint64_t digest) {
    FILE *f = fopen(png_path, "rb");
    if (!f) return -1;
    uint8_t *buf = (uint8_t *)malloc(QOL_PNG_MAX_BYTES + 1);
    size_t n = buf ? fread(buf, 1, QOL_PNG_MAX_BYTES + 1, f) : 0;
    fclose(f);
    uint8_t *rgb = NULL;
    int w = 0, h = 0, rc;
    char text[QOL_PNG_TEXT_MAX + 1];
    QolThumbMeta m;
    rc = buf ? qol_png_decode(buf, n, &g_qol_codec, QOL_THUMB_KEY, &rgb, &w, &h, text, sizeof text) : QOL_PNG_EMEM;
    free(buf);
    if (rc != QOL_PNG_OK || qol_thumb_meta_parse(text, w, h, &m) != 0 || m.digest != digest) {
        if (rc != QOL_PNG_OK) fprintf(stderr, "savestate: %s unreadable (code %d)\n", png_path, rc);
        free(rgb);
        return -1;
    }
    qol_ssp_textures_free();
    GLint tex0 = 0, ub = 0, al = 4, rl = 0, sr = 0, sp = 0;
    glGetIntegerv(0x8069 /* TEXTURE_BINDING_2D */, &tex0);
    glGetIntegerv(0x88EF /* PIXEL_UNPACK_BUFFER_BINDING */, &ub);
    glGetIntegerv(0x0CF5 /* UNPACK_ALIGNMENT */, &al);
    glGetIntegerv(0x0CF2 /* UNPACK_ROW_LENGTH */, &rl);
    glGetIntegerv(0x0CF3 /* UNPACK_SKIP_ROWS */, &sr);
    glGetIntegerv(0x0CF4 /* UNPACK_SKIP_PIXELS */, &sp);
    glBindBuffer(0x88EC /* PIXEL_UNPACK_BUFFER */, 0);
    glPixelStorei(0x0CF5, 1);
    glPixelStorei(0x0CF2, 0);
    glPixelStorei(0x0CF3, 0);
    glPixelStorei(0x0CF4, 0);
    const QolRect *r[2] = {&m.top, &m.bottom};
    for (int i = 0; i < 2; i++) {
        if (r[i]->w <= 0) continue;
        uint8_t *px = (uint8_t *)malloc((size_t)r[i]->w * r[i]->h * 4);
        if (!px) continue;
        for (int y = 0; y < r[i]->h; y++) {   /* rows bottom first, as the screen targets hold them */
            const uint8_t *s = rgb + ((size_t)(r[i]->y + r[i]->h - 1 - y) * w + r[i]->x) * 3;
            uint8_t *d = px + (size_t)y * r[i]->w * 4;
            for (int x = 0; x < r[i]->w; x++, s += 3, d += 4) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255; }
        }
        glGenTextures(1, &g_ssp.tex[i]);
        glBindTexture(GL_TEXTURE_2D, g_ssp.tex[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, 0x813D /* TEXTURE_MAX_LEVEL */, 0);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, r[i]->w, r[i]->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        free(px);
        g_ssp.tw[i] = r[i]->w;
        g_ssp.th[i] = r[i]->h;
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint)tex0);
    glBindBuffer(0x88EC, (GLuint)ub);
    glPixelStorei(0x0CF5, al);
    glPixelStorei(0x0CF2, rl);
    glPixelStorei(0x0CF3, sr);
    glPixelStorei(0x0CF4, sp);
    free(rgb);
    return g_ssp.tex[0] || g_ssp.tex[1] ? 0 : -1;
}

/* the digest is known: the picture decides the card */
static __attribute__((noinline)) void qol_ssp_finish(const char *png_path, uint64_t digest) {
    qol_file_id(png_path, &g_ssp.pid, 0);
    if (!g_ssp.pid.exists) g_ssp.state = QSP_NOPNG;
    else g_ssp.state = qol_ssp_load_picture(png_path, digest) == 0 ? QSP_OK : QSP_STALE;
}

#define QOL_SSP_HASH_STEP (24u << 20)   /* bytes of a state hashed per menu frame */
#define QOL_SSP_RECHECK_NS 500000000ull

/* keeps the card's slot current: cheap checks every 500 ms, a full validation when anything changed */
static __attribute__((noinline)) void qol_ssp_refresh(int slot) {
    char state[4300], png[4400];
    uint64_t now = SDL_GetTicksNS();
    if (slot != g_ssp.slot) {
        qol_ssp_invalidate();
        g_ssp.slot = slot;
    }
    if (qol_ss_paths(slot, state, sizeof state, png, sizeof png) != 0) {
        g_ssp.state = QSP_EMPTY;
        return;
    }
    if (g_ssp.state == QSP_HASHING) {
        static uint8_t chunk[1u << 20];
        size_t done = 0, got = 0;
        while (done < QOL_SSP_HASH_STEP && (got = fread(chunk, 1, sizeof chunk, g_ssp.hf)) > 0) {
            g_ssp.hacc = qol_fnv1a64(g_ssp.hacc, chunk, got);
            done += got;
        }
        if (got > 0) return;   /* more next frame */
        int err = ferror(g_ssp.hf);
        fclose(g_ssp.hf);
        g_ssp.hf = NULL;
        QolFileId now_id;
        qol_file_id(state, &now_id, 1);
        if (err || !qol_file_id_eq(&now_id, &g_ssp.sid)) {   /* changed while it was read: again */
            g_ssp.state = QSP_NONE;
            return;
        }
        g_ssp.dig[slot].id = g_ssp.sid;
        g_ssp.dig[slot].digest = g_ssp.hacc;
        g_ssp.dig[slot].valid = 1;
        qol_ssp_finish(png, g_ssp.hacc);
        g_ssp.next_check = now + QOL_SSP_RECHECK_NS;
        return;
    }
    if (g_ssp.state != QSP_NONE && now < g_ssp.next_check) return;
    g_ssp.next_check = now + QOL_SSP_RECHECK_NS;
    QolFileId sid, pid;
    qol_file_id(state, &sid, 1);
    qol_file_id(png, &pid, 0);
    if (g_ssp.state != QSP_NONE && qol_file_id_eq(&sid, &g_ssp.sid) && qol_file_id_eq(&pid, &g_ssp.pid)) return;
    qol_ssp_invalidate();
    g_ssp.next_check = now + QOL_SSP_RECHECK_NS;
    g_ssp.sid = sid;
    g_ssp.pid = pid;
    g_ssp.info[0] = 0;
    if (!sid.exists) { g_ssp.state = QSP_EMPTY; return; }
    if (!albw_ss_slot_info || !albw_ss_slot_info(slot, g_ssp.info, sizeof g_ssp.info)) {
        g_ssp.state = QSP_BAD;
        return;
    }
    if (!pid.exists) { g_ssp.state = QSP_NOPNG; return; }   /* nothing to check the state against (yet) */
    if (g_ssp.dig[slot].valid && qol_file_id_eq(&g_ssp.dig[slot].id, &sid)) {
        qol_ssp_finish(png, g_ssp.dig[slot].digest);
        return;
    }
    if (!(g_ssp.hf = fopen(state, "rb"))) { g_ssp.state = QSP_BAD; return; }
    g_ssp.hacc = QOL_FNV64_INIT;
    g_ssp.state = QSP_HASHING;
}

/* the textured screen inside a framed rectangle, through the composite program (brightness,
 * contrast and colour vision as the game shows them) */
static __attribute__((noinline)) void qol_ssp_blit(GLuint tex, UiRect frame, int ww, int wh, float dp) {
    float bezel = 4.0f * dp;
    UiRect inner = {frame.x + bezel, frame.y + bezel, frame.w - bezel * 2.0f, frame.h - bezel * 2.0f};
    if (inner.w <= 2.0f || inner.h <= 2.0f) return;
    ui_round_rect(frame, 8.0f * dp, UI_COL_BEZEL);
    ui_round_rect_outline(frame, 8.0f * dp, 1.5f * dp, UI_COL_BORDER_HI);
    ui_flush();
    glUseProgram(blit_prog);
    pic_uniform(blit_pic_loc);
    glBindVertexArray(blit_vao);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    float rect[4] = {inner.x / (float)ww * 2.0f - 1.0f, 1.0f - (inner.y + inner.h) / (float)wh * 2.0f,
                     inner.w / (float)ww * 2.0f, inner.h / (float)wh * 2.0f};
    glUniform4fv(blit_rect_loc, 1, rect);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glUseProgram(g_ui_prog);
    glBindVertexArray(g_ui_vao);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_ui_font_tex);
    ui_round_rect_outline(inner, 3.0f * dp, 1.0f * dp, UI_COL_BORDER);
}

/* menu_draw: the preview card shows slot (0-based) instead of the live frame; row: 0 Slot, 1 Save, 2 Load,
 * -1 the card is not shown this menu frame (a digest in progress stops: its file is not held open) */
static __attribute__((noinline)) void plat_qol_slot_preview(const UiWorkspaceLayout *wl, int slot, int row) {
    if (row < 0) {
        if (g_ssp.hf) qol_ssp_invalidate();
        return;
    }
    if (wl->preview_card.w <= 0.0f || wl->preview_card.h <= 0.0f) return;
    qol_ssp_refresh(slot);
    float dp = wl->m.scale, ip = 10.0f * dp, head_h = 20.0f * dp;
    UiRect card = wl->preview_card;
    ui_round_rect(card, 10.0f * dp, UI_COL_SURFACE);
    ui_round_rect_outline(card, 10.0f * dp, 1.0f * dp, UI_COL_BORDER);

    /* badge: SLOT n Ã‚Â· date (older build), measured and clipped to the card */
    char badge_txt[128];
    int has = g_ssp.state == QSP_OK || g_ssp.state == QSP_NOPNG || g_ssp.state == QSP_STALE || g_ssp.state == QSP_HASHING;
    if (has && g_ssp.info[0]) snprintf(badge_txt, sizeof badge_txt, "SLOT %d \xc2\xb7 %s", slot + 1, g_ssp.info);
    else snprintf(badge_txt, sizeof badge_txt, "SLOT %d", slot + 1);
    float bpx = 10.5f * dp, maxw = card.w - ip * 2.0f;
    float bw = ui_text_width(badge_txt, bpx) + 16.0f * dp;
    if (bw > maxw) bw = maxw;
    UiRect badge = {card.x + ip, card.y + ip, bw, 18.0f * dp};
    ui_round_rect(badge, 5.0f * dp, UI_COL_GOLD_SOFT);
    ui_text_clipped_left(badge, 8.0f * dp, bpx, UI_COL_GOLD, badge_txt);

    UiRect note = wl->preview_note;
    UiRect area = {card.x + ip, card.y + ip + head_h, card.w - ip * 2.0f,
                   uid_maxf(note.y - (card.y + ip + head_h) - 6.0f * dp, 30.0f * dp)};
    if (g_ssp.state == QSP_OK) {
        /* the picture's own screens, stacked and centred, scaled together */
        float bezel = 4.0f * dp, sgap = 6.0f * dp;
        int n = (g_ssp.tex[0] != 0) + (g_ssp.tex[1] != 0);
        float mw = (float)(g_ssp.tw[0] > g_ssp.tw[1] ? g_ssp.tw[0] : g_ssp.tw[1]);
        float sh = (float)(g_ssp.th[0] + g_ssp.th[1]);
        float avail_h = area.h - bezel * 2.0f * (float)n - (n == 2 ? sgap : 0.0f), avail_w = area.w - bezel * 2.0f;
        float s = mw > 0 && sh > 0 ? uid_minf(avail_w / mw, avail_h / sh) : 0.0f;
        if (s > 0.0f) {
            float tot = sh * s + bezel * 2.0f * (float)n + (n == 2 ? sgap : 0.0f);
            float y = area.y + (area.h - tot) * 0.5f;
            for (int i = 0; i < 2; i++) {
                if (!g_ssp.tex[i]) continue;
                float fw = (float)g_ssp.tw[i] * s + bezel * 2.0f, fh = (float)g_ssp.th[i] * s + bezel * 2.0f;
                UiRect fr = {area.x + (area.w - fw) * 0.5f, y, fw, fh};
                qol_ssp_blit(g_ssp.tex[i], fr, wl->m.fb_w, wl->m.fb_h, dp);
                y += fh + sgap;
            }
        }
    } else {
        const char *t1 = "No picture";   /* QSP_NOPNG, QSP_STALE: no cause claimed (old save, skipped capture) */
        switch (g_ssp.state) {
        case QSP_EMPTY: t1 = "Empty slot"; break;
        case QSP_BAD: t1 = "Unreadable save state"; break;
        case QSP_HASHING: case QSP_NONE: t1 = "Checking\xe2\x80\xa6"; break;
        default: break;
        }
        UiRect inner = ui_fit_aspect(area, 400.0f / 240.0f);
        ui_round_rect(inner, 8.0f * dp, UI_COL_BEZEL);
        ui_round_rect_outline(inner, 8.0f * dp, 1.0f * dp, UI_COL_BORDER);
        UiRect l1 = {inner.x, inner.y + inner.h * 0.5f - 9.0f * dp, inner.w, 18.0f * dp};
        ui_text_centered_y(l1, 0, 0.0f, 13.0f * dp, UI_COL_INK_MUTED, t1);
    }

    /* what the selected row does to this slot, for the input in use */
    int pad = g_input_hint_kind == 1, touch = g_input_hint_kind == 2;
    int full = g_ssp.state != QSP_EMPTY && g_ssp.state != QSP_BAD;
    const char *ok_key = pad ? "A" : touch ? "Tap" : "Enter";
    char hint[128];
    if (g_search_on)   /* a search result jumps to its row (menu_search_jump): it neither saves nor loads */
        snprintf(hint, sizeof hint, "%s: show in File", ok_key);
    else if (row == 0)
        snprintf(hint, sizeof hint, "%s: change slot", pad ? "D-pad Left / Right" : touch ? "Tap" : "Left / Right");
    else if (row == 1)
        snprintf(hint, sizeof hint, "%s: save here%s", ok_key, full || g_ssp.state == QSP_BAD ? " (replaces this slot)" : "");
    else if (full)
        snprintf(hint, sizeof hint, "%s: load this state", ok_key);
    else
        snprintf(hint, sizeof hint, "Nothing to load");
    if (note.w > 20.0f) ui_text_clipped_left(note, 0.0f, 11.5f * dp, UI_COL_INK_MUTED, hint);
}

/* ------------------------------------------------------------------ ALBW_QOL_SCRIPT (debug) */
/* ALBW_QOL_SCRIPT="step;step;..." drives the Esc menu for tests (save-state previews), one step at a
 * time on game frames (plat_qol_frame) and menu frames (after menu_draw):
 *   wait N        N frames          menu          open the Esc menu (as Esc: Support while the update toast is up)
 *   row NAME      select slot / save / load / resume / upd_later / upd_skip (its section, or the search result)
 *   slot N        save-state slot 1..10            search TEXT   settings search for TEXT
 *   cvd off|protan|deutan|tritan   bright N   contrast N   (picture settings, not saved)
 *   input kb|pad|touch  hint style  activate      Enter on the row   close   close the menu
 *   key F6|F7|F8  press a key       shot NAME     the menu window as ALBW_SHOT_DIR/NAME.png (menu only)
 *   rescale N     Resolution N x at the next frame end (with "key F6" in the same step run: the save
 *                 and the change fall in one plat_end_frame, the save first)
 *   quit          end the run */
static struct {
    char *text, *at;
    long wait;
    int done;
} g_qs;

static __attribute__((noinline)) void qol_script_shot(const char *name, int fb_w, int fb_h) {
    const char *dir = getenv("ALBW_SHOT_DIR");
    char path[1200];
    snprintf(path, sizeof path, "%s/%s.png", dir && *dir ? dir : ".", name);
    uint8_t *px = fb_w > 0 && fb_h > 0 ? (uint8_t *)malloc((size_t)fb_w * fb_h * 4) : NULL;
    if (!px) return;
    ui_flush();
    GLint rfb = 0, al = 4;
    glGetIntegerv(0x8CAA /* READ_FRAMEBUFFER_BINDING */, &rfb);
    glGetIntegerv(0x0D05 /* PACK_ALIGNMENT */, &al);
    glBindFramebuffer(0x8CA8 /* READ_FRAMEBUFFER */, 0);   /* the window's back buffer, before the swap */
    glPixelStorei(0x0D05, 1);
    glReadPixels(0, 0, fb_w, fb_h, 0x1908 /* RGBA */, 0x1401 /* UNSIGNED_BYTE */, px);
    glPixelStorei(0x0D05, al);
    glBindFramebuffer(0x8CA8, (GLuint)rfb);
    int rc = qol_write_png(path, px, fb_w, fb_h);   /* GL rows, as the bug report's screens */
    fprintf(stderr, "qol script: shot %s%s\n", path, rc ? " FAILED" : "");
    free(px);
}

static __attribute__((noinline)) int qol_script_row(int mi) {
    int items[UI_MAX_VISIBLE_ROWS], n, s, r;
    if (g_search_on) {
        n = menu_collect_items(g_menu_cur, items, UI_MAX_VISIBLE_ROWS);
        for (int i = 0; i < n; i++)
            if (items[i] == mi) { g_menu_sel = i; return 0; }
        return -1;
    }
    if (!menu_find_item(mi, &s, &r)) return -1;
    g_menu_cur = s;
    g_menu_sel = r;
    g_menu_ensured_sec = -1;
    return 0;
}

/* runs steps until one waits; in_menu: called after menu_draw (fb_w x fb_h is the menu window) */
static __attribute__((noinline)) void plat_qol_script(int in_menu, int fb_w, int fb_h) {
    if (g_qs.done) return;
    if (!g_qs.text) {
        const char *e = getenv("ALBW_QOL_SCRIPT");
        size_t len = e ? strlen(e) : 0;   /* (no strdup: the Windows loader does not provide it) */
        if (!len || !(g_qs.text = (char *)malloc(len + 1))) { g_qs.done = 1; return; }
        memcpy(g_qs.text, e, len + 1);
        g_qs.at = g_qs.text;
    }
    if (g_qs.wait > 0) { g_qs.wait--; return; }
    int ran = 0;   /* steps run in this call: a shot after them waits for the menu drawn with them */
    while (*g_qs.at) {
        char step[200];
        size_t k = strcspn(g_qs.at, ";");
        snprintf(step, sizeof step, "%.*s", (int)(k < sizeof step - 1 ? k : sizeof step - 1), g_qs.at);
        char *arg = strchr(step, ' ');
        if (arg) *arg++ = 0;
        if (!arg) arg = step + strlen(step);
        if (!strcmp(step, "shot") && (!in_menu || ran)) return;   /* waits for the next menu_draw */
        ran = 1;
        g_qs.at += k + (g_qs.at[k] == ';');
        fprintf(stderr, "qol script: %s %s\n", step, arg);
        if (!strcmp(step, "wait")) { g_qs.wait = atol(arg); return; }
        else if (!strcmp(step, "menu")) {
            if (!g_menu_open) {
                g_menu_cur = 0; g_menu_sel = 0; g_menu_open = 1; g_menu_note[0] = 0;
                menu_update_opened();   /* as Esc does: the update toast is up, start at Support */
                plat_qol_menu_opened();
            }
            return;   /* the menu opens at this frame's end */
        } else if (!strcmp(step, "row")) {
            int mi = !strcmp(arg, "slot") ? MI_SS_SLOT : !strcmp(arg, "save") ? MI_SS_SAVE :
                     !strcmp(arg, "load") ? MI_SS_LOAD : !strcmp(arg, "upd_later") ? MI_UPD_LATER :
                     !strcmp(arg, "upd_skip") ? MI_UPD_SKIP : MI_RESUME;
            if (qol_script_row(mi)) fprintf(stderr, "qol script: row %s not shown\n", arg);
        } else if (!strcmp(step, "slot")) {
            int s = atoi(arg) - 1;
            if (s >= 0 && s < SS_SLOTS_UI) g_ss_slot = s;
        } else if (!strcmp(step, "search")) {
            menu_search_open(1);
            snprintf(g_search_q, sizeof g_search_q, "%s", arg);
            SDL_StopTextInput(menu_window());
        } else if (!strcmp(step, "cvd")) {
            for (int c = 0; c < LAYOUT_CVD_COUNT; c++)
                if (!strcmp(arg, layout_cvd_key(c))) g_layout_cfg.cvd = c;
        } else if (!strcmp(step, "bright")) g_layout_cfg.brightness = atoi(arg);
        else if (!strcmp(step, "contrast")) g_layout_cfg.contrast = atoi(arg);
        else if (!strcmp(step, "input")) g_input_hint_kind = !strcmp(arg, "pad") ? 1 : !strcmp(arg, "touch") ? 2 : 0;
        else if (!strcmp(step, "rescale")) g_want_render_scale = atoi(arg);   /* applied at the next frame end */
        else if (!strcmp(step, "activate")) {
            int items[UI_MAX_VISIBLE_ROWS], n = menu_collect_items(g_menu_cur, items, UI_MAX_VISIBLE_ROWS);
            if (g_menu_open && g_menu_sel >= 0 && g_menu_sel < n) menu_activate(items[g_menu_sel], 1);
            return;
        } else if (!strcmp(step, "close")) { g_menu_open = 0; return; }
        else if (!strcmp(step, "key")) {
            SDL_Keycode key = !strcmp(arg, "F6") ? SDLK_F6 : !strcmp(arg, "F7") ? SDLK_F7 : SDLK_F8;
            SDL_Event ev;
            memset(&ev, 0, sizeof ev);
            ev.type = SDL_EVENT_KEY_DOWN;
            ev.key.key = key;
            ev.key.down = true;
            ev.key.windowID = win ? SDL_GetWindowID(win) : 0;
            SDL_PushEvent(&ev);
            ev.type = SDL_EVENT_KEY_UP;
            ev.key.down = false;
            SDL_PushEvent(&ev);
            return;
        } else if (!strcmp(step, "shot")) {
            qol_script_shot(arg, fb_w, fb_h);
            return;
        } else if (!strcmp(step, "quit")) {
            g_quit_req = 1;
            g_menu_open = 0;
            g_qs.done = 1;
            return;
        } else fprintf(stderr, "qol script: unknown step %s\n", step);
    }
    g_qs.done = 1;
}

/* menu_draw's last step (the menu window, before its swap) */
static __attribute__((noinline)) void plat_qol_menu_drawn(int fb_w, int fb_h) { plat_qol_script(1, fb_w, fb_h); }

/* ------------------------------------------------------------------ lifecycle */
#ifdef ALBW_WINDOWS
typedef struct {
    const char *prefix;
    size_t plen;
    unsigned my_pid;
    time_t now;
    int removed;
} QolWinTmpSweep;

static SDL_EnumerationResult SDLCALL qol_win_tmp_cb(void *ud, const char *dirname, const char *fname) {
    QolWinTmpSweep *sw = (QolWinTmpSweep *)ud;
    if (strncmp(fname, sw->prefix, sw->plen) != 0) return SDL_ENUM_CONTINUE;
    const char *suf = fname + sw->plen;
    if (!(*suf >= '0' && *suf <= '9')) return SDL_ENUM_CONTINUE;
    char *end;
    unsigned long pid = strtoul(suf, &end, 10);
    if (!pid || (unsigned)pid == sw->my_pid || *end != '.') return SDL_ENUM_CONTINUE;
    end++;
    if (!(*end >= '0' && *end <= '9')) return SDL_ENUM_CONTINUE;
    while (*end >= '0' && *end <= '9') end++;
    if (*end) return SDL_ENUM_CONTINUE;
    char full[4600];
    if (snprintf(full, sizeof full, "%s%s", dirname, fname) < (int)sizeof full && qol_tmp_is_aged(full, sw->now) &&
        remove(full) == 0)
        sw->removed++;
    return SDL_ENUM_CONTINUE;
}
#endif

static __attribute__((noinline)) void qol_clean_tmp(void) {
    static char files[2 * SS_SLOTS_UI][4300];
    const char *paths[2 + 2 * SS_SLOTS_UI];
    int n = 0;
    paths[n++] = layout_default_path();
    paths[n++] = input_config_path();
    for (int i = 0; i < SS_SLOTS_UI; i++) {   /* slotN.state.tmp and slotN.state.png.tmp */
        char *st = files[2 * i], *png = files[2 * i + 1];
        if (qol_ss_paths(i, st, sizeof files[0], png, sizeof files[0]) != 0) continue;
        paths[n++] = st;
        paths[n++] = png;
    }
    int removed = qol_remove_stale_tmp(paths, n);
#ifdef ALBW_WINDOWS
    time_t now = time(NULL);
    unsigned me = (unsigned)getpid();
    for (int i = 0; i < n; i++) {
        if (!paths[i] || !paths[i][0]) continue;
        char dir[4300];
        snprintf(dir, sizeof dir, "%s", paths[i]);
        for (char *c = dir; *c; c++) if (*c == '\\') *c = '/';
        char *sl = strrchr(dir, '/');
        const char *base = sl ? sl + 1 : dir;
        char prefix[300];
        int pl = snprintf(prefix, sizeof prefix, "%s.tmp.", base);
        if (pl <= 0 || pl >= (int)sizeof prefix) continue;
        if (sl) { if (sl == dir) sl[1] = 0; else *sl = 0; }
        else snprintf(dir, sizeof dir, ".");
        QolWinTmpSweep sw = {prefix, (size_t)pl, me, now, 0};
        SDL_EnumerateDirectory(dir, qol_win_tmp_cb, &sw);
        removed += sw.removed;
    }
#endif
    if (removed) fprintf(stderr, "startup: removed %d stale .tmp file%s (a write cut off by a crash)\n", removed,
                         removed == 1 ? "" : "s");
}

static __attribute__((noinline)) void plat_qol_init(void) {
    qol_clean_tmp();
    qol_cursor_init(&g_qol.cursor);
    aud_out_set_volume(qol_volume_gain(g_layout_cfg.volume));
    if (g_layout_cfg.audio_device[0]) aud_out_set_device(g_layout_cfg.audio_device);
    qol_led_reset(&g_qol.led);
    g_qol.focused = 1;
    if(getenv("ALBW_DVR_RING_PID"))g_layout_cfg.bg_input=1;
    plat_qol_bg_sync();
    qol_record_replay_init();
}

static __attribute__((noinline)) void plat_qol_menu_opened(void) {
    g_slot_preview_shown = 0;   /* set again by the first menu_draw */
    if (g_search_on) menu_search_open(0);
    input_toggle_reset();   /* a latched button does not stay down under the menu */
}

static __attribute__((noinline)) void qol_startup_frame(void) {
    uint64_t now = SDL_GetTicksNS();
    if (!g_qol.t_first) g_qol.t_first = now ? now : 1;
    /* printed once the shader prewarm (when it runs) has finished, or after ~10 s */
    if (g_qol.t_prewarm || g_plat_frames > 600 || now - g_qol.t_first > 10000000000ull) {
        char line[160];
        uint64_t rom = (uint64_t)__atomic_load_n(&g_qol_rom_us, __ATOMIC_RELAXED) * 1000u;
        qol_format_startup(line, sizeof line, 0, rom, g_qol.t_prewarm, g_qol.t_first);
        fprintf(stderr, "%s\n", line);
        g_qol.startup_printed = 1;
    }
}

static __attribute__((noinline)) void plat_qol_frame(void) {
    if (!g_qol.startup_printed) qol_startup_frame();
    /* focus from the windows' flags each frame: loops that drain events without plat_qol_event (the
     * shader prewarm, Name Entry) cannot leave a focus change unseen */
    plat_qol_bg_sync();
    if (qol_cursor_suppressed()) plat_qol_cursor_show();
    if (g_search_on && !g_menu_open) menu_search_open(0);
    if (g_layout_cfg.bg_pause && !g_qol.focused && !g_qol.rp_on && !g_quit_req) {
        const char *route = getenv("ALBW_ROUTE"), *qs = getenv("ALBW_QOL_SCRIPT");   /* scripted runs are not held up */
        if (!(route && *route) && !(qs && *qs)) qol_bg_pause_wait();
    }
    qol_led_frame();
    if (g_ssp.after_load) {   /* the loaded game's own frame is on both screens (or the frames ran out) */
        if (albw_gfx_screens_shown()) g_ssp.after_load = 0;
        else g_ssp.after_load--;
    }
    if (g_ssp.hf && !g_menu_open) qol_ssp_invalidate();   /* a digest left half done: start over next time */
    plat_qol_script(0, 0, 0);
}

static __attribute__((noinline)) void plat_qol_shutdown(void) {
    if (g_qol.rec) {
        char line[200];
        if (qol_rec_flush(&g_qol.recorder, line, sizeof line)) qol_rec_write(line);
        fclose(g_qol.rec);
        g_qol.rec = NULL;
        fprintf(stderr, "record: %ld frames written\n", g_qol.rec_frames);
    }
    plat_qol_cursor_show();
    qol_led_to_rest();
    free(g_qol.rp_text);
    g_qol.rp_text = NULL;
    g_qol.rp_on = 0;
    if (g_ssp.hf) fclose(g_ssp.hf);   /* the textures go in ui_gl_reset, with the context current */
    g_ssp.hf = NULL;
    free(g_qs.text);
    g_qs.text = NULL;
    g_qs.done = 1;
}
