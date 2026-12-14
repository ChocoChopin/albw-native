#include "../../sdk/dvr_eye_light.h"
#include <assert.h>
#include <stdio.h>

static uint8_t mem[4096];
static const uint8_t *read_guest(void *ctx,uint32_t addr,size_t n){
    (void)ctx;
    if(addr<0x1000||addr-0x1000>sizeof mem||n>sizeof mem-(addr-0x1000))return NULL;
    return mem+addr-0x1000;
}
static void put(uint32_t addr,uint32_t v){memcpy(mem+addr-0x1000,&v,4);}
static void byte(uint32_t addr,uint8_t v){mem[addr-0x1000]=v;}

static void fixture(void){
    memset(mem,0,sizeof mem);
    /* Two banks and an asymmetric point/spot position. Directory set 1
     * offset 16; 16+24+8 terminator =48 bytes. */
    put(0x1000,0x1300);put(0x1004,2);
    put(0x1008,0x1100);put(0x1010,0x1500);put(0x1014,0x1600);put(0x1018,64);
    put(0x1028,0x1120);put(0x1030,0x1700);put(0x1034,0x1800);put(0x1038,64);
    put(0x1104,(48u<<16)|16);put(0x1124,(48u<<16)|16);
    for(unsigned bank=0;bank<2;bank++)for(unsigned eye=0;eye<2;eye++){
        uint32_t p=0x1510+bank*0x200+eye*0x100;
        put(p,0x3c003c00+eye+bank*8);put(p+4,0x801f0144);put(p+8,0x4000);
        put(p+16,0x44004000+eye+bank*8);put(p+20,0x804f0164);put(p+24,0x4200);
        put(p+28,0x000107ff+eye);put(p+32,0x1fff);put(p+40,1);put(p+44,0xf023d);
    }
    put(0x1400,0x3c003c00);put(0x1404,0x3c003c01);put(0x1408,0x40004000);byte(0x141c,1);
}
int main(void){
    DvrEyeLightBlock b;
    fixture();
    assert(dvr_el_select(read_guest,NULL,0x1000,0,&b)==0);
    assert(dvr_el_select(read_guest,NULL,0x1000,1,&b)==1&&b.n==2&&b.addr==0x1510&&b.eye==0);
    assert(b.light[0].id==0&&!b.light[0].spot&&b.light[1].id==2&&b.light[1].spot);
    assert(dvr_el_compare(&b.light[0],read_guest(NULL,0x1400,32))==5);
    byte(0x104c,1);
    assert(dvr_el_select(read_guest,NULL,0x1000,0,&b)==0&&b.eye==1);
    assert(dvr_el_select(read_guest,NULL,0x1000,1,&b)==1&&b.addr==0x1610&&b.eye==1);
    assert(dvr_el_compare(&b.light[0],read_guest(NULL,0x1400,32))==6);
    put(0x1048,1);
    assert(dvr_el_select(read_guest,NULL,0x1000,1,&b)==1&&b.addr==0x1810);
    assert(dvr_el_compare(&b.light[0],read_guest(NULL,0x1400,32))==4);
    put(0x1824,0x804f0144); /* duplicate light id */
    assert(dvr_el_select(read_guest,NULL,0x1000,1,&b)==-1);
    fixture();put(0x153c,0); /* wrong terminator */
    assert(dvr_el_select(read_guest,NULL,0x1000,1,&b)==-1);
    fixture();put(0x1018,32); /* bank extent */
    assert(dvr_el_select(read_guest,NULL,0x1000,1,&b)==-1);
    fixture();put(0x1010,0xfffffff0); /* overflow */
    assert(dvr_el_select(read_guest,NULL,0x1000,1,&b)==-1);
    fixture();put(0x1048,2);
    assert(dvr_el_select(read_guest,NULL,0x1000,1,&b)==-1);
    fixture();
    assert(dvr_el_select(read_guest,NULL,0x1000,2,&b)==-1);
    puts("eye light selection: both banks, both eyes, scratch mismatch, malformed and bounds controls passed");
    return 0;
}
