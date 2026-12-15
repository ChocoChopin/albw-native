#ifndef DVR_STREAM_WRITER_LEDGER_H
#define DVR_STREAM_WRITER_LEDGER_H
#include "dvr_command_authored.h"
#include <stdlib.h>
#include <string.h>

/* Consumer-only dataflow. Register addresses are frame-local routing, not
 * identity. The original writer's registration lifetime and semantic bone
 * identify a matrix even if its palette slot changes. Zero row index means
 * unproved (including a write from an untagged raw command). */
typedef struct {
    uint64_t lifetime;
    uint32_t owner,node,resource,skeleton,kind,bone,occurrence;
} DvrWriterKey;
typedef struct {
    DvrWriterKey key;
    DvrCmdWriterGroup group;
    float matrix[12];
    unsigned rows,conflict,uses,blocked;
} DvrWriterValue;
typedef struct { unsigned value,component; } DvrWriterRow;
typedef struct {
    DvrWriterValue *value;
    unsigned *table,capacity,table_size,count,overflow,markers;
    DvrWriterRow row[96];
} DvrWriterLedger;

static inline int dvr_writer_key_equal(const DvrWriterKey *a,const DvrWriterKey *b){
    return a->lifetime==b->lifetime&&a->owner==b->owner&&a->node==b->node&&a->resource==b->resource&&
        a->skeleton==b->skeleton&&a->kind==b->kind&&a->bone==b->bone&&a->occurrence==b->occurrence;
}
static inline uint64_t dvr_writer_hash(const DvrWriterKey *k){
    uint64_t h=k->lifetime;
    h=(h^k->owner)*UINT64_C(1099511628211);h=(h^k->node)*UINT64_C(1099511628211);
    h=(h^k->resource)*UINT64_C(1099511628211);h=(h^k->skeleton)*UINT64_C(1099511628211);
    h=(h^k->kind)*UINT64_C(1099511628211);h=(h^k->bone)*UINT64_C(1099511628211);
    h=(h^k->occurrence)*UINT64_C(1099511628211);
    return h^(h>>32);
}
static inline int dvr_writer_ledger_init(DvrWriterLedger *l,unsigned capacity){
    if(!l||!capacity||capacity>65536)return 0;
    unsigned n=1;while(n<2*capacity)n*=2;
    *l=(DvrWriterLedger){.capacity=capacity,.table_size=n};
    l->value=calloc(capacity,sizeof *l->value);l->table=calloc(n,sizeof *l->table);
    if(!l->value||!l->table){free(l->value);free(l->table);*l=(DvrWriterLedger){0};return 0;}
    return 1;
}
static inline void dvr_writer_ledger_release(DvrWriterLedger *l){
    if(l){free(l->value);free(l->table);*l=(DvrWriterLedger){0};}
}
static inline void dvr_writer_ledger_begin(DvrWriterLedger *l){
    if(l&&l->table){memset(l->table,0,l->table_size*sizeof *l->table);memset(l->row,0,sizeof l->row);
        l->count=l->overflow=l->markers=0;}
}
static inline unsigned dvr_writer_find(const DvrWriterLedger *l,const DvrWriterKey *k){
    if(!l||!l->table_size)return 0;
    unsigned at=(unsigned)dvr_writer_hash(k)&(l->table_size-1);
    for(unsigned n=0;n<l->table_size;n++,at=(at+1)&(l->table_size-1)){
        unsigned v=l->table[at];if(!v)return 0;
        if(dvr_writer_key_equal(&l->value[v-1].key,k))return v;
    }
    return 0;
}
static inline unsigned dvr_writer_insert(DvrWriterLedger *l,const DvrWriterKey *k,const DvrCmdWriterGroup *g){
    if(!l||!l->table_size)return 0;
    unsigned at=(unsigned)dvr_writer_hash(k)&(l->table_size-1);
    for(unsigned n=0;n<l->table_size;n++,at=(at+1)&(l->table_size-1)){
        unsigned v=l->table[at];
        if(!v){
            if(l->count==l->capacity){l->overflow=1;return 0;}
            l->value[l->count]=(DvrWriterValue){.key=*k,.group=*g};l->table[at]=++l->count;return l->count;
        }
        DvrWriterValue *x=&l->value[v-1];
        if(dvr_writer_key_equal(&x->key,k)){
            if(!dvr_cmd_writer_group_equal(&x->group,g))x->conflict=1;
            return v;
        }
    }
    l->overflow=1;return 0;
}
static inline DvrWriterKey dvr_writer_key(const DvrCmdTransformWriter *w,unsigned offset){
    unsigned slot=offset/3;
    return (DvrWriterKey){.lifetime=w->lifetime,.owner=w->owner,.node=w->node,.resource=w->resource,
        .skeleton=w->skeleton,.kind=w->kind,.bone=w->palette_count?w->bone[slot]:0};
}
/* Observe *every* uniform write, including overwrites from unsupported
 * writers. A split palette marker is assembled by original bone identity,
 * not command adjacency. Distinct values for the same semantic matrix in
 * one tick are ambiguous; no replacement may use it. */
static inline void dvr_writer_ledger_write(DvrWriterLedger *l,unsigned reg,unsigned count,const float *rows,const DvrCmdTransformWriter *w){
    if(!l||!l->table)return;
    if(reg>=96||!count||count>96-reg||!rows){l->overflow=1;return;}
    memset(l->row+reg,0,count*sizeof *l->row);
    if(!w)return;
    if(!dvr_cmd_transform_writer_valid(w)||reg!=w->base_register+w->row_offset||count!=w->row_count){l->overflow=1;return;}
    ++l->markers;
    for(unsigned i=0;i<count;i++){
        unsigned off=w->row_offset+i,component=off%3;
        DvrWriterKey key=dvr_writer_key(w,off);unsigned id=dvr_writer_insert(l,&key,&w->group);
        if(!id)continue;
        DvrWriterValue *v=&l->value[id-1];unsigned bit=1u<<component;
        if((v->rows&bit)&&memcmp(v->matrix+4*component,rows+4*i,4*sizeof(float)))v->conflict=1;
        else memcpy(v->matrix+4*component,rows+4*i,4*sizeof(float));
        v->rows|=bit;l->row[reg+i]=(DvrWriterRow){id,component};
    }
}
static inline unsigned dvr_writer_ledger_matrix(const DvrWriterLedger *l,unsigned reg,const float *actual){
    if(!l||reg>93||!actual)return 0;
    unsigned id=l->row[reg].value;if(!id||id>l->count)return 0;
    const DvrWriterValue *v=&l->value[id-1];
    if(v->rows!=7||v->conflict||memcmp(actual,v->matrix,sizeof v->matrix))return 0;
    for(unsigned i=0;i<3;i++)if(l->row[reg+i].value!=id||l->row[reg+i].component!=i)return 0;
    return id;
}
#endif
