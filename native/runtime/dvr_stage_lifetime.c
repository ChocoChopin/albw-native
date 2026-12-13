/* Native two-stage lifetime experiment for the VR overworld.
 * The original 004EF004 runs when the screen scroll finishes: retire the
 * outgoing actor tag, reset its stage heap, and schedule release of the
 * outgoing resource group. Retain that stage instead, until the native
 * loader actually needs the second slot. Do not duplicate Link or generate
 * a second set of game actors. The stock two-slot loader still limits us
 * to one previous stage. This is deliberately opt-in until validated.
 *
 * Archive preloads allocate in group 5-current (001E1A88), which is the
 * retained group's storage. Block those while the group is retained.
 * Before the next native scroll, retire it and give the ordinary scene
 * update time to drain the deletion list and pending archive release.
 * Full scene changes still use the original request and cleanup paths.
 */
#include "../route/route.h"
#include <stdio.h>
#include <stdlib.h>

extern uint32_t data_00709DF8[],data_00706E20[],data_00711F50[];
extern long g_plat_frames;

extern void func_004EF004__decomp(char *);
extern uint64_t func_004EF06C__decomp(char *,char *);
extern uint32_t func_004EF64C__decomp(char *,char *);
extern void func_004EE5AC__decomp(char *);
extern uint32_t func_00588BE4(void *);
extern uint32_t data_00729028[];
extern void func_004EFCE8__decomp(char *);
extern void func_0052FD7C(void *,void (*)(void *,uint32_t),uint32_t);
extern void func_004C505C(void *,uint32_t);
extern void func_00297534(void *);
extern int func_004EE86C(char *);

typedef void (*heap_reset_fn)(char *);
typedef struct {
    uint32_t manager,actors,heap;
    int phase,tag,course,scene,previous;
    long release_frame;
} DvrStageHold;
enum { ST_NONE,ST_HELD,ST_DRAINING };
static DvrStageHold hold;

static int enabled(void){
    const char *e=getenv("ALBW_DVR_KEEP_PREVIOUS");
    const char *vr=getenv("ALBW_DVR_NEIGHBOUR");
    return e&&atoi(e)==1&&vr&&atoi(vr)==1;
}

static int valid(char *sm){
    if(!hold.phase)return 0;
    if(!sm||GPTR_OF(sm)!=hold.manager||data_00709DF8[0]!=hold.manager||
       data_00706E20[0]!=hold.actors||
       RF(sm,0x18,int8_t)!=hold.course||RF(sm,0x1c,int32_t)!=hold.scene||
       RF(sm,0x6a,uint16_t)!=(uint16_t)(1-hold.tag)||
       RF(sm,0x6c+hold.tag*4,uint32_t)!=hold.heap){
        fprintf(stderr,"DVR_NATIVE_STAGE: f=%ld forget stale stage owner\n",g_plat_frames);
        memset(&hold,0,sizeof hold);
        return 0;
    }
    return 1;
}

/* A retained actor still owns its native model and heap, but only
 * the actual current stage may execute game logic. Match the exact
 * stock 004ECDE8 mode-1 retirement predicate, excluding persistent
 * actors such as Link. No new player entity is instantiated. */
int albw_dvr_stage_actor_frozen(const void *actor){
    if(hold.phase!=ST_HELD||!actor)return 0;
    char *sm=GPTR_TO(char,data_00709DF8[0]);
    if(!valid(sm))return 0;
    return RF(actor,0x2d4,uint8_t)==(unsigned)hold.tag&&
           !(RF(actor,0x2c4,uint32_t)&1u);
}

static void retire_transition_control(void *actor,uint32_t tag){
    if(!albw_dvr_stage_actor_frozen(actor)||!RP(actor,0x2d0))return;
    uint32_t id=func_00588BE4(actor);
    if(id>=838)return;
    const char *name=GPTR_TO(const char,data_00729028[id*2+1]);
    if(!name)return;
    /* These are control volumes, not the visual scenery. Retire them
     * at the original end-of-scroll boundary so the player's next
     * transition cannot resolve an obsolete AreaLoad/AreaChange link. */
    if(!strcmp(name,"AreaLoad")||!strcmp(name,"AreaChangeScene")||
       !strcmp(name,"AreaChangeClip")||!strcmp(name,"AreaWarpHole")||
       !strcmp(name,"AreaWarpTile")){
        fprintf(stderr,"DVR_NATIVE_STAGE: f=%ld retire control %s tag=%u\n",
            g_plat_frames,name,tag);
        func_004C505C(actor,tag);
    }
}

/* This is precisely the destructive portion of 004EF004, separated
 * from the actor-generation flip and camera/transition bookkeeping.
 * 004C505C dispatches actor vt+0x24(self,1,tag); 004EFB10 consumes
 * +0x67 and calls 001E0AF4 to release that same old archive group. */
static void release(char *sm,const char *why){
    if(!valid(sm)||hold.phase!=ST_HELD)return;
    char *actors=GPTR_TO(char,hold.actors);
    char *heap=GPTR_TO(char,hold.heap);
    fprintf(stderr,"DVR_NATIVE_STAGE: f=%ld retire previous=%d current=%d tag=%d reason=%s\n",
        g_plat_frames,hold.previous,hold.scene,hold.tag,why);
    hold.phase=ST_DRAINING;
    hold.release_frame=g_plat_frames;
    func_0052FD7C(actors+0x3dbbc,func_004C505C,(uint32_t)hold.tag);
    RF(sm,0x67,uint8_t)=1;
    RVFN(heap_reset_fn,heap,0x28)(heap);
    RF(sm,0x80,uint32_t)=0;
}

static int draining(char *sm){
    if(!valid(sm)||hold.phase!=ST_DRAINING)return 0;
    if(RF(sm,0x67,uint8_t)||g_plat_frames-hold.release_frame<4)return 1;
    fprintf(stderr,"DVR_NATIVE_STAGE: f=%ld previous retirement drained\n",g_plat_frames);
    memset(&hold,0,sizeof hold);
    return 0;
}

void func_004EF004(char *sm){
    int course=RF(sm,0x18,int8_t),scene=RF(sm,0x1c,int32_t);
    int previous_course=RF(sm,0xd8,int8_t),previous=RF(sm,0xdc,int32_t);
    unsigned slot=RF(sm,0x6a,uint16_t);
    char *actors=GPTR_TO(char,data_00706E20[0]);
    /* Only an actual, completed ordinary field scroll is eligible.
     * Warps, dungeon rooms, and full stage reloads remain stock. */
    if(enabled()&&!valid(sm)&&course>=0&&course<2&&
       previous_course==course&&previous!=scene&&
       RF(sm,0x48,int8_t)==-1&&RF(sm,0x67,uint8_t)==0&&
       slot<2&&actors&&data_00711F50[0]&&
       RF(sm,0x6c+(1-slot)*4,uint32_t)&&
       func_004EE86C(sm+0x18)&&func_004EE86C(sm+0xd8)&&
       (unsigned)RF(actors,0x3dbec,int32_t)<2){
        hold.manager=GPTR_OF(sm);
        hold.actors=GPTR_OF(actors);
        hold.tag=1-(int)slot;
        hold.heap=RF(sm,0x6c+hold.tag*4,uint32_t);
        hold.phase=ST_HELD;
        hold.course=course;hold.scene=scene;hold.previous=previous;
        /* Preserve the non-destructive half of the original end-scroll
         * routine, including the 004C4FF8 actor generation switch. */
        func_0052FD7C(actors+0x3dbbc,retire_transition_control,(uint32_t)hold.tag);
        RF(actors,0x3dbec,int32_t)=1-RF(actors,0x3dbec,int32_t);
        func_00297534(GPTR_TO(void,data_00711F50[0]));
        RF(sm,0x80,uint32_t)=0;
        fprintf(stderr,"DVR_NATIVE_STAGE: f=%ld hold previous=%d current=%d tag=%d heap=%08x\n",
            g_plat_frames,previous,scene,hold.tag,hold.heap);
        return;
    }
    func_004EF004__decomp(sm);
}

uint32_t func_004EF64C(char *sm,char *target){
    /* Do not let the asynchronous loader reuse the retained archive
     * heap. On the two-slot prototype the next scroll may be a
     * synchronous load after the real retirement completes. */
    if(valid(sm)&&hold.phase==ST_HELD)return 0;
    if(draining(sm))return 0;
    return func_004EF64C__decomp(sm,target);
}

uint64_t func_004EF06C(char *sm,char *target){
    if(valid(sm)&&hold.phase==ST_HELD){
        release(sm,"next native scroll");
        return 0;
    }
    if(draining(sm))return 0;
    return func_004EF06C__decomp(sm,target);
}

/* The request callback can still be using a transition actor on its
 * stack. Do not tear down its heap inside 004EF418. The stock FULL
 * scene teardown already destroys every actor and both stage heaps.
 * Forget only our ownership metadata at the actual teardown boundary. */
void func_004EE5AC(char *sm){
    memset(&hold,0,sizeof hold);
    func_004EE5AC__decomp(sm);
}
void func_004EFCE8(char *sm){
    memset(&hold,0,sizeof hold);
    func_004EFCE8__decomp(sm);
}
