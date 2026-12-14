/* Standalone host test using actual original source fixture identities.
 * Every admission observation is synthetic; no live actor is admitted. */
#include "dvr_npc_pose_policy.h"
#include <assert.h>
#include <stdio.h>

static void test(uint16_t ids[4],const uint8_t sha[32]){
    unsigned duration=ids[3],phase=0,left=0,right=0;
    DvrNpcObservation o={0};o.key=(DvrNpcPoseKey){1,2,3,4,5,0,15,ids[0],ids[1],ids[2]};
    o.condition_epoch=6;o.material_epoch=7;o.native_pose_epoch=8;o.binding_epoch=9;
    o.tick=10;o.verified=DVR_NPC_ALL;o.native_phase=duration-1;memcpy(o.source,sha,32);
    DvrNpcPoseState s={0};assert(dvr_npc_source(o.key,sha)==duration);
    /* Every missing or unexpected evidence bit denies a new anchor. */
    for(unsigned flags=0;flags<=DVR_NPC_ALL;flags++){
        DvrNpcObservation bad=o;bad.verified=flags;
        assert(dvr_npc_pose_begin(&s,&bad)==(flags==DVR_NPC_ALL));
    }
    assert(dvr_npc_pose_begin(&s,&o));
    for(unsigned i=0;i<=2*duration;i++){
        DvrNpcPoseState before=s;
        assert(dvr_npc_pose_phase(&s,&o,&left)&&dvr_npc_pose_phase(&s,&o,&right));
        assert(left==right&&left==(i?((duration-2+i)%duration)+1:duration-1));
        assert(!memcmp(&s,&before,sizeof s));
        o.tick++;assert(dvr_npc_pose_step(&s,&o));
    }
    /* A different exact draw identity or material may not substitute this pose. */
    DvrNpcObservation bad=o;bad.key.model++;assert(!dvr_npc_pose_phase(&s,&bad,&phase));
    bad=o;bad.material_epoch++;assert(!dvr_npc_pose_phase(&s,&bad,&phase));
    bad=o;bad.tick--;assert(!dvr_npc_pose_phase(&s,&bad,&phase));
    /* Native updates resume: fail closed, no stale anchor resurrection. */
    bad=o;bad.tick++;bad.verified&=~DVR_NPC_FROZEN;assert(!dvr_npc_pose_step(&s,&bad));
    o.tick+=2;assert(!dvr_npc_pose_step(&s,&o));assert(!dvr_npc_pose_phase(&s,&o,&phase));
    for(unsigned i=0;i<9;i++){
        assert(dvr_npc_pose_begin(&s,&o));bad=o;bad.tick++;
        switch(i){case 0:bad.key.world++;break;case 1:bad.key.scene_epoch++;break;
        case 2:bad.key.actor++;break;case 3:bad.key.resource++;break;case 4:bad.condition_epoch++;break;
        case 5:bad.binding_epoch++;break;case 6:bad.native_pose_epoch++;break;
        case 7:bad.native_phase--;break;case 8:bad.tick++;break;}
        assert(!dvr_npc_pose_step(&s,&bad));assert(!s.valid);
    }
    bad=o;bad.source[0]^=1;assert(!dvr_npc_pose_begin(&s,&bad));
    bad=o;bad.key.ser++;assert(!dvr_npc_pose_begin(&s,&bad));
    bad=o;bad.native_phase=duration+1;assert(!dvr_npc_pose_begin(&s,&bad));
    bad=o;bad.tick=UINT64_MAX;assert(dvr_npc_pose_begin(&s,&bad));bad.tick=0;
    assert(!dvr_npc_pose_step(&s,&bad));
}

int main(int argc,char **argv){
    assert(argc==2);FILE *f=fopen(argv[1],"rb");assert(f);
    uint16_t ids[4];uint8_t sha[32];size_t n;unsigned count=0;
    while((n=fread(ids,1,sizeof ids,f))!=0){
        assert(n==sizeof ids&&count<5&&fread(sha,32,1,f)==1);
        test(ids,sha);count++;
    }
    assert(feof(f)&&!ferror(f)&&count==5);fclose(f);
    puts("PASS: five original source identities, synthetic admission gates, consecutive guest ticks, identical eye phase, native fallback and stale identity rejection (host-only)");
    return 0;
}
