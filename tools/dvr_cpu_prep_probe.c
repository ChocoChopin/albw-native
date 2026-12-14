/* Host-only experiment. No guest pointers, GL, runtime registration or game
 * process. Extracted production hash/index kernels come from the runner.
 * Benchmark compares identical immutable asset bytes and deterministic results;
 * it is NOT a benchmark of canonical frame execution. */
#include <assert.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "romfs.h"
#include "yaz0.h"
#include "sarc.h"
#include "bch.h"
#include "texdecode.h"
#include "dvr_replay_range.h"
#include "dvr_replay_compare.h"
#include "dvr_cpu_prep_kernels.inc"

enum { MAX_JOBS=8192, MAX_THREADS=4, RAW_CAP=64*1024*1024,
       RGBA_CAP=128*1024*1024, DEDUP_CAP=2*MAX_JOBS, TEX=1, INDEX=2 };
typedef struct {
    uint32_t id,kind,fmt,w,h,count,u16;
    uint64_t resource_id,resource_generation;
    size_t off,n,rgba_off,rgba_n;
} Job;
typedef struct {
    Job *job;
    uint8_t *bytes;
    size_t count,n,rgba_n;
    uint64_t generation;
} Input;
typedef struct {
    uint64_t generation,resource_id,resource_generation,hash;
    uint32_t id,lo,hi;
    int status;
} Result;
typedef struct {
    Result *row;
    uint8_t *rgba;
    size_t count,rgba_n;
} Output;
typedef struct {
    const Input *in;
    Output *out;
    int decode;
    atomic_size_t next;
} Batch;
typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t start,done;
    pthread_t thread[MAX_THREADS-1];
    unsigned helpers,pending;
    uint64_t dispatch;
    int stop;
    Batch batch;
} Pool;
static void die(const char *s){fprintf(stderr,"FAIL: %s\n",s);exit(2);}
static void require(int cond,const char *s){if(!cond)die(s);}
static void *alloc(size_t n){void *p=malloc(n?n:1);if(!p)die("allocation");return p;}
static double now_ms(void){
    struct timespec t;
    require(clock_gettime(CLOCK_MONOTONIC,&t)==0,"clock");
    return 1000.0*t.tv_sec+1e-6*t.tv_nsec;
}
static void input_init(Input *s){
    memset(s,0,sizeof *s);
    s->job=alloc(MAX_JOBS*sizeof *s->job);
    s->bytes=alloc(RAW_CAP);
}
static void input_free(Input *s){free(s->job);free(s->bytes);memset(s,0,sizeof *s);}
static void output_init(Output *out,const Input *s){
    out->count=s->count;out->rgba_n=s->rgba_n;
    out->row=alloc(s->count*sizeof *out->row);out->rgba=alloc(s->rgba_n);
}
static void output_free(Output *out){free(out->row);free(out->rgba);}
static int job_valid(const Job *j,size_t n,size_t rgba_n){
    if(j->off>n||j->n>n-j->off||!j->n)return 0;
    if(j->kind==TEX){
        if(j->w<8||j->w>4096||j->h<8||j->h>4096||j->w%8||j->h%8||
           j->fmt>=TEXFMT_COUNT||j->n!=texfmt_size(j->fmt,j->w,j->h))return 0;
        size_t pixels=(size_t)j->w*j->h*4;
        return j->rgba_n==pixels&&j->rgba_off<=rgba_n&&pixels<=rgba_n-j->rgba_off;
    }
    return j->kind==INDEX&&j->count&&j->u16<=1&&
        (uint64_t)j->count*(1+j->u16)==j->n&&!(j->off&j->u16)&&j->rgba_n==0;
}
static int append(Input *s,Job j,const uint8_t *data){
    if(!data||!j.n||s->count>=MAX_JOBS)return 0;
    /* Index scan reads aligned u16; source bytes are owned and copied. */
    size_t off=(s->n+7u)&~(size_t)7;
    if(off>RAW_CAP||j.n>RAW_CAP-off||s->rgba_n>RGBA_CAP||
       j.rgba_n>RGBA_CAP-s->rgba_n)return 0;
    j.id=(uint32_t)s->count;j.off=off;j.rgba_off=s->rgba_n;
    j.resource_id=s->count+1;j.resource_generation=1;
    if(!job_valid(&j,off+j.n,s->rgba_n+j.rgba_n))return 0;
    memset(s->bytes+s->n,0,off-s->n);
    memcpy(s->bytes+off,data,j.n);
    s->job[s->count++]=j;s->n=off+j.n;s->rgba_n+=j.rgba_n;
    return 1;
}
/* The producer has exclusive ownership while publishing. The snapshot
 * contains offsets and private copies, never references to the source arena. */
static int snapshot(Input *dst,const Input *src,uint64_t generation){
    if(!generation||generation<=dst->generation||src->count>MAX_JOBS||
       src->n>RAW_CAP||src->rgba_n>RGBA_CAP)return 0;
    size_t end=0,rgba_end=0;
    for(size_t i=0;i<src->count;i++){
        const Job *j=&src->job[i];
        if(j->id!=i||!j->resource_id||!j->resource_generation||
           !job_valid(j,src->n,src->rgba_n)||j->off<end||
           j->rgba_off!=rgba_end)return 0;
        end=j->off+j->n;rgba_end+=j->rgba_n;
    }
    if(rgba_end!=src->rgba_n)return 0;
    memcpy(dst->job,src->job,src->count*sizeof *src->job);
    memcpy(dst->bytes,src->bytes,src->n);
    dst->count=src->count;dst->n=src->n;dst->rgba_n=src->rgba_n;
    dst->generation=generation;
    return 1;
}
static Result run_one(const Input *s,Output *o,size_t i,int decode){
    const Job *j=&s->job[i];const uint8_t *p=s->bytes+j->off;
    Result r={.generation=s->generation,.id=j->id,.resource_id=j->resource_id,
              .resource_generation=j->resource_generation};
    if(j->kind==TEX){
        r.hash=tex_hash_fast(p,j->n);
        if(decode)r.status=tex_decode(j->fmt,p,j->w,j->h,o->rgba+j->rgba_off);
    }else idx_scan(p,j->u16,j->count,&r.lo,&r.hi);
    return r;
}
static void work(Batch *b){
    /* Disjoint output slots and RGBA ranges. No ordering dependence on
     * execution completion. Owner consumes by original ordinal only. */
    for(;;){
        size_t i=atomic_fetch_add_explicit(&b->next,1,memory_order_relaxed);
        if(i>=b->in->count)break;
        b->out->row[i]=run_one(b->in,b->out,i,b->decode);
    }
}
static void *worker(void *arg){
    Pool *p=arg;uint64_t last=0;
    pthread_mutex_lock(&p->lock);
    for(;;){
        while(!p->stop&&p->dispatch==last)pthread_cond_wait(&p->start,&p->lock);
        if(p->stop)break;
        last=p->dispatch;
        pthread_mutex_unlock(&p->lock);
        work(&p->batch);
        pthread_mutex_lock(&p->lock);
        if(!--p->pending)pthread_cond_signal(&p->done);
    }
    pthread_mutex_unlock(&p->lock);
    return NULL;
}
static void pool_init(Pool *p,unsigned total){
    memset(p,0,sizeof *p);
    require(total>=1&&total<=MAX_THREADS,"thread count");
    p->helpers=total-1;
    require(!pthread_mutex_init(&p->lock,NULL),"mutex");
    require(!pthread_cond_init(&p->start,NULL)&&!pthread_cond_init(&p->done,NULL),"condition");
    atomic_init(&p->batch.next,0);
    for(unsigned i=0;i<p->helpers;i++)
        require(!pthread_create(&p->thread[i],NULL,worker,p),"worker create");
}
static void pool_free(Pool *p){
    pthread_mutex_lock(&p->lock);p->stop=1;
    pthread_cond_broadcast(&p->start);pthread_mutex_unlock(&p->lock);
    for(unsigned i=0;i<p->helpers;i++)pthread_join(p->thread[i],NULL);
    pthread_cond_destroy(&p->done);pthread_cond_destroy(&p->start);pthread_mutex_destroy(&p->lock);
}
static void serial(const Input *s,Output *o,int decode){
    for(size_t i=0;i<s->count;i++)o->row[i]=run_one(s,o,i,decode);
}
static int same_texture(const Input *s,const Job *a,const Job *b){
    return a->kind==TEX&&b->kind==TEX&&a->fmt==b->fmt&&a->w==b->w&&
        a->h==b->h&&a->n==b->n&&!memcmp(s->bytes+a->off,s->bytes+b->off,a->n);
}
/* Compare eliminating repeated pure decode work BEFORE threading it.
 * Rebuild the table each batch; exact bytes, not hash alone, establish
 * equality. Preserve separate resource generations/ordinals and separate
 * output ranges. This shares no canonical GPU object or sampler state. */
static size_t serial_dedup(const Input *s,Output *o,uint32_t *table){
    memset(table,0,DEDUP_CAP*sizeof *table);
    size_t hits=0;
    for(size_t i=0;i<s->count;i++){
        const Job *j=&s->job[i];
        if(j->kind!=TEX){o->row[i]=run_one(s,o,i,1);continue;}
        Result r={.generation=s->generation,.resource_id=j->resource_id,
                  .resource_generation=j->resource_generation,.id=j->id};
        r.hash=tex_hash_fast(s->bytes+j->off,j->n);
        size_t slot=(size_t)(r.hash^(r.hash>>32))&(DEDUP_CAP-1);
        while(table[slot]){
            size_t k=table[slot]-1;
            if(o->row[k].hash==r.hash&&same_texture(s,j,&s->job[k]))break;
            slot=(slot+1)&(DEDUP_CAP-1);
        }
        if(table[slot]){
            size_t k=table[slot]-1;
            r.status=o->row[k].status;
            if(!r.status)memcpy(o->rgba+j->rgba_off,o->rgba+s->job[k].rgba_off,j->rgba_n);
            hits++;
        }else{
            r.status=tex_decode(j->fmt,s->bytes+j->off,j->w,j->h,o->rgba+j->rgba_off);
            table[slot]=(uint32_t)i+1;
        }
        o->row[i]=r;
    }
    return hits;
}
static void parallel(Pool *p,const Input *s,Output *o,int decode){
    pthread_mutex_lock(&p->lock);
    require(!p->pending,"overlapping dispatch");
    p->batch.in=s;p->batch.out=o;p->batch.decode=decode;
    atomic_store_explicit(&p->batch.next,0,memory_order_relaxed);
    p->pending=p->helpers;p->dispatch++;
    pthread_cond_broadcast(&p->start);pthread_mutex_unlock(&p->lock);
    work(&p->batch); /* render owner participates in CPU-only proof */
    pthread_mutex_lock(&p->lock);
    while(p->pending)pthread_cond_wait(&p->done,&p->lock);
    pthread_mutex_unlock(&p->lock);
}
static int valid_results(const Output *o,const Input *s){
    if(o->count!=s->count||o->rgba_n!=s->rgba_n)return 0;
    for(size_t i=0;i<o->count;i++)
        if(o->row[i].generation!=s->generation||o->row[i].id!=i||o->row[i].status||
           o->row[i].resource_id!=s->job[i].resource_id||
           o->row[i].resource_generation!=s->job[i].resource_generation)return 0;
    return 1;
}
static void equal(const Output *a,const Output *b,const Input *s,int decode){
    require(a->count==b->count&&a->rgba_n==b->rgba_n,"output shape");
    require(valid_results(b,s),"generation, order or compute error");
    for(size_t i=0;i<a->count;i++){
        const Result *x=&a->row[i],*y=&b->row[i];
        require(x->hash==y->hash&&x->lo==y->lo&&x->hi==y->hi&&x->status==y->status,
                "serial/parallel result mismatch");
    }
    if(decode)require(!memcmp(a->rgba,b->rgba,a->rgba_n),"decoded RGBA mismatch");
}
static int contains(const BchFile *b,const uint8_t *p,size_t n){
    uintptr_t base=(uintptr_t)b->data,x=(uintptr_t)p;
    return x>=base&&x-base<=b->size&&n<=b->size-(x-base);
}
static unsigned skipped;
/* Static asset census: the canonical H3D draw sets (0,0,0,1) on every
 * register with no array, then writes each authored fixed attribute. A
 * default immediately overwritten by a fixed write can be omitted without
 * changing the final generic values. Counts are per source submesh, never
 * claims about actual visibility, instances or per-frame GPU submission. */
static struct {
    size_t meshes, submeshes, default_calls, fixed_calls, overwritten;
} attr_census;
static void count_attrs(const BchMesh *m){
    unsigned arrays=0,fixed=0, fixed_calls=0;
    for(int k=0;k<m->attr_count;k++){
        const BchAttrib *a=&m->attrs[k];
        if(a->semantic>=12)continue;
        if(a->fixed){fixed|=1u<<a->semantic;fixed_calls++;}
        else arrays|=1u<<a->semantic;
    }
    size_t submeshes=0;
    for(int k=0;k<m->submesh_count;k++)
        if(m->submeshes[k].index_count)submeshes++;
    attr_census.meshes++;
    attr_census.submeshes+=submeshes;
    attr_census.default_calls+=submeshes*(12u-(unsigned)__builtin_popcount(arrays));
    attr_census.fixed_calls+=submeshes*fixed_calls;
    attr_census.overwritten+=submeshes*(unsigned)__builtin_popcount(fixed&~arrays);
}
static void attr_census_selftest(void){
    BchSubMesh sub[3]={{.index_count=1},{.index_count=0},{.index_count=2}};
    BchMesh m={.attr_count=6,.submesh_count=3,.submeshes=sub};
    m.attrs[0]=(BchAttrib){.semantic=0};
    m.attrs[1]=(BchAttrib){.semantic=1,.fixed=1};
    m.attrs[2]=(BchAttrib){.semantic=1,.fixed=1};
    m.attrs[3]=(BchAttrib){.semantic=2};
    m.attrs[4]=(BchAttrib){.semantic=2,.fixed=1};
    m.attrs[5]=(BchAttrib){.semantic=13,.fixed=1};
    count_attrs(&m);
    require(attr_census.meshes==1&&attr_census.submeshes==2&&
            attr_census.default_calls==20&&attr_census.fixed_calls==6&&
            attr_census.overwritten==2,"attribute census fixed/array overlap and duplicate register");
    memset(&attr_census,0,sizeof attr_census);
}

/* Exact data from the BCH parser, with simulated repeated stereo requests.
 * One vertex generation per mesh, one index generation per submesh. The
 * source archive can be freed after staging: the table retains no pointer.
 * This deliberately models only static, single-buffer original assets;
 * actual live draw counts/ranges/uploads and actor eligibility are separate. */
static struct {
    DvrReplayRangeCache cache;
    uint64_t generation, requests_bytes;
    uint64_t compare_requested,compare_union,compare_spans,compare_intervals;
    uint8_t *stage[2];
    size_t len[2], cap[2], submeshes, skipped, compare_meshes, compare_skipped;
} geometry;
static int64_t geometry_append(void *ctx,uint32_t kind,const void *p,size_t n){
    (void)ctx;
    unsigned k=kind-1;
    size_t at=(geometry.len[k]+15u)&~(size_t)15u;
    if(at>RAW_CAP||n>RAW_CAP-at)return -1;
    if(at+n>geometry.cap[k]){
        size_t cap=geometry.cap[k]?geometry.cap[k]:65536;
        while(cap<at+n)cap*=2;
        void *buf=realloc(geometry.stage[k],cap);
        require(buf!=NULL,"geometry staging allocation");
        geometry.stage[k]=buf;geometry.cap[k]=cap;
    }
    memset(geometry.stage[k]+geometry.len[k],0,at-geometry.len[k]);
    memcpy(geometry.stage[k]+at,p,n);
    geometry.len[k]=at+n;
    return (int64_t)at;
}
static size_t geometry_stage(uint32_t kind,uint64_t generation,const void *p,
                           size_t size,size_t off,size_t n){
    unsigned k=kind-1;
    int64_t pos=dvr_replay_range_stage(&geometry.cache,kind,generation,p,size,off,n,
                                     geometry.len[k],geometry_append,NULL);
    require(pos>=0&&(uint64_t)pos+n<=geometry.len[k]&&
            !memcmp(geometry.stage[k]+pos,(const uint8_t *)p+off,n),
            "geometry exact staged bytes");
    geometry.requests_bytes+=n;
    return (size_t)pos;
}
static void geometry_compare(const BchMesh *m,size_t source_size,size_t source_off,
                             size_t stage_off,uint32_t extent){
    /* Last assignment per register matches normalized H3D attribute capture.
     * Compare the exact full interleaved spans, including intervening bytes,
     * as ip_temporal_geometry does, without inventing a sparse comparison. */
    const BchAttrib *reg[DVR_COMPARE_SPANS]={0};
    for(int i=0;i<m->attr_count;i++)if(m->attrs[i].semantic<DVR_COMPARE_SPANS)
        reg[m->attrs[i].semantic]=&m->attrs[i];
    static const unsigned widths[]={1,1,2,4};
    DvrReplayCompareSpan span[DVR_COMPARE_SPANS];unsigned n=0;
    for(unsigned i=0;i<DVR_COMPARE_SPANS;i++){
        const BchAttrib *a=reg[i];if(!a||a->fixed)continue;
        if(a->type>3||!a->components||a->components>4||
           a->offset+(unsigned)a->components*widths[a->type]>m->stride||
           source_off+a->offset>UINT32_MAX||stage_off+a->offset>UINT32_MAX){
            geometry.compare_skipped++;return;
        }
        size_t len=(size_t)extent*m->stride+a->components*widths[a->type];
        span[n++]=(DvrReplayCompareSpan){(uint32_t)(source_off+a->offset),
                                        (uint32_t)(stage_off+a->offset),len};
    }
    for(unsigned i=0;i<n;i++){
        DvrReplayCompareSpan s=span[i];
        require(s.a<=source_size&&s.length<=source_size-s.a&&s.b<=geometry.len[0]&&
                s.length<=geometry.len[0]-s.b&&
                !memcmp(m->vertices+s.a,geometry.stage[0]+s.b,s.length),"direct real attribute span");
    }
    DvrReplayCompareStats st;
    require(dvr_replay_compare_ranges(m->vertices,source_size,geometry.stage[0],geometry.len[0],span,n,&st),
            "union real attribute span");
    geometry.compare_requested+=st.requested;geometry.compare_union+=st.compared;
    geometry.compare_spans+=n;geometry.compare_intervals+=st.intervals;geometry.compare_meshes++;
}
static void geometry_mesh(const BchFile *b,const BchMesh *m){
    uint64_t vertex_size=(uint64_t)m->vertex_count*m->stride;
    if(m->buffer_count!=1||!vertex_size||vertex_size>RAW_CAP||
       !contains(b,m->vertices,(size_t)vertex_size)){
        for(int q=0;q<m->submesh_count;q++)if(m->submeshes[q].index_count)geometry.skipped++;
        return;
    }
    uint64_t vg=dvr_replay_range_next_generation(&geometry.generation);
    uint64_t ig0=geometry.generation;
    /* Allocate identities once, then repeat precisely the same mesh
     * submesh ranges with each eye. A real runtime may share some index
     * buffers; distinct identities here avoid overstating reuse. */
    for(int q=0;q<m->submesh_count;q++)
        require(dvr_replay_range_next_generation(&geometry.generation)!=0,"index generation");
    for(int eye=0;eye<2;eye++)for(int q=0;q<m->submesh_count;q++){
        const BchSubMesh *sm=&m->submeshes[q];
        if(!sm->index_count)continue;
        uint64_t n=(uint64_t)sm->index_count*(1+sm->index_16bit);
        if(sm->index_16bit>1||n>RAW_CAP||!contains(b,sm->indices,(size_t)n)){
            if(!eye)geometry.skipped++;
            continue;
        }
        uint32_t mn=UINT32_MAX,mx=0;
        for(uint32_t i=0;i<sm->index_count;i++){
            uint32_t v=sm->index_16bit?(uint32_t)(sm->indices[2*i]|sm->indices[2*i+1]<<8):sm->indices[i];
            if(v<mn)mn=v;
            if(v>mx)mx=v;
        }
        if(mx>=m->vertex_count){if(!eye)geometry.skipped++;continue;}
        size_t off=(size_t)mn*m->stride,len=(size_t)(mx-mn+1)*m->stride;
        size_t pos=geometry_stage(DVR_RANGE_VERTEX,vg,m->vertices,(size_t)vertex_size,off,len);
        geometry_stage(DVR_RANGE_INDEX,ig0+(uint64_t)q+1,sm->indices,(size_t)n,0,(size_t)n);
        if(!eye){geometry.submeshes++;geometry_compare(m,(size_t)vertex_size,off,pos,mx-mn);}
    }
}
static void load_bch(Input *s,const uint8_t *p,size_t n){
    if(!bch_is(p,n))return;
    BchFile b={0};
    if(bch_load(&b,p,n)){skipped++;bch_free(&b);return;}
    for(int k=0;k<b.texture_count;k++){
        const BchTexture *t=&b.textures[k];
        if(t->width<8||t->height<8||t->width>4096||t->height>4096||
           t->width%8||t->height%8||t->format<0||t->format>=TEXFMT_COUNT){skipped++;continue;}
        size_t bytes=texfmt_size(t->format,t->width,t->height);
        if(!bytes||bytes>t->size||!contains(&b,t->data,bytes)){skipped++;continue;}
        Job j={.kind=TEX,.fmt=t->format,.w=t->width,.h=t->height,.n=bytes,
               .rgba_n=(size_t)t->width*t->height*4};
        require(append(s,j,t->data),"texture snapshot cap/validation");
    }
    for(int m=0;m<b.model_count;m++)
        for(int k=0;k<b.models[m].mesh_count;k++){
            const BchMesh *mesh=&b.models[m].meshes[k];
            count_attrs(mesh);
            geometry_mesh(&b,mesh);
            for(int q=0;q<mesh->submesh_count;q++){
                const BchSubMesh *sm=&mesh->submeshes[q];
                if(!sm->index_count||sm->index_16bit>1){skipped++;continue;}
                uint64_t bytes=(uint64_t)sm->index_count*(1+sm->index_16bit);
                if(bytes>RAW_CAP||!contains(&b,sm->indices,(size_t)bytes)){skipped++;continue;}
                Job j={.kind=INDEX,.count=sm->index_count,.u16=sm->index_16bit,.n=(size_t)bytes};
                require(append(s,j,sm->indices),"index snapshot cap/validation");
            }
        }
    bch_free(&b);
}
static void load_archive(Input *s,const char *path){
    size_t before=s->count,bytes_before=s->n,n=0,dn=0;
    uint8_t *b=romfs_read(path,&n);
    require(b!=NULL,"archive missing");
    uint8_t *d=yaz0_decompress_alloc(b,n,&dn);
    Sarc a={0};
    require(!sarc_open(&a,d?d:b,d?dn:n),"SARC parse");
    for(size_t i=0;i<a.count;i++)load_bch(s,a.files[i].data,a.files[i].size);
    sarc_close(&a);free(d);free(b);
    printf("archive=%s jobs=%zu owned_bytes=%zu\n",path,s->count-before,s->n-bytes_before);
}
static void selftest(void){
    attr_census_selftest();
    Input src,snap;input_init(&src);input_init(&snap);
    uint8_t raw[256];for(unsigned i=0;i<sizeof raw;i++)raw[i]=(uint8_t)(i*13+2);
    uint16_t idx[5]={5,7,2,65535,4};
    Job t={.kind=TEX,.fmt=TEXFMT_RGBA8,.w=8,.h=8,.n=256,.rgba_n=256};
    Job x={.kind=INDEX,.count=5,.u16=1,.n=sizeof idx};
    require(append(&src,t,raw)&&append(&src,x,(const uint8_t *)idx),"fixture append");
    /* Exercise every real decoder branch and unequal job sizes. */
    for(unsigned fmt=0;fmt<TEXFMT_COUNT;fmt++){
        Job j={.kind=TEX,.fmt=fmt,.w=8,.h=8,.n=texfmt_size(fmt,8,8),.rgba_n=256};
        require(append(&src,j,raw),"all formats");
    }
    uint8_t small_indices[4]={3,9,255,0};
    Job xi={.kind=INDEX,.count=4,.n=4};
    require(append(&src,xi,small_indices),"u8 indices");
    require(snapshot(&snap,&src,17),"snapshot");
    Output a,b;output_init(&a,&src);output_init(&b,&src);
    serial(&snap,&a,1);require(valid_results(&a,&snap),"serial");
    require(a.row[1].lo==2&&a.row[1].hi==65535,"index range");
    require(a.row[src.count-1].lo==0&&a.row[src.count-1].hi==255,"u8 range");
    /* Mutation/reuse of producer bytes cannot affect immutable snapshot. */
    memset(src.bytes,0,src.n);
    for(size_t i=0;i<src.count;i++)src.job[i].resource_generation++;
    Pool pool;pool_init(&pool,4);
    parallel(&pool,&snap,&b,1);equal(&a,&b,&snap,1);
    uint32_t *dedup=alloc(DEDUP_CAP*sizeof *dedup);
    require(serial_dedup(&snap,&b,dedup)==1,"exact duplicate decoded once");
    equal(&a,&b,&snap,1);
    require(!same_texture(&snap,&snap.job[0],&snap.job[3]),"different format not shared");
    snap.bytes[snap.job[2].off]^=1;
    require(!same_texture(&snap,&snap.job[0],&snap.job[2]),"different bytes not shared");
    snap.bytes[snap.job[2].off]^=1;
    snap.job[0].resource_generation++;
    require(!valid_results(&b,&snap),"stale resource generation rejected");
    snap.job[0].resource_generation--;
    snap.job[0].resource_id++;
    require(!valid_results(&b,&snap),"resource identity mismatch refused");
    snap.job[0].resource_id--;
    require(!snapshot(&snap,&src,17),"reused batch generation refused");
    require(snapshot(&snap,&src,18),"new generation");
    require(!valid_results(&b,&snap),"stale batch generation rejected");
    parallel(&pool,&snap,&b,1);
    require(valid_results(&b,&snap)&&b.row[0].hash!=a.row[0].hash&&
            b.row[1].lo==0&&b.row[1].hi==0,"changed bytes on reused source");
    require(!valid_results(&a,&snap),"old consumer rejects new generation");
    src.job[1].off=0;
    require(!snapshot(&snap,&src,19),"overlapping raw ranges refused");
    src.job[1].off=snap.job[1].off;
    src.job[2].rgba_off=0;
    require(!snapshot(&snap,&src,19),"overlapping output ranges refused");
    src.job[2].rgba_off=snap.job[2].rgba_off;
    src.job[0].n++;
    require(!snapshot(&snap,&src,19),"bad input bounds rejected");
    free(dedup);pool_free(&pool);output_free(&a);output_free(&b);input_free(&src);input_free(&snap);
    puts("selftest PASS: owned snapshot, exact decoder/index results, exact-content reuse, ordered generation, address reuse, bounds");
}
static int cmp_double(const void *a,const void *b){
    double x=*(const double *)a,y=*(const double *)b;return (x>y)-(x<y);
}
static void report(const char *mode,int decode,double *v,unsigned n){
    qsort(v,n,sizeof *v,cmp_double);
    printf("mode=%s decode=%d n=%u median_ms=%.6f min_ms=%.6f max_ms=%.6f\n",
           mode,decode,n,v[n/2],v[0],v[n-1]);
}
static void fixture(const char *rom,int bench){
    Input src,snap;input_init(&src);input_init(&snap);
    require(!romfs_open(rom),"ROM open");
    load_archive(&src,"Archive/FieldLight25.szs");
    load_archive(&src,"Archive/FieldLight26.szs");
    load_archive(&src,"Archive/FieldLight27.szs");
    romfs_close();
    size_t textures=0,indices=0,rawtex=0,rawidx=0;
    for(size_t i=0;i<src.count;i++){
        if(src.job[i].kind==TEX){textures++;rawtex+=src.job[i].n;}
        else{indices++;rawidx+=src.job[i].n;}
    }
    require(textures&&indices,"nonempty actual asset sample");
    printf("fixture textures=%zu texture_bytes=%zu index_jobs=%zu index_bytes=%zu rgba_bytes=%zu skipped=%u\n",
           textures,rawtex,indices,rawidx,src.rgba_n,skipped);
    printf("static_attr_census meshes=%zu nonempty_submeshes=%zu default_calls=%zu fixed_calls=%zu overwritten_defaults=%zu\n",
           attr_census.meshes,attr_census.submeshes,attr_census.default_calls,attr_census.fixed_calls,attr_census.overwritten);
    require(geometry.submeshes&&geometry.cache.hits&&geometry.cache.requests==4*geometry.submeshes&&
            geometry.requests_bytes==geometry.cache.copied_bytes+geometry.cache.reused_bytes,
            "geometry reuse accounting");
    printf("static_stereo_geometry PASS submeshes=%zu skipped=%zu range_requests=%" PRIu64
           " hits=%" PRIu64 " bypasses=%" PRIu64 " direct_payload_bytes=%" PRIu64
           " copied_payload_bytes=%" PRIu64 " reused_payload_bytes=%" PRIu64
           " staged_vertex_bytes=%zu staged_index_bytes=%zu\n",geometry.submeshes,geometry.skipped,
           geometry.cache.requests,geometry.cache.hits,geometry.cache.bypasses,geometry.requests_bytes,
           geometry.cache.copied_bytes,geometry.cache.reused_bytes,geometry.len[0],geometry.len[1]);
    require(geometry.compare_meshes+geometry.compare_skipped==geometry.submeshes&&
            geometry.compare_requested>=geometry.compare_union&&geometry.compare_meshes,
            "real attribute compare accounting");
    printf("static_attribute_compare PASS submeshes=%zu skipped=%zu spans=%" PRIu64
           " union_intervals=%" PRIu64 " direct_bytes=%" PRIu64 " union_bytes=%" PRIu64 "\n",
           geometry.compare_meshes,geometry.compare_skipped,geometry.compare_spans,
           geometry.compare_intervals,geometry.compare_requested,geometry.compare_union);
    free(geometry.stage[0]);free(geometry.stage[1]);
    Output a,b;output_init(&a,&src);output_init(&b,&src);
    Pool p2,p4;pool_init(&p2,2);pool_init(&p4,4);
    src.generation=1;serial(&src,&a,1);require(valid_results(&a,&src),"fixture serial");
    require(snapshot(&snap,&src,2),"fixture snapshot");
    parallel(&p4,&snap,&b,1);equal(&a,&b,&snap,1);
    puts("actual asset fixture PASS: all texture hash/decoded RGBA and index range results identical");
    /* Exact duplicate content is an elimination opportunity only for
     * resources with independently proven immutable provenance. Hash is
     * a filter; dimensions/format and bytes must still match exactly. */
    size_t duplicates=0,duplicate_raw=0,duplicate_rgba=0;
    for(size_t i=0;i<src.count;i++){
        const Job *j=&src.job[i];if(j->kind!=TEX)continue;
        for(size_t k=0;k<i;k++){
            const Job *prior=&src.job[k];
            if(a.row[k].hash==a.row[i].hash&&same_texture(&src,prior,j)){
                duplicates++;duplicate_raw+=j->n;duplicate_rgba+=j->rgba_n;break;
            }
        }
    }
    printf("exact_duplicate_texture_content jobs=%zu raw_bytes=%zu rgba_bytes=%zu\n",
           duplicates,duplicate_raw,duplicate_rgba);
    uint32_t *dedup=alloc(DEDUP_CAP*sizeof *dedup);
    require(serial_dedup(&src,&b,dedup)==duplicates,"fixture exact duplicate count");
    equal(&a,&b,&src,1);
    puts("actual asset dedup PASS: exact byte reuse, separate resource identities and RGBA outputs");
    if(bench){
        /* Preallocated buffers and persistent workers, but include actual
         * per-batch descriptor/input copy, queue wakeup, compute, join and
         * generation/ordinal validation. No I/O or GL in timed sections.
         * Rotate mode order across repetitions to limit cache/thermal bias. */
        enum { N=9,MODES=6 };
        const char *names[MODES]={"direct_serial","copy_serial","copy_two","copy_four","reuse_validated","dedup_serial"};
        uint64_t gen=2;
        for(int decode=0;decode<=1;decode++){
            unsigned modes=decode?MODES:MODES-1;
            double timings[MODES][N];
            for(unsigned rep=0;rep<N;rep++)
                for(unsigned k=0;k<modes;k++){
                    unsigned m=(k+rep)%modes;
                    double t=now_ms();
                    if(m==4){
                        /* Only valid for retained immutable resource with
                         * unchanged generation, never inferred from address. */
                        require(valid_results(&a,&src),"reuse generation");
                    }else if(m==5){
                        require(serial_dedup(&src,&b,dedup)==duplicates,"timed exact reuse");
                        require(valid_results(&b,&src),"timed dedup results");
                    }else{
                        const Input *in=&src;
                        if(m){require(snapshot(&snap,&src,++gen),"timed snapshot");in=&snap;}
                        if(m==2)parallel(&p2,in,&b,decode);
                        else if(m==3)parallel(&p4,in,&b,decode);
                        else serial(in,&b,decode);
                        require(valid_results(&b,in),"timed results");
                    }
                    timings[m][rep]=now_ms()-t;
                    if(m!=4)equal(&a,&b,m&&m<4?&snap:&src,decode);
                }
            for(unsigned m=0;m<modes;m++)report(names[m],decode,timings[m],N);
        }
    }
    free(dedup);pool_free(&p4);pool_free(&p2);
    output_free(&b);output_free(&a);input_free(&snap);input_free(&src);
}
int main(int argc,char **argv){
    selftest();
    if(argc==1)return 0;
    if(argc!=3||(strcmp(argv[1],"--check")&&strcmp(argv[1],"--bench")))die("usage: probe [--check|--bench ROM]");
    fixture(argv[2],!strcmp(argv[1],"--bench"));
    return 0;
}
