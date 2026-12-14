#ifndef DVR_EYE_LIGHT_H
#define DVR_EYE_LIGHT_H

/* Original 003FC2F8/003FA6B0: inspect the exact selected double-buffered
 * per-eye position commands without interpreting arbitrary PICA commands.
 * EU 003FC2D8 and 003FA690; terminator 003CC00C (flag 1 => 0xf023d).
 * Read callbacks must attest the entire guest span before returning it. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef const uint8_t *(*DvrEyeLightRead)(void *,uint32_t,size_t);
typedef struct {
    uint32_t xy,spot_xy,spot_z;
    uint16_t z;
    uint8_t id,spot;
} DvrEyeLightRecord;
typedef struct {
    uint32_t addr,raw;
    uint16_t offset,bytes;
    uint8_t active,eye,n;
    DvrEyeLightRecord light[8];
} DvrEyeLightBlock;
typedef struct {float pos[3],spot[3];uint8_t id,has_spot;} DvrEyeLightVector;
typedef struct {unsigned n;DvrEyeLightVector light[8];} DvrEyeLightVectors;

static inline uint32_t dvr_el_u32(const uint8_t *p){
    uint32_t v; memcpy(&v,p,4); return v;
}
static inline uint16_t dvr_el_u16(const uint8_t *p){
    uint16_t v; memcpy(&v,p,2); return v;
}
static inline uint32_t dvr_el_add(uint32_t a,uint32_t b){
    return a && a<=UINT32_MAX-b?a+b:0;
}

/* 1 = validated nonempty block, 0 = original directory's empty block,
 * -1 = unknown or inconsistent layout. No partial result is accepted. */
static inline int dvr_el_select(DvrEyeLightRead read,void *ctx,uint32_t table,
                               unsigned set,DvrEyeLightBlock *out){
    memset(out,0,sizeof *out);
    const uint8_t *t=read(ctx,table,0x4d);
    if(!t)return -1;
    uint32_t active=dvr_el_u32(t+0x48),sets=dvr_el_u32(t+4);
    if(active>1||!sets||sets>51||set>=sets)return -1;
    unsigned eye=t[0x4c]!=0;
    const uint8_t *bank=t+8+active*0x20;
    uint32_t dir=dvr_el_u32(bank),base=dvr_el_u32(bank+8+eye*4);
    uint32_t total=dvr_el_u32(bank+16);
    const uint8_t *entry=read(ctx,dvr_el_add(dir,set*4),4);
    if(!entry)return -1;
    unsigned offset=dvr_el_u16(entry),len=dvr_el_u16(entry+2);
    if(!len){out->active=(uint8_t)active;out->eye=(uint8_t)eye;return 0;}
    if(!base||(offset&15)||(len&15)||len<16||len>208||offset>total||len>total-offset)return -1;
    uint32_t addr=dvr_el_add(base,offset);
    const uint8_t *p=read(ctx,addr,len);
    if(!p)return -1;
    DvrEyeLightBlock b={0};
    b.addr=addr;b.raw=dvr_el_u32(t);b.offset=(uint16_t)offset;b.bytes=(uint16_t)len;
    b.active=(uint8_t)active;b.eye=(uint8_t)eye;
    unsigned seen=0,at=0;
    while(at<len-8){
        uint32_t xy=dvr_el_u32(p+at),header=dvr_el_u32(p+at+4);
        if(!xy&&!header){at+=8;break;}
        unsigned reg=header&0xffffu;
        if(reg<0x144||reg>0x1b4||((reg-0x144)&15))return -1;
        unsigned id=(reg-0x144)/16,spot=(header== (0x804f0000u|reg));
        if(!spot&&header!=(0x801f0000u|reg))return -1;
        unsigned span=spot?24:16;
        if((seen&(1u<<id))||at+span>len-8||b.n>=8)return -1;
        uint32_t z=dvr_el_u32(p+at+8);
        if(z>UINT16_MAX||dvr_el_u32(p+at+span-4))return -1;
        DvrEyeLightRecord r={.xy=xy,.z=(uint16_t)z,.id=(uint8_t)id,.spot=(uint8_t)spot};
        if(spot){r.spot_xy=dvr_el_u32(p+at+12);r.spot_z=dvr_el_u32(p+at+16);}
        b.light[b.n++]=r;seen|=1u<<id;at+=span;
    }
    /* Alignment may add at most 8 bytes between even-word commands and
     * the two-word terminator; the zero pair was consumed above. */
    if(!b.n||at!=len-8||dvr_el_u32(p+at)!=1||dvr_el_u32(p+at+4)!=0x000f023du)return -1;
    *out=b;return 1;
}

/* Bit 0/1: selected words match current raw scratch for that eye;
 * bit 2: both scratch eye vectors differ. A mismatch can be an older
 * published bank, not evidence of corruption or of a stale GL state. */
static inline unsigned dvr_el_compare(const DvrEyeLightRecord *r,const uint8_t *scratch){
    if(!scratch||!scratch[0x1c]||!!scratch[0x1d]!=r->spot)return 0;
    unsigned flags=0;
    uint32_t xy[2],sx[2]={0},sz[2]={0};uint16_t z[2];
    for(unsigned e=0;e<2;e++){
        xy[e]=dvr_el_u32(scratch+4*e);z[e]=dvr_el_u16(scratch+8+2*e);
        if(r->spot){sx[e]=dvr_el_u32(scratch+12+4*e);sz[e]=dvr_el_u32(scratch+20+4*e);}
        if(xy[e]==r->xy&&z[e]==r->z&&sx[e]==r->spot_xy&&sz[e]==r->spot_z)flags|=1u<<e;
    }
    if(xy[0]!=xy[1]||z[0]!=z[1]||sx[0]!=sx[1]||sz[0]!=sz[1])flags|=4;
    return flags;
}

/* EU 003CBDB8 subtracts 112 from the f32 exponent and truncates the
 * mantissa to ten bits. The ordinary finite normalized encodings have
 * an exact inverse in f32. Do not guess hardware treatment of exponent
 * zero with nonzero fraction or exponent 31: reject those blocks. */
static inline int dvr_el_pos16(uint16_t w,float *out){
    uint32_t e=(w>>10)&31u,m=w&1023u,bits=(uint32_t)(w&0x8000u)<<16;
    if(!e){if(m)return 0;}
    else {if(e==31)return 0;bits|=(e+112u)<<23|m<<13;}
    memcpy(out,&bits,4);return 1;
}

/* EU 003CC11C literal pool 003CC1A8..BC: 0, 2, 2048, 4096,
 * 4096, 8191. The packed spot direction is signed 13-bit /2048,
 * not an unsigned color or position float. */
static inline int dvr_el_spot13(uint32_t w,float *out){
    if(w>8191u)return 0;
    int v=(int)w;if(v&4096)v-=8192;
    *out=(float)v*(1.0f/2048.0f);return 1;
}

/* Whole-block decode: caller retains the old native state if any
 * selected component is outside the proven subset. No partial write. */
static inline int dvr_el_vectors(const DvrEyeLightBlock *b,DvrEyeLightVectors *out){
    DvrEyeLightVectors v={0};
    if(!b->n||b->n>8)return 0;
    v.n=b->n;
    for(unsigned i=0;i<b->n;i++){
        const DvrEyeLightRecord *r=&b->light[i];DvrEyeLightVector *l=&v.light[i];
        l->id=r->id;l->has_spot=r->spot;
        if(r->id>=8||r->spot>1||!dvr_el_pos16((uint16_t)r->xy,&l->pos[0])||
           !dvr_el_pos16((uint16_t)(r->xy>>16),&l->pos[1])||!dvr_el_pos16(r->z,&l->pos[2]))return 0;
        if(r->spot&&(!dvr_el_spot13(r->spot_xy&0xffffu,&l->spot[0])||
           !dvr_el_spot13(r->spot_xy>>16,&l->spot[1])||!dvr_el_spot13(r->spot_z,&l->spot[2])))return 0;
    }
    *out=v;return 1;
}
#endif
