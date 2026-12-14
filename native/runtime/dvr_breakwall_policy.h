#ifndef DVR_BREAKWALL_POLICY_H
#define DVR_BREAKWALL_POLICY_H

/* Exact FieldLight33 placements, independently checked against the
 * original stage, factory, constructor, BCH node dictionary and course
 * flag ownership by tools/dvr_breakwall_source_audit.py. No other wall
 * profile is admitted. The original actor remains the gameplay owner. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "dvr_authored_stage.h"

enum { DVR_BREAKWALL_COUNT=3, DVR_COURSE_FLAG_BYTES=32 };
typedef struct {
    int id,profile,unq,serial,bit,meshes,materials,nodes;
    const char *name,*path;
    size_t bytes;
    uint64_t hash;
    float local[3],world[3];
} DvrBreakwall;
static const DvrBreakwall dvr_breakwalls[DVR_BREAKWALL_COUNT]={
    {533,210,321,36,146,7,4,2,"WallBreakO33A","World/Actor/WallBreakO33A.bch",14268,UINT64_C(0x895fb07c31a39df9),{5.75f,0,-23},{5.75f,0,73}},
    {534,211,322,37,147,7,4,2,"WallBreakO33B","World/Actor/WallBreakO33B.bch",14356,UINT64_C(0xc13a156fd1e14a3),{23.25f,-3,13},{23.25f,-3,109}},
    {239,203,336,49,151,1,1,1,"WallBreakFieldLight","World/Actor/WallBreakFieldLight.bch",13568,UINT64_C(0xb52b51e2080f0fdf),{23.25f,0,-23},{23.25f,0,73}},
};
static inline const DvrBreakwall *dvr_breakwall(unsigned key){
    return key&&key<=DVR_BREAKWALL_COUNT?dvr_breakwalls+key-1:NULL;
}
static inline unsigned dvr_breakwall_name(const char *name){
    if(name)for(unsigned i=0;i<DVR_BREAKWALL_COUNT;i++)
        if(!strcmp(name,dvr_breakwalls[i].name))return i+1;
    return 0;
}
static inline int dvr_breakwall_asset(unsigned key,const uint8_t *p,size_t n){
    const DvrBreakwall *w=dvr_breakwall(key);
    if(!w||!p||n!=w->bytes)return 0;
    uint64_t h=UINT64_C(14695981039346656037);
    for(size_t i=0;i<n;i++)h=(h^p[i])*UINT64_C(1099511628211);
    return h==w->hash;
}
static inline int dvr_breakwall_common_asset(const uint8_t *p,size_t n){
    if(!p||n!=435020u)return 0;
    uint64_t h=UINT64_C(14695981039346656037);
    for(size_t i=0;i<n;i++)h=(h^p[i])*UINT64_C(1099511628211);
    return h==UINT64_C(0x691eb720b6bd0628);
}
/* The native 004ABFD8 selects an inline course owner (map+0x44+course*0x16c)
 * before 001BBF3C loads its 32-byte flag bank. Reject mismatched course,
 * null/overflow owner, pending load, and all other flag domains. */
static inline int dvr_course_flag_owner(uint32_t map,uint32_t owner,int course,int pending){
    return map&&course==0&&pending==-1&&map<=UINT32_MAX-0x1b0u&&owner==map+0x44u;
}
static inline int dvr_breakwall_match(unsigned key,int course,const float m[12]){
    const DvrBreakwall *w=dvr_breakwall(key);
    if(!w||course!=0||!m)return 0;
    const float expected[]={1,0,0,w->world[0],0,1,0,w->world[1],0,0,1,w->world[2]};
    for(unsigned i=0;i<12;i++)if(!isfinite(m[i])||fabsf(m[i]-expected[i])>(i%4==3?.12f:.001f))return 0;
    return 1;
}
static inline unsigned dvr_breakwall_authored(const DvrByaml *b,DvrByValue e,int course,int scene,const float origin[3],float world[12]){
    if(!b||e.type!=0xc1||course!=0||scene!=32||!origin||!world||
       origin[0]!=0.f||origin[1]!=0.f||origin[2]!=96.f||
       dby_int(dby_get(b,e.value,"TYP"),-1)!=1||dby_int(dby_get(b,e.value,"CLP"),-1)!=0)return 0;
    int id=dby_int(dby_get(b,e.value,"ID"),-1),unq=dby_int(dby_get(b,e.value,"UNQ"),-1),ser=dby_int(dby_get(b,e.value,"SER"),-1);
    for(unsigned i=0;i<DVR_BREAKWALL_COUNT;i++){
        const DvrBreakwall *w=dvr_breakwalls+i;
        if(id!=w->id||unq!=w->unq||ser!=w->serial)continue;
        DvrByValue flg=dby_get(b,e.value,"FLG"),arg=dby_get(b,e.value,"ARG");
        DvrByValue lnk=dby_get(b,e.value,"LNK"),ril=dby_get(b,e.value,"RIL");
        if(dby_count(b,flg)!=4||dby_count(b,arg)!=14||lnk.type!=0xc0||ril.type!=0xc0||dby_count(b,lnk)||dby_count(b,ril))return 0;
        for(unsigned k=0;k<4;k++)if(dby_int(dby_at(b,flg,k),-1)!=0)return 0;
        for(unsigned k=0;k<13;k++)if(dby_int(dby_at(b,arg,k),-1)!=(k==4?3:k==6?w->bit:0))return 0;
        float tail,srt[9];
        if(!dby_float(dby_at(b,arg,13),&tail)||tail!=0.f||!dby_floats(b,dby_get(b,e.value,"SRT"),srt,9))return 0;
        for(unsigned k=0;k<9;k++)if(srt[k]!=(k<3?1.f:k<6?0.f:w->local[k-6]))return 0;
        return dvr_authored_matrix(srt,origin,world)&&dvr_breakwall_match(i+1,course,world)?i+1:0;
    }
    return 0;
}
/* EU309524: after=broken, before=!broken; 00584BEC resolves
 * the named node through the original dictionary: after=0, before=1.
 * Profile203 uses the original whole-model draw-state toggle, not a
 * second mesh. Missing flag data cannot authorize any detached draw. */
static inline int dvr_breakwall_state(unsigned key,const uint8_t *flags,size_t n,uint8_t *mask){
    const DvrBreakwall *w=dvr_breakwall(key);
    if(mask)*mask=0;
    if(!w||!flags||n!=DVR_COURSE_FLAG_BYTES||!mask)return 0;
    unsigned broken=(flags[w->bit>>3]>>(w->bit&7))&1u;
    if(w->nodes==2){*mask=broken?1:2;return 1;}
    *mask=1;
    return !broken;
}

#endif
