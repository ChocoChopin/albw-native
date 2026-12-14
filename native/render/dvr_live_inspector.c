/* Bounded, explicit live candidate diagnostic. Never called from native draw,
 * swap or publication. A successful inspection does NOT admit an endpoint. */
#ifdef ALBW_WINDOWS
#include "dvr_command_native.h"
#include "dvr_stream_gl.h"
#include "../platform/platform.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* cdecl wrappers in the existing Windows ELF loader. Private WGL context and
 * GL dispatch live on this pthread for its entire lifetime. */
extern int dvr_private_gl_open(void);
extern void *dvr_private_gl_get_proc(const char *);
extern void dvr_private_gl_close(void);
static pthread_t inspector_thread;
static unsigned inspector_stop;
static int inspector_started;
static DvrStreamGlOptions inspector_options;

static int flag(const char *name) {
    const char *s=getenv(name);
    return s && !strcmp(s,"1");
}
static void nap(void) {
    const struct timespec delay={0,25000000};
    nanosleep(&delay,NULL);
}
static void *inspect_main(void *unused) {
    (void)unused;
    DvrStreamGl *gl=NULL;
    unsigned samples=0;
    uint64_t last_tick=0;
    while(!__atomic_load_n(&inspector_stop,__ATOMIC_ACQUIRE) && samples<8) {
        DvrCmdJournal *j=dvr_native_candidate_journal();
        if(!j) { nap(); continue; }
        if(!gl) {
            if(!dvr_private_gl_open()) {
                fprintf(stderr,"DVR_LIVE_INSPECT: private_context_unavailable\n"); break;
            }
            gl=dvr_stream_gl_create(dvr_private_gl_get_proc,&inspector_options);
            if(!gl) {
                fprintf(stderr,"DVR_LIVE_INSPECT: private_executor_unavailable\n");
                dvr_private_gl_close(); break;
            }
            fprintf(stderr,"DVR_LIVE_INSPECT: ready context=private scale=%u wide_rows=%u admission=none\n",
                    inspector_options.scale,inspector_options.wide_rows);
        }
        DvrCmdLease lease=DVR_CMD_LEASE_INIT;
        if(!dvr_cmd_acquire_candidate(j,&lease)) { nap(); continue; }
        const DvrCmdFrame *f=lease.current;
        if(f && (!last_tick || (f->tick.tick>last_tick && f->tick.tick-last_tick>=120))) {
            DvrStreamWalkStats stats={0};
            DvrStreamCandidateReport report={0};
            uint64_t start=plat_ticks_ns();
            DvrStreamFrameResult result=dvr_stream_gl_inspect_candidate(gl,j,&lease,300000,&stats,&report);
            uint64_t elapsed=plat_ticks_ns()-start;
            const DvrCmdLocation *loc=&report.cursor.location;
            last_tick=f->tick.tick;
            fprintf(stderr,"DVR_LIVE_INSPECT: tick=%llu scene=%llu cut=%llu events=%u bytes=%u flags=%u result=%u "
                    "occurrence=%llu parent=%llu source=%llu cursor=%u/%u/%u event=%u walk=%u key=%llu "
                    "dependency=%llu detail=%u draws=%u presents=%u ops=%zu elapsed_ns=%llu reason=%s\n",
                    (unsigned long long)last_tick,(unsigned long long)f->tick.scene,(unsigned long long)f->tick.cut,
                    f->event_count,f->byte_count,f->flags,(unsigned)result,
                    (unsigned long long)loc->occurrence,(unsigned long long)loc->parent,(unsigned long long)loc->source,
                    loc->at.kind,loc->at.segment,loc->at.offset,report.cursor.next_event,(unsigned)report.cursor.walk,
                    (unsigned long long)report.cursor.key,(unsigned long long)report.dependency,report.detail,
                    report.draws_checked,report.presents_checked,stats.ops,(unsigned long long)elapsed,
                    report.reason?report.reason:dvr_stream_gl_error(gl));
            ++samples;
        }
        dvr_cmd_release(j,&lease);
        nap();
    }
    if(gl) { dvr_stream_gl_destroy(gl); dvr_private_gl_close(); }
    fprintf(stderr,"DVR_LIVE_INSPECT: end samples=%u admission=none\n",samples);
    return NULL;
}
void dvr_live_inspector_start(unsigned scale,unsigned wide_rows) {
    if(!flag("ALBW_DVR_COMMAND_INSPECT")) return;
    if(inspector_started || !flag("ALBW_DVR_COMMAND_OBSERVE") ||
       !getenv("ALBW_DVR_COMMAND_OBSERVE_RANGE") || flag("ALBW_DVR_NATIVE_STEREO") ||
       flag("ALBW_DVR_VR")) {
        fprintf(stderr,"DVR_LIVE_INSPECT: requires bounded mono observer diagnostic\n"); return;
    }
    /* Controlled first diagnostic: retain the renderer's default options
     * rather than silently assuming equivalence for debug overrides. */
    const char *overrides[]={"ALBW_SCANOUT","ALBW_TEX_FORCE_LINEAR","ALBW_H3D_FLIPV",
        "ALBW_CULL_FLIP","ALBW_KEEP_AFTER_SCANOUT","ALBW_POLYOFS_SCALE","ALBW_TEX_LODBIAS","ALBW_EFT_FRAG"};
    for(unsigned i=0;i<sizeof overrides/sizeof overrides[0];i++) if(getenv(overrides[i])) {
        fprintf(stderr,"DVR_LIVE_INSPECT: unsupported override %s\n",overrides[i]); return;
    }
    inspector_options=(DvrStreamGlOptions){.scale=scale,.wide_rows=wide_rows,
        .max_resources=4096,.max_surfaces=512,.max_resource_bytes=128u<<20,.polyofs_scale=1};
    __atomic_store_n(&inspector_stop,0,__ATOMIC_RELEASE);
    if(pthread_create(&inspector_thread,NULL,inspect_main,NULL)) {
        fprintf(stderr,"DVR_LIVE_INSPECT: worker_start_failed\n"); return;
    }
    inspector_started=1;
}
void dvr_live_inspector_stop(void) {
    if(!inspector_started) return;
    __atomic_store_n(&inspector_stop,1,__ATOMIC_RELEASE);
    pthread_join(inspector_thread,NULL);
    inspector_started=0;
}
#endif
