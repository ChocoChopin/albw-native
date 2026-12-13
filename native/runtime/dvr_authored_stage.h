/* A deliberately small, read-only BYAML v1 reader for the resident visual
 * stage. Data comes from the user's ROM at runtime. No stage object is
 * instantiated as an actor here: no collision, events or transition calls.
 * The actual game loads the same authored stage normally when Link arrives.
 */
#ifndef DVR_AUTHORED_STAGE_H
#define DVR_AUTHORED_STAGE_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
typedef struct { const uint8_t *p; size_t n; uint32_t keys,strings,root; } DvrByaml;
typedef struct { uint32_t value; unsigned type; } DvrByValue;
static inline int dby_range(const DvrByaml *b,uint64_t p,uint64_t n){
    return p<=b->n&&n<=b->n-p;
}
static inline uint32_t dby_word(const DvrByaml *b,uint32_t o){
    uint32_t v=0;
    if(dby_range(b,o,4))memcpy(&v,b->p+o,4);
    return v;
}
static inline int dby_open(DvrByaml *b,const void *p,size_t n){
    *b=(DvrByaml){p,n,0,0,0};
    if(n<16||memcmp(p,"YB\1\0",4))return 0;
    b->keys=dby_word(b,4);b->strings=dby_word(b,8);b->root=dby_word(b,12);
    return dby_range(b,b->root,4)&&b->p[b->root]==0xc1;
}
static inline const char *dby_str(const DvrByaml *b,uint32_t table,uint32_t i){
    if(!table||!dby_range(b,table,4)||b->p[table]!=0xc2||
       i>=dby_word(b,table)>>8||!dby_range(b,(uint64_t)table+4+4ull*i,4))return NULL;
    uint64_t o=(uint64_t)table+dby_word(b,table+4+4*i);
    if(o>=b->n||!memchr(b->p+o,0,b->n-o))return NULL;
    return (const char *)(b->p+o);
}
static inline DvrByValue dby_get(const DvrByaml *b,uint32_t dict,const char *key){
    DvrByValue no={0,0};
    if(!dby_range(b,dict,4)||b->p[dict]!=0xc1)return no;
    uint32_t n=dby_word(b,dict)>>8;
    if(!dby_range(b,(uint64_t)dict+4,8ull*n))return no;
    for(uint32_t i=0;i<n;i++){
        uint32_t o=dict+4+8*i,k=dby_word(b,o);
        const char *s=dby_str(b,b->keys,k&0xffffff);
        if(s&&!strcmp(s,key))return (DvrByValue){dby_word(b,o+4),k>>24};
    }
    return no;
}
static inline uint32_t dby_count(const DvrByaml *b,DvrByValue a){
    if(a.type!=0xc0||!dby_range(b,a.value,4)||b->p[a.value]!=0xc0)return 0;
    uint32_t n=dby_word(b,a.value)>>8;
    return dby_range(b,(uint64_t)a.value+4,((n+3ull)&~3ull)+4ull*n)?n:0;
}
static inline DvrByValue dby_at(const DvrByaml *b,DvrByValue a,uint32_t i){
    uint32_t n=dby_count(b,a);
    if(i>=n)return (DvrByValue){0,0};
    return (DvrByValue){dby_word(b,a.value+4+((n+3)&~3u)+4*i),b->p[a.value+4+i]};
}
static inline int dby_int(DvrByValue v,int fallback){
    return v.type==0xd1||v.type==0xd0?(int32_t)v.value:fallback;
}
static inline int dby_float(DvrByValue v,float *out){
    if(v.type==0xd2)memcpy(out,&v.value,4);
    else if(v.type==0xd1)*out=(float)(int32_t)v.value;
    else return 0;
    return isfinite(*out);
}
static inline int dby_floats(const DvrByaml *b,DvrByValue a,float *out,uint32_t n){
    if(dby_count(b,a)!=n)return 0;
    for(uint32_t i=0;i<n;i++)if(!dby_float(dby_at(b,a,i),out+i))return 0;
    return 1;
}
/* Course placement + stage SRT. Original nw/sead convention is scale,
 * Euler degrees, translation; the first authored visual profiles verified
 * below use zero X/Z rotation and unit scale except the occasional yaw.
 * Reject nonzero X/Z rather than guess an Euler order. */
static inline int dvr_authored_matrix(const float s[9],const float origin[3],float m[12]){
    for(int i=0;i<9;i++)if(!isfinite(s[i]))return 0;
    if(fabsf(s[3])>.001f||fabsf(s[5])>.001f)return 0;
    for(int i=0;i<3;i++)if(s[i]<=0||s[i]>32)return 0;
    float y=s[4]*0.01745329251994329577f,c=cosf(y),q=sinf(y);
    float w[12]={c*s[0],0,q*s[2],origin[0]+s[6],
                 0,s[1],0,origin[1]+s[7],
                 -q*s[0],0,c*s[2],origin[2]+s[8]};
    memcpy(m,w,sizeof w);return 1;
}
#endif
