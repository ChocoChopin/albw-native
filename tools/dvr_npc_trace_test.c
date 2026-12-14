/* Bounded reader fixture, no live game access. Prove the same extractor
 * used by the two opt-in native receipts rejects unknown nested spans. */
#include "../native/runtime/dvr_npc_trace.h"
#include <assert.h>
#include <stdio.h>

static uint8_t arena[0x5000];
static const uint32_t profiles[3]={0xabc123,0xabc234,0xabc345};
static const uint8_t *read_fixture(uint32_t p,size_t n){
    return p>=0x1000&&p<=sizeof arena&&n<=sizeof arena-p?arena+p:NULL;
}
static void w32(uint32_t p,unsigned off,uint32_t v){memcpy(arena+p+off,&v,4);}
static void w16(uint32_t p,unsigned off,uint16_t v){memcpy(arena+p+off,&v,2);}

int main(void){
    uint32_t a=0x1000,m=0x2000,an=0x2200,s=0x2300,h=0x2400,o=0x2500,name=0x2600,
             holder=0x2700,res=0x2800,sk=0x2900,world=0x2a00,table=0x3000,node=0x3100,owner=0x3200;
    w32(a,0x2d0,profiles[0]);w16(a,0x58,260);w16(a,0x5a,55);w32(a,0x2cc,0x123456);
    w32(a,0x7a0,m);w32(a,0x7ac,an);arena[a+0x915]=1;
    w32(m,0x50,holder);w32(holder,8,res);w32(res,0x74,18);
    w32(m,0x24,sk);w32(sk,0x14,world);w32(m,0x20,table);w32(table,0,0x4000);w32(table,4,3);
    w32(m,0x4c,node);w32(node,0,m);w32(m,0x54,owner);w32(owner,0,1);w32(owner,4,0x123456);arena[m+0x30]=1;
    w32(an,0xc,1);w32(an,0x14,s);w32(s,4,h);w32(h,0,o);w32(o,0,name);memcpy(arena+name,"wait",5);
    w32(s,8,0x40a00000);w32(s,0x10,0x3f800000);w32(s,0x14,0x426c0000);arena[s+0x1c]=1;
    DvrNpcTrace t={0};assert(dvr_npc_trace_capture(read_fixture,a,profiles,&t));
    assert(t.profile==442&&t.unq==260&&t.ser==55&&t.native_cull&&t.handle==0x123456);
    assert(t.model_mapped&&t.pose_mapped&&t.bone_count==18&&t.registered&&t.owner_mapped&&t.owner_pair[1]==t.handle);
    assert(t.material_table_mapped&&t.material_count==3&&t.anim[0].slot_mapped&&t.anim[0].wait&&t.anim[0].frame==0x40a00000);
    assert(!t.anim[1].mapped);uint32_t hash=t.pose_hash;arena[world+20]=1;
    assert(dvr_npc_trace_capture(read_fixture,a,profiles,&t)&&t.pose_hash!=hash);
    w32(m,0x4c,0xffffffff);w32(sk,0x14,0x4fff);w32(o,0,0x4fff);
    assert(dvr_npc_trace_capture(read_fixture,a,profiles,&t)&&!t.node_mapped&&!t.registered&&!t.pose_mapped&&!t.anim[0].name_known);
    w32(an,0xc,2);assert(dvr_npc_trace_capture(read_fixture,a,profiles,&t)&&t.anim[0].mapped&&!t.anim[0].slot_mapped);
    w32(a,0x7ac,0xffffffff);w32(a,0x7a0,0xffffffff);
    assert(dvr_npc_trace_capture(read_fixture,a,profiles,&t)&&!t.anim[0].mapped&&!t.model_mapped);
    w16(a,0x5a,56);assert(!dvr_npc_trace_capture(read_fixture,a,profiles,&t));w16(a,0x5a,55);
    w32(a,0x2d0,0);assert(!dvr_npc_trace_capture(read_fixture,a,profiles,&t));
    assert(!dvr_npc_trace_capture(read_fixture,0x4fff,profiles,&t));
    puts("PASS: exact profile/UNQ/SER, read-only pose and slot observation, mapped/unknown distinction, invalid nested spans (synthetic)");
    return 0;
}
