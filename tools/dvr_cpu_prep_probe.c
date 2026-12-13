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
