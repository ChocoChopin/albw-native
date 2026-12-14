#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "dvr_temporal_geometry.h"
#include "geometry_exact.inc"

static uint32_t rng=0x47c92281;
static uint32_t next(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}

static int old(const DvrCapturedGeometry *a,const InterpDraw *x,
               const DvrCapturedGeometry *b,const InterpDraw *y) {
    Frame p={.vst=(uint8_t *)a->vertex,.ist=(uint8_t *)a->index,.vlen=a->vlen,.ilen=a->ilen};
    Frame q={.vst=(uint8_t *)b->vertex,.ist=(uint8_t *)b->index,.vlen=b->vlen,.ilen=b->ilen};
#if DVR_GEOMETRY_REPORT
    InterpTemporalReport report={0};
    return ip_temporal_geometry(&p,x,&q,y,&report);
#else
    return ip_temporal_geometry(&p,x,&q,y);
#endif
}

static void make(InterpDraw *x,InterpDraw *y,uint8_t a[512],uint8_t b[1024],
                 uint8_t ia[64],uint8_t ib[64],unsigned wide) {
    memset(x,0,sizeof *x);memset(a,0,512);memset(b,0,1024);
    memset(ia,0,64);memset(ib,0,64);
    x->kind=INTERP_DRAW_EXT;x->prim=4;x->count=6;x->index_type=wide?2:1;
    x->prog_name=19;x->ioff=4;
    unsigned min=wide?300:7;
    x->basevertex=-(int32_t)min;
    for(unsigned i=0;i<x->count;i++){
        uint32_t v=min+i%4;
        ia[4+i*x->index_type]=(uint8_t)v;
        if(wide)ia[5+2*i]=(uint8_t)(v>>8);
    }
    x->attr[0]=(InterpAttr){.enabled=1,.count=3,.type=RATTR_FLOAT,.stride=32,.offset=16};
    x->attr[1]=(InterpAttr){.enabled=1,.count=2,.type=RATTR_FLOAT,.stride=32,.offset=28};
    x->attr[2]=(InterpAttr){.enabled=1,.count=4,.type=RATTR_UBYTE,.stride=8,.offset=192};
    x->attr[3].k[3]=1.f;
    *y=*x;y->ioff=16;y->attr[0].offset+=64;y->attr[1].offset+=64;y->attr[2].offset+=320;
    for(unsigned i=0;i<512;i++)a[i]=(uint8_t)next();
    memcpy(b+64,a,160);memcpy(b+320+192,a+192,32);
    memcpy(ib+y->ioff,ia+x->ioff,x->count*x->index_type);
}

int main(void) {
    uint8_t a[512],b[1024],ia[64],ib[64];InterpDraw x,y;
    DvrCapturedGeometry p={a,ia,sizeof a,sizeof ia},q={b,ib,sizeof b,sizeof ib};
    DvrReplayCompareStats st;
    uint64_t direct_bytes=0,union_bytes=0;unsigned equal=0,different=0;
    for(unsigned rep=0;rep<4000;rep++){
        make(&x,&y,a,b,ia,ib,rep&1);
        /* Alternate valid independent buffer mappings, index width and
         * mutations in union spans, padding gaps and fixed constants. */
        if(rep%5==0)b[y.attr[1].offset+next()%104]^=1;
        if(rep%7==0)b[y.attr[2].offset+next()%28]^=1;
        if(rep%11==0)b[400]^=1; /* unrelated gap */
        if(rep%13==0)y.attr[3].k[0]=1.f;
        if(rep%17==0)ib[y.ioff]^=1;
        if(rep%19==0)y.prog_name++;
        if(rep%23==0)y.attr[1].stride++;
        int l=old(&p,&x,&q,&y),r=dvr_temporal_geometry_equal(&p,&x,&q,&y,&st);
        assert(l==r);
        if(r){equal++;direct_bytes+=st.requested;union_bytes+=st.compared;}
        else different++;
    }
    assert(equal&&different&&direct_bytes>union_bytes);
    /* No false identity implication: actor/lifetime admission is separate. */
    make(&x,&y,a,b,ia,ib,1);
    x.temporal.owner=1;y.temporal.owner=2;
    assert(dvr_temporal_geometry_equal(&p,&x,&q,&y,&st));
    assert(st.intervals==2&&st.requested==240&&st.compared==144);
    /* Malformed metadata: old size_t count multiplication can wrap on i386.
     * Do not invoke old code on cases that could read outside the fixture. */
    y=x;x.count=y.count=UINT32_MAX;
    assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));
    make(&x,&y,a,b,ia,ib,1);x.count=y.count=UINT32_C(0x80000000);
    assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));
    make(&x,&y,a,b,ia,ib,1);x.basevertex=y.basevertex=INT_MAX;
    assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));
    make(&x,&y,a,b,ia,ib,1);x.basevertex=y.basevertex=-301;
    assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));
    make(&x,&y,a,b,ia,ib,1);x.ioff=UINT32_MAX;
    assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));
    make(&x,&y,a,b,ia,ib,1);x.attr[0].offset=UINT32_MAX;
    assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));
    make(&x,&y,a,b,ia,ib,1);x.attr[0].stride=y.attr[0].stride=UINT32_MAX;
    assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));
    make(&x,&y,a,b,ia,ib,1);x.attr[0].stride=y.attr[0].stride=0;
    assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));
    make(&x,&y,a,b,ia,ib,1);q.index=NULL;
    assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));q.index=ib;
    q.vertex=NULL;assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));q.vertex=b;
    x.shadow_receiver=1;assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));
    x.shadow_receiver=0;y.instance_count=2;assert(!dvr_temporal_geometry_equal(&p,&x,&q,&y,NULL));
    printf("temporal_geometry integration PASS: 4000 exact production A/B (%u equal, %u different), equal-case spans %llu -> %llu bytes, i386 overflow/bounds/invalid extents rejected\n",
           equal,different,(unsigned long long)direct_bytes,(unsigned long long)union_bytes);

    /* Exact same immutable upload ranges captured at different stage offsets.
     * Attribute 0 and 1 share a slice; attribute 2 is a separate buffer. */
    make(&x,&y,a,b,ia,ib,1);
    DvrImmutableSlice av={.generation=11,.source_offset=200,.stage_offset=16,.length=128,.kind=DVR_RANGE_VERTEX};
    DvrImmutableSlice bv=av;bv.stage_offset=80;
    DvrImmutableSlice av2={.generation=12,.source_offset=0,.stage_offset=192,.length=32,.kind=DVR_RANGE_VERTEX};
    DvrImmutableSlice bv2=av2;bv2.stage_offset=512;
    DvrImmutableSlice ai={.generation=13,.source_offset=0,.stage_offset=4,.length=12,.kind=DVR_RANGE_INDEX};
    DvrImmutableSlice bi=ai;bi.stage_offset=16;
    DvrGeometryProvenance pp={.index=&ai,.attr={&av,&av,&av2},
        .extrema={.generation=13,.source_offset=0,.count=6,.min=300,.max=303,.type=2,.valid=1}};
    DvrGeometryProvenance qq={.index=&bi,.attr={&bv,&bv,&bv2},.extrema=pp.extrema};
    DvrGeometryWork work;
    assert(dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    assert(work.index_proven==12&&work.index_compared==0&&work.index_scanned==0&&
           work.vertex_proven==240&&work.vertex.compared==0);
    /* Same upload bytes do not imply same actor. A different proof
     * generation or source mapping falls back to actual bytes. */
    x.temporal.owner=1;y.temporal.owner=2;
    assert(dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    bv.generation++;assert(dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    assert(work.vertex_proven==28&&work.vertex.compared==116);
    b[y.attr[0].offset+9]^=1;
    assert(!dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    b[y.attr[0].offset+9]^=1;bv.generation--;
    bv.source_offset++;assert(dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    assert(work.vertex.compared==116);bv.source_offset--;
    bv.kind=DVR_RANGE_INDEX;assert(dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    assert(work.vertex.compared==116);bv.kind=DVR_RANGE_VERTEX;
    bv.length=8;assert(dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    assert(work.vertex.compared==116);bv.length=128;
    qq.attr[0]=NULL;assert(dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    assert(work.vertex.compared==108);qq.attr[0]=&bv;
    /* Extrema are separately tied to exact upload generation/count/type.
     * Stale or subrange extrema fall back to the exact index scan. */
    qq.extrema.generation++;assert(dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    assert(work.index_proven==12&&work.index_scanned==12);qq.extrema=pp.extrema;
    ai.length=bi.length=14;assert(dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    assert(work.index_proven==12&&work.index_scanned==12);ai.length=bi.length=12;
    bi.generation++;assert(dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    assert(work.index_compared==12&&work.index_scanned==12);
    ib[y.ioff]^=1;assert(!dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    ib[y.ioff]^=1;bi.generation--;
    y.attr[3].k[0]=1.f;assert(!dvr_temporal_geometry_equal_proven(&p,&x,&pp,&q,&y,&qq,&work));
    puts("immutable geometry proof PASS: exact matching upload slices bypass index/vertex bytes and exact extrema scan; changed/missing/kind/range/generation proof falls back; constants and ownership separate");
    return 0;
}
