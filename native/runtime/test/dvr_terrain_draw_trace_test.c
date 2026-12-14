#include "../dvr_terrain_draw_trace.h"
#include <assert.h>
#include <stdio.h>

static uint8_t actor[0x7a8],controller[0x18];
static const uint8_t *read_guest(uint32_t addr,size_t n){
    return addr==0x12345000&&n<=sizeof controller?controller:NULL;
}
static void put(uint8_t *p,size_t off,uint32_t v){memcpy(p+off,&v,4);}

int main(void){
    const uint32_t p[]={11,12,13},s[]={21,22,23};
    const uint32_t q[]={11,12,13};
    DvrTerrainDrawTrace t;
    assert(dvr_terrain_trace_classify(&t,p,3,s,3,q,3));
    assert(t.primary_only==3&&t.secondary_only==0&&t.shared==0&&
           t.unknown==0&&t.duplicate==0&&t.primary_missing==0&&t.secondary_missing==3);
    /* Same count, entirely different membership. */
    const uint32_t q2[]={11,21,21};
    assert(dvr_terrain_trace_classify(&t,p,3,s,3,q2,3));
    assert(t.primary_only==1&&t.secondary_only==2&&t.duplicate==1&&
           t.primary_missing==2&&t.secondary_missing==2);
    const uint32_t s2[]={11,22,23},q3[]={11,22,0,99};
    assert(dvr_terrain_trace_classify(&t,p,3,s2,3,q3,4));
    assert(t.shared==1&&t.secondary_only==1&&t.unknown==2&&
           t.primary_missing==2&&t.secondary_missing==1);
    assert(dvr_terrain_trace_classify(&t,p,3,s,3,NULL,0));
    assert(t.primary_missing==3&&t.secondary_missing==3);
    assert(!dvr_terrain_trace_classify(&t,p,513,s,3,q,3));
    assert(!dvr_terrain_trace_classify(&t,p,3,NULL,3,q,3));
    assert(!dvr_terrain_trace_classify(&t,p,3,s,3,q,-1));
    assert(dvr_terrain_player_owner(0x10000000,0x12345678,1,0x12345678));
    assert(!dvr_terrain_player_owner(0,0x12345678,1,0x12345678));
    assert(!dvr_terrain_player_owner(0x10000000,0x12345678,0,0x12345678));
    assert(!dvr_terrain_player_owner(0x10000000,0x12345678,1,0x12345679));
    /* Actual original controller chain: common actor slots may be empty
     * or stale even though both dedicated player models exist. */
    put(actor,0x600,0x12345000);put(controller,0x10,0x12346000);put(controller,0x14,0x12347000);
    DvrTerrainPlayerModels m=dvr_terrain_player_models(actor,read_guest);
    assert(m.valid&&m.controller==0x12345000&&m.models[0]==0x12346000&&m.models[1]==0x12347000);
    put(actor,0x7a0,0xdead0000);put(actor,0x7a4,0xdead1000);
    m=dvr_terrain_player_models(actor,read_guest);assert(m.valid&&m.models[0]==0x12346000&&m.models[1]==0x12347000);
    put(controller,0x10,0);m=dvr_terrain_player_models(actor,read_guest);assert(m.valid&&!m.models[0]&&m.models[1]==0x12347000);
    put(actor,0x600,0x12345004);m=dvr_terrain_player_models(actor,read_guest);assert(!m.valid&&!m.models[0]&&!m.models[1]);
    m=dvr_terrain_player_models(NULL,read_guest);assert(!m.valid&&!m.controller);
    puts("terrain submission pointer lineage and dedicated player controller passed");
    return 0;
}
