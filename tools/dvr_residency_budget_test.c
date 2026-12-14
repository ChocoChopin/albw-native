#include "../native/runtime/dvr_residency_budget.h"
#include <assert.h>
#include <stdio.h>

int main(void){
    /* Current-area missing authored geometry is urgent even if its coarse
     * visibility estimate is false; native observation is sufficient to
     * classify a backup. Unauthored current objects never draw their proxy. */
    assert(dvr_scenery_load_priority(1,1,0,0)==0);
    assert(dvr_scenery_load_priority(1,1,0,1)==0);
    assert(dvr_scenery_load_priority(1,1,1,1)==1);
    assert(dvr_scenery_load_priority(0,1,0,1)==1);
    assert(dvr_scenery_load_priority(1,0,0,1)==2);
    assert(dvr_scenery_load_priority(0,0,0,1)==2);
    assert(dvr_scenery_load_priority(1,0,0,0)==3);
    assert(dvr_scenery_load_priority(0,0,0,0)==3);
    assert(dvr_scenery_load_admit(0,11,40.0,4.0));
    assert(dvr_scenery_load_admit(2,0,40.0,4.0));
    assert(!dvr_scenery_load_admit(2,1,4.0,4.0));
    assert(dvr_scenery_load_admit(2,1,3.999,4.0));
    assert(dvr_scenery_load_admit(3,11,40.0,0.0));

    /* Repeated frames with a terrain job already over deadline still make
     * progress, never discard a pending copy, and keep the urgent ordering. */
    int priority[40],complete[40]={0};
    for(int i=0;i<40;i++)priority[i]=i<3?0:1+(i%3);
    unsigned total=0,frames=0;
    while(total<40&&frames<40){
        unsigned attempted=0;
        int deferred=0;
        for(int p=0;p<4&&attempted<12&&!deferred;p++)
            for(int i=0;i<40&&attempted<12;i++){
                if(complete[i]||priority[i]!=p)continue;
                if(!dvr_scenery_load_admit(p,attempted,20.0+attempted,4.0)){
                    deferred=1;break;
                }
                complete[i]=1;total++;attempted++;
            }
        assert(attempted>0);
        if(frames==0)assert(attempted==3&&complete[0]&&complete[1]&&complete[2]);
        else assert(attempted==1);
        frames++;
    }
    assert(total==40&&frames==38);
    puts("residency budget: protected current-area admission and 40/40 eventual construction passed");
    return 0;
}
