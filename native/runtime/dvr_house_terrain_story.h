#ifndef DVR_HOUSE_TERRAIN_STORY_H
#define DVR_HOUSE_TERRAIN_STORY_H

#include "../route/route.h"

/* Original FieldLight27 UNQ17, fld_o_2C, MapField ARG4=4 ARG6=233.
 * EU 004D2668..004D2690 calls 00588BC8 then 001340A4: before nodes
 * are visible for a false predicate, after nodes for a true predicate.
 * 00584B6C translates event 233 to bit 221 at EventMgr+0x48.
 * The retained terrain is built without the MapField actor constructor. */
enum { DVR_HOUSE_TERRAIN_BYTES=386236, DVR_HOUSE_EVENT_BIT=221,
       DVR_HOUSE_SHAPES=24, DVR_HOUSE_MATERIALS=19, DVR_HOUSE_NODES=299 };

static inline int dvr_house_story_asset(const uint8_t *p,size_t n){
    if(!p||n!=DVR_HOUSE_TERRAIN_BYTES)return 0;
    uint64_t h=UINT64_C(14695981039346656037);
    for(size_t i=0;i<n;i++)h=(h^p[i])*UINT64_C(1099511628211);
    return h==UINT64_C(0x33eda9b21ba41a55);
}

static inline uint8_t *dvr_house_owned_span(uint32_t block,size_t n,uint32_t p,size_t bytes){
    if(!block||p<block||p-block>n||bytes>n-(p-block))return NULL;
    return GPTR_TO(uint8_t,p);
}

int func_004CEA18(uint32_t model,int on,uint32_t index);

/* Apply only the six exact before/after shapes (five distinct nodes).
 * Validate the complete selected set before the first write. Native list
 * order is authoritative, particularly the shared before014 node; call
 * the original shape setter to retain its material-dirty semantics.
 * Unknown live event (-1) suppresses both mutually exclusive variants,
 * leaving every other authored node, including the slit, unchanged. */
static inline int dvr_house_story_apply(uint32_t block,size_t bytes,uint32_t model,int event){
    static const uint16_t nodes[]={26,27,33,35,37,37};
    static const uint16_t mats[]={18,17,4,16,17,5};
    uint8_t *m=dvr_house_owned_span(block,bytes,model,0x190);
    if(!m||event< -1||event>1)return -1;
    uint8_t *mask=dvr_house_owned_span(block,bytes,RF(m,0x28,uint32_t),(DVR_HOUSE_NODES+7)/8);
    if(!mask)return -1;
    int changes=0;
    for(unsigned i=0;i<5;i++){
        unsigned node=nodes[i],want=event>=0&&(i<2?event:!event);
        changes+=!!(mask[node/8]&(1u<<(node%8)))!=want;
    }
    if(!changes)return 0;
    if(RF(m,0x5c,uint32_t)!=DVR_HOUSE_SHAPES)return -1;
    uint8_t *list=dvr_house_owned_span(block,bytes,RF(m,0x64,uint32_t),4*DVR_HOUSE_SHAPES);
    uint8_t *holder=dvr_house_owned_span(block,bytes,RF(m,0x20,uint32_t),4);
    uint8_t *materials=holder?dvr_house_owned_span(block,bytes,RF(holder,0,uint32_t),DVR_HOUSE_MATERIALS*0x154):NULL;
    if(!list||!materials)return -1;
    unsigned seen=0,first[5]={0};
    for(unsigned i=0;i<DVR_HOUSE_SHAPES;i++){
        uint8_t *shape=dvr_house_owned_span(block,bytes,RF(list,4*i,uint32_t),0x94);
        uint8_t *mesh=shape?dvr_house_owned_span(block,bytes,RF(shape,0x90,uint32_t),0x38):NULL;
        if(!mesh)return -1;
        unsigned node=RF(mesh,4,uint16_t),mat=RF(mesh,0,uint16_t);
        if(node>=DVR_HOUSE_NODES||mat>=DVR_HOUSE_MATERIALS)return -1;
        unsigned matching=0;
        for(unsigned j=0;j<6;j++)if(node==nodes[j]){
            matching=1;
            if(mat!=mats[j])continue;
            if(seen&(1u<<j))return -1;
            unsigned k=j<5?j:4;
            if(k!=4||!(seen&0x30))first[k]=i;
            seen|=1u<<j;matching=2;break;
        }
        if(matching==1)return -1;
    }
    if(seen!=0x3f)return -1;
    for(unsigned i=0;i<5;i++){
        unsigned node=nodes[i],want=event>=0&&(i<2?event:!event);
        if(!!(mask[node/8]&(1u<<(node%8)))!=want)
            func_004CEA18(model,(int)want,first[i]);
    }
    return changes;
}
#endif
