#ifndef DVR_SCENE_WORKER_H
#define DVR_SCENE_WORKER_H
#include <stdint.h>
/* Canonical GL owner only. Starts asynchronously; no GPU or worker wait. */
int dvr_scene_worker_start(const char *dll,uint32_t host_pid,uint32_t mapping);
/* Producer may update controls at any tick without waiting. */
void dvr_scene_worker_controls(uint32_t panel,uint32_t reset);
/* 0 absent, 1 starting/running, -1 failed/stopped. */
int dvr_scene_worker_status(void);
/* Shutdown only, before the canonical share-group context is destroyed. */
void dvr_scene_worker_stop(void);
#endif
