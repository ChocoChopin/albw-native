#include "../dvr_terrain_light.h"
#include <assert.h>
#include <stdio.h>

int main(void){
    /* Light11->10 actual frame 3660: env12 is the incorrectly reset
     * resident value; incoming full native terrain's env15 is the source.
     * Outgoing-room order must not influence the choice. */
    DvrTerrainLight s=dvr_terrain_light_begin(0,9);
    assert(dvr_terrain_light_resolve(&s,0,9,-1)==-1);
    dvr_terrain_light_note(&s,0,10,12);
    dvr_terrain_light_note(&s,1,9,3);
    assert(dvr_terrain_light_resolve(&s,0,9,-1)==-1);
    dvr_terrain_light_note(&s,0,9,15);
    dvr_terrain_light_note(&s,0,10,12);
    assert(dvr_terrain_light_resolve(&s,0,9,-1)==15);
    assert(dvr_terrain_light_resolve(&s,0,9,10)==-1);
    assert(dvr_terrain_light_resolve(&s,0,10,-1)==-1);
    assert(dvr_terrain_light_resolve(&s,1,9,-1)==-1);
    dvr_terrain_light_note(&s,0,9,15);
    assert(dvr_terrain_light_resolve(&s,0,9,-1)==15);
    dvr_terrain_light_note(&s,0,9,12);
    dvr_terrain_light_note(&s,0,9,15);
    assert(dvr_terrain_light_resolve(&s,0,9,-1)==-1);
    s=dvr_terrain_light_begin(1,3);
    dvr_terrain_light_note(&s,1,3,-1);
    dvr_terrain_light_note(&s,1,3,65536);
    assert(dvr_terrain_light_resolve(&s,1,3,-1)==-1);
    dvr_terrain_light_note(&s,1,3,3);
    assert(dvr_terrain_light_resolve(&s,1,3,-1)==3);
    /* Actual retest f3660 had enabled incoming fld_o_12, env15,
     * added13 but no native coverage ownership. Distinguish the
     * light decision from deliberately conservative full coverage.
     * expected14 here is a synthetic partial-list test, not a
     * measured native mesh count. */
    s=dvr_terrain_light_begin(0,9);
    assert(!dvr_terrain_coverage_complete(13,14,0));
    assert(dvr_terrain_light_observe(&s,0,9,15,1,1,1,0,0x41,13,0));
    assert(dvr_terrain_light_resolve(&s,0,9,-1)==15);
    assert(!dvr_terrain_light_observe(&s,0,10,12,1,1,1,0,0x41,15,0));
    assert(!dvr_terrain_light_observe(&s,0,9,12,0,1,1,0,0x41,13,0));
    assert(!dvr_terrain_light_observe(&s,0,9,12,1,0,1,0,0x41,13,0));
    assert(!dvr_terrain_light_observe(&s,0,9,12,1,1,0,0,0x41,13,0));
    assert(!dvr_terrain_light_observe(&s,0,9,12,1,1,1,1,0x41,13,0));
    assert(!dvr_terrain_light_observe(&s,0,9,12,1,1,1,0,0,13,0));
    assert(!dvr_terrain_light_observe(&s,0,9,12,1,1,1,0,0x41,0,0));
    assert(!dvr_terrain_light_observe(&s,0,9,12,1,1,1,0,0x41,13,1));
    assert(dvr_terrain_light_resolve(&s,0,9,-1)==15);
    assert(dvr_terrain_light_observe(&s,0,9,12,1,1,1,0,0x41,13,0));
    assert(dvr_terrain_light_resolve(&s,0,9,-1)==-1);
    assert(dvr_terrain_coverage_complete(13,8,5));
    assert(!dvr_terrain_coverage_complete(0,0,0));
    puts("native room light selection: incoming, outgoing, ambiguous and transition cases passed");
    return 0;
}
