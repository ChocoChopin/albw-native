#ifndef DVR_SIGN_SCENERY_POLICY_H
#define DVR_SIGN_SCENERY_POLICY_H

/* Original sign identities: the two profiles use identically named model
 * halves but different BCH files and embedded textures. Retention starts
 * from actual native state, never from a guessed intact authored model. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { DVR_SIGN_NORMAL=277, DVR_SIGN_RENTAL=278, DVR_SIGN_EVENT_BYTES=128,
       DVR_SIGN_COURSE_BIT_BASE=DVR_SIGN_EVENT_BYTES*8 };
typedef struct {
    int course,scene,unq,profile,positive_bit,negative_bit;
    float pos[3];
} DvrSignPlacement;
static const DvrSignPlacement dvr_sign_placements[]={
#include "dvr_sign_placements.inc"
};
enum { DVR_SIGN_PLACEMENT_COUNT=sizeof dvr_sign_placements/sizeof *dvr_sign_placements };

static inline int dvr_sign_texture_profile(const void *name,size_t n){
    if(!name)return 0;
    if(n>=sizeof "Signboard"&&!memcmp(name,"Signboard",sizeof "Signboard"))return DVR_SIGN_NORMAL;
    if(n>=sizeof "SignboardRental"&&!memcmp(name,"SignboardRental",sizeof "SignboardRental"))return DVR_SIGN_RENTAL;
    return 0;
}
static inline const char *dvr_sign_asset_path(int profile){
    return profile==DVR_SIGN_NORMAL?"World/Actor/Signboard.bch":
           profile==DVR_SIGN_RENTAL?"World/Actor/SignboardRental.bch":NULL;
}
static inline int dvr_sign_asset_guard(int profile,const uint8_t *data,size_t n){
    size_t size=profile==DVR_SIGN_NORMAL?22564u:profile==DVR_SIGN_RENTAL?24960u:0;
    if(!size||!data||n!=size)return 0;
    uint64_t h=UINT64_C(14695981039346656037);
    for(size_t i=0;i<n;i++)h=(h^data[i])*UINT64_C(1099511628211);
    return h==(profile==DVR_SIGN_NORMAL?UINT64_C(0x35d1c23e9ce85eee):UINT64_C(0xbf762af4275541c6));
}

/* Return a nonzero, unique original placement identity. A moved/broken
 * upper half must not become a second detached sign. Native actors retain
 * their own positions, updates, and collision. */
static inline unsigned dvr_sign_match(int course,int profile,const float w[12]){
    unsigned key=0;
    for(unsigned i=0;i<DVR_SIGN_PLACEMENT_COUNT;i++){
        const DvrSignPlacement *p=dvr_sign_placements+i;
        if(p->course!=course||p->profile!=profile||
           !(fabsf(p->pos[0]-w[3])<.12f&&fabsf(p->pos[1]-w[7])<.2f&&fabsf(p->pos[2]-w[11])<.12f))continue;
        if(key)return 0;
        key=i+1;
    }
    return key;
}
static inline const DvrSignPlacement *dvr_sign_placement(unsigned key){
    return key&&key<=DVR_SIGN_PLACEMENT_COUNT?dvr_sign_placements+key-1:NULL;
}

/* Category3 is independently proven only for this exact original sign.
 * The encoded bit cannot be mistaken for a category4 event bit. */
static inline int dvr_sign_course_negative(const DvrSignPlacement *p){
    return p&&p->course==0&&p->scene==34&&p->unq==235&&p->profile==DVR_SIGN_NORMAL&&
           p->positive_bit==-1&&p->negative_bit==DVR_SIGN_COURSE_BIT_BASE+171;
}
/* EU 001e6af8 rejects the negative predicate before checking the positive
 * predicate (547510/547af8). Category4 reads the translated event bit;
 * the exact category3 negative predicate reads the validated course bank. */
static inline int dvr_sign_allowed(unsigned key,const uint8_t *events,const uint8_t *course_flags){
    const DvrSignPlacement *p=dvr_sign_placement(key);
    if(!p)return 0;
    if(dvr_sign_course_negative(p))
        return course_flags&&!(course_flags[171/8]&(1u<<(171%8)));
    int a=p->positive_bit,b=p->negative_bit;
    if(a< -1||b< -1||a>=DVR_SIGN_EVENT_BYTES*8||b>=DVR_SIGN_EVENT_BYTES*8)return 0;
    if((a>=0||b>=0)&&!events)return 0;
    return (b<0||!(events[b/8]&(1u<<(b%8))))&&
           (a<0||(events[a/8]&(1u<<(a%8))));
}

#endif
