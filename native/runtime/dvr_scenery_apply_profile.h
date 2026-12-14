/* Optional call-local counters for the existing resident update loop.
 * No saved state, allocation, change of update order or light admission. */
#ifndef DVR_SCENERY_APPLY_PROFILE_H
#define DVR_SCENERY_APPLY_PROFILE_H
typedef struct {
    unsigned visited,dirty_only,light_only,both,light_calls;
} DvrScApplyProfile;

static inline void dvr_sc_apply_note(DvrScApplyProfile *p,int dirty,int light_mismatch){
    if(!p)return;
    ++p->visited;
    if(dirty&&light_mismatch)++p->both;
    else if(dirty)++p->dirty_only;
    else if(light_mismatch)++p->light_only;
}
#endif
