/* Exact original constructor/reset/disposer wrappers. Keep return values
 * and translated bodies intact; the host registry never owns game memory.
 * Observe even with command publication disabled so reuse between ticks
 * cannot borrow a live ID. No matrix contents are modified here. */
#include "../render/dvr_h3d_lifetime.h"
#include <stdint.h>

extern uint32_t *func_00132A20__decomp(uint32_t *);
extern int func_00133410__decomp(uint32_t *);
extern uint32_t *func_0026ED38__decomp(uint32_t *);
extern uint32_t *func_0026EEA8__decomp(uint32_t *);
extern uint32_t func_003882C0__decomp(uint32_t *);
extern uint32_t func_0026EC7C__decomp(int *);

static uint32_t guest(const void *p){
    uintptr_t a=(uintptr_t)p;
    return a<=UINT32_MAX?(uint32_t)a:0;
}
uint32_t *func_00132A20(uint32_t *renderer){
    uint32_t key=guest(renderer);
    uint64_t token=dvr_h3d_lifetime_construct_begin(key);
    uint32_t *result=func_00132A20__decomp(renderer);
    /* 00132A20's loop calls 00388254 and 0026ED38 for each eye;
     * its completed outputs are the six exact 0012FC20 slot pointers. */
    dvr_h3d_lifetime_construct_end(token,guest(result),
        token&&result==renderer?result+0x28d0/4:0);
    return result;
}
int func_00133410(uint32_t *renderer){
    dvr_h3d_lifetime_retire_renderer(guest(renderer));
    return func_00133410__decomp(renderer);
}
uint32_t *func_0026ED38(uint32_t *camera){
    dvr_h3d_lifetime_reconstruct_camera(guest(camera));
    return func_0026ED38__decomp(camera);
}
uint32_t *func_0026EEA8(uint32_t *camera){
    dvr_h3d_lifetime_retire_camera(guest(camera));
    return func_0026EEA8__decomp(camera);
}
uint32_t func_003882C0(uint32_t *camera){
    dvr_h3d_lifetime_retire_camera(guest(camera));
    return func_003882C0__decomp(camera);
}
uint32_t func_0026EC7C(int *camera){
    uint32_t key=guest(camera);
    uint64_t token=dvr_h3d_lifetime_camera_reset_begin(key);
    uint32_t result=func_0026EC7C__decomp(camera);
    dvr_h3d_lifetime_camera_reset_end(key,token);
    return result;
}
