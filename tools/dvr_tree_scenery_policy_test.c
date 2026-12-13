/* Standalone test, no game build or live state required.
 * cc -std=c11 -Wall -Wextra -Werror tools/dvr_tree_scenery_policy_test.c -lm -o /tmp/tree-policy && /tmp/tree-policy */
#include "../native/runtime/dvr_tree_scenery_policy.h"
#include <assert.h>
#include <stdio.h>

int main(void){
    unsigned cases=0;
    const float home[3]={32.f,2.f,-16.f};
    float w[12]={1,0,0,32,0,1,0,2,0,0,1,-16};
    /* Crossing the current-area preference while the original owner
     * still contains the same stationary native model. */
    assert(dvr_tree_scenery_keep_area(100,8,9,100,1,1,home,w));cases++;
    assert(dvr_tree_scenery_keep_area(100,9,9,100,1,1,home,w));cases++;
    assert(dvr_tree_scenery_keep_area(100,UINT32_MAX,1,100,1,1,home,w));cases++;
    assert(!dvr_tree_scenery_keep_area(100,7,9,100,1,1,home,w));cases++;
    assert(!dvr_tree_scenery_keep_area(100,8,9,101,1,1,home,w));cases++;
    assert(!dvr_tree_scenery_keep_area(100,8,9,100,0,1,home,w));cases++;
    assert(!dvr_tree_scenery_keep_area(100,8,9,100,1,0,home,w));cases++;
    assert(!dvr_tree_scenery_keep_area(0,8,9,0,1,1,home,w));cases++;
    assert(!dvr_tree_scenery_keep_area(100,0,0,100,1,1,home,w));cases++;
    w[3]=32.25f;
    assert(!dvr_tree_scenery_keep_area(100,8,9,100,1,1,home,w));cases++;
    w[3]=32;w[7]=NAN;
    assert(!dvr_tree_scenery_keep_area(100,8,9,100,1,1,home,w));cases++;
    /* Exhaustively cover boolean gates plus negative/zero/positive
     * draw counts. New recording is only possible for verified optical
     * rejection in the active area with an enabled mesh. */
    for(int b=0;b<32;b++)for(int submitted=-1;submitted<=1;submitted++){
        int enabled=!!(b&1),tree=!!(b&2),optical=!!(b&4),
            current=!!(b&8),nodes=!!(b&16);
        int expected=0;
        if(enabled){
            if(submitted==1)expected=1;
            else if(submitted==0&&tree&&optical&&current&&nodes)expected=1;
        }
        assert(dvr_tree_scenery_seed(enabled,submitted,tree,optical,current,nodes)==expected);
        cases++;
    }
    /* A failed shared lookup in one archive must never poison another.
     * The positive shared entry also supersedes any earlier local miss. */
    assert(dvr_scenery_miss_area(-2,12)==12);cases++;
    assert(dvr_scenery_miss_area(-1,12)==-1);cases++;
    assert(dvr_scenery_miss_area(12,12)==12);cases++;
    assert(dvr_scenery_resource_match(-2,12,12,0)==-1);cases++;
    assert(dvr_scenery_resource_match(-2,13,12,0)==0);cases++;
    assert(dvr_scenery_resource_match(-2,12,-2,0)==0);cases++;
    assert(dvr_scenery_resource_match(-2,13,-2,100)==1);cases++;
    assert(dvr_scenery_resource_match(-2,12,-2,100)==1);cases++;
    assert(dvr_scenery_resource_match(-1,12,-1,0)==-1);cases++;
    assert(dvr_scenery_resource_match(-1,13,-1,100)==1);cases++;
    assert(dvr_scenery_resource_match(12,12,12,0)==-1);cases++;
    assert(dvr_scenery_resource_match(13,13,12,0)==0);cases++;
    assert(dvr_scenery_resource_match(12,12,12,100)==1);cases++;
    assert(dvr_scenery_resource_match(13,13,12,100)==0);cases++;
    printf("PASS: %u tree snapshot and resource policy cases\n",cases);
    return 0;
}
