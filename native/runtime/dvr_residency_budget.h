#ifndef DVR_RESIDENCY_BUDGET_H
#define DVR_RESIDENCY_BUDGET_H

/* Admission only. No placement, visibility, identity or lifetime mutation.
 * Current authored objects lacking a native observation can supply geometry
 * immediately; process them before any time-limited speculative copies. */
static inline int dvr_scenery_load_priority(int authored,int current,int seen_now,int intersects){
    if(current)return authored&&!seen_now?0:1;
    if(intersects)return 2;
    /* In authored mode the old third pass also warms observed-only records. */
    return 3;
}

/* The wall budget is shared with terrain loading. It cannot preempt an
 * individual native constructor. Preserve at least one attempt per frame,
 * and never stop required current-area work on account of elapsed time. */
static inline int dvr_scenery_load_admit(int priority,unsigned attempted,double elapsed_ms,double limit_ms){
    return priority==0||attempted==0||limit_ms<=0.0||elapsed_ms<limit_ms;
}

#endif
