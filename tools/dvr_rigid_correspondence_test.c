#include <assert.h>
#include <stdio.h>
#include "../native/render/dvr_rigid_correspondence.h"
#include "../native/render/dvr_rigid_rt64.h"

static DvrRigidMatchScratch scratch;
static DvrRigidEndpoint prev[DVR_RIGID_MATCH_MAX],cur[DVR_RIGID_MATCH_MAX];
static uint32_t map[DVR_RIGID_MATCH_MAX];

static DvrRigidEndpoint endpoint(unsigned frame,uint64_t life,unsigned eye) {
    DvrRigidEndpoint e={0};
    e.tag=(DvrTemporalTag){.owner=12,.mesh=17,.material=0,.kind=1,.frame=frame};
    e.lifetime=life;e.pass=71;e.submesh=19;e.eye=eye;
    e.submission=frame;e.cfg_gen=7;e.inval_gen=13;e.area=25;
    e.proof=DVR_RIGID_REQUIRED;e.sealed=e.eligible=1;
    e.prog_id=RPROG_H3D_DEFAULT;e.variant=H3D_VARIANT(H3D_SKIN_RS,H3D_LIGHT_NL,0);
    return e;
}

/* Independent unordered exhaustive oracle; no sorting, hash or production
 * comparator. Count both sides before accepting one-to-one identities. */
static int valid(const DvrRigidEndpoint *a) {
    return a->lifetime&&a->pass&&a->submesh&&a->tag.owner&&a->tag.mesh&&a->tag.kind&&a->eye<2;
}
static int equal(const DvrRigidEndpoint *a,const DvrRigidEndpoint *b) {
    return a->lifetime==b->lifetime&&a->pass==b->pass&&a->submesh==b->submesh&&
        a->tag.owner==b->tag.owner&&a->tag.mesh==b->tag.mesh&&
        a->tag.material==b->tag.material&&a->tag.kind==b->tag.kind&&a->eye==b->eye;
}
static void verify(unsigned np,unsigned nc) {
    DvrRigidMatchReport r={0},expected={0};
    assert(dvr_rigid_match_explicit(prev,np,cur,nc,&scratch,map,&r));
    for(unsigned i=0;i<nc;i++) {
        uint32_t match=DVR_RIGID_NO_MATCH;
        unsigned pn=0,cn=0;
        if(!valid(cur+i))expected.invalid++;
        else {
            for(unsigned j=0;j<np;j++)if(valid(prev+j)&&equal(cur+i,prev+j)){pn++;match=j;}
            for(unsigned j=0;j<nc;j++)if(valid(cur+j)&&equal(cur+i,cur+j))cn++;
            if(!pn){expected.missing++;match=DVR_RIGID_NO_MATCH;}
            else if(pn!=1||cn!=1){expected.ambiguous++;match=DVR_RIGID_NO_MATCH;}
            else expected.matched++;
        }
        assert(map[i]==match);
    }
    assert(r.matched==expected.matched&&r.ambiguous==expected.ambiguous&&
        r.missing==expected.missing&&r.invalid==expected.invalid);
    assert(r.matched+r.ambiguous+r.missing+r.invalid==nc);
}

static uint32_t rng=0x19c078f1;
static uint32_t rnd(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}
static DvrRigidEndpoint random_endpoint(unsigned frame) {
    /* Restrict ID combinations to force collisions and duplicate runs. */
    DvrRigidEndpoint e=endpoint(frame,rnd()%12,rnd()%3);
    e.pass=rnd()%4;e.submesh=rnd()%4;e.tag.material=rnd()%2;
    e.tag.owner=12+(rnd()%2);e.tag.mesh=17+(rnd()%2);
    e.eligible=rnd()%2;e.proof=rnd()%2?DVR_RIGID_REQUIRED:0;
    return e;
}
int main(void) {
    prev[0]=endpoint(100,55,0);prev[1]=endpoint(100,55,1);
    prev[2]=endpoint(100,56,0);prev[3]=endpoint(100,56,0);
    prev[3].eligible=0; /* filtering ineligible duplicate would be wrong */
    prev[4]=endpoint(100,57,0);
    prev[5]=endpoint(100,58,0);
    cur[0]=endpoint(101,55,1);cur[1]=endpoint(101,56,0);
    cur[2]=endpoint(101,55,0);cur[3]=endpoint(101,57,0);
    cur[4]=endpoint(101,57,0);cur[5]=endpoint(101,59,0);
    cur[6]=endpoint(101,0,0);cur[7]=endpoint(101,58,0);cur[7].pass++;
    cur[8]=endpoint(101,58,0);cur[8].submesh++;
    verify(6,9);assert(map[0]==1&&map[2]==0&&map[1]==DVR_RIGID_NO_MATCH);

    /* Mapping is not admission; even a valid unique ID must pass strict
     * endpoint geometry, epochs and producer/transform checks afterward. */
    float pvs[384]={0},cvs[384]={0};
    prev[0].vsf=pvs;cur[2].vsf=cvs;prev[0].vsf_count=cur[2].vsf_count=384;
    pvs[100]=pvs[105]=pvs[110]=cvs[100]=cvs[105]=cvs[110]=1.f;
    DvrRt64RigidPair pair;
    assert(dvr_rigid_prepare_rt64(prev+map[2],cur+2,7,13,1,1.f,&pair)==DVR_RIGID_OK);
    assert(dvr_rigid_prepare_rt64(prev+map[2],cur+2,7,13,0,1.f,&pair)==DVR_RIGID_GEOMETRY);
    assert(dvr_rigid_prepare_rt64(prev+map[2],cur+2,7,14,1,1.f,&pair)==DVR_RIGID_FRAME);
    cur[2].proof=0;
    assert(dvr_rigid_prepare_rt64(prev+map[2],cur+2,7,13,1,1.f,&pair)==DVR_RIGID_PRODUCER);

    for(unsigned trial=0;trial<400;trial++) {
        unsigned np=rnd()%96,nc=rnd()%96;
        for(unsigned i=0;i<np;i++)prev[i]=random_endpoint(100);
        for(unsigned i=0;i<nc;i++) {
            if(np&&(rnd()%2)) {cur[i]=prev[rnd()%np];cur[i].submission=101;cur[i].tag.frame=101;}
            else cur[i]=random_endpoint(101);
        }
        verify(np,nc);
    }
    /* Full bound, reversed order; no pair can use a previous index twice. */
    for(unsigned i=0;i<DVR_RIGID_MATCH_MAX;i++) {
        prev[i]=endpoint(100,(uint64_t)i+1,0);
        cur[i]=endpoint(101,(uint64_t)DVR_RIGID_MATCH_MAX-i,0);
    }
    DvrRigidMatchReport r;
    assert(dvr_rigid_match_explicit(prev,DVR_RIGID_MATCH_MAX,cur,DVR_RIGID_MATCH_MAX,&scratch,map,&r));
    assert(r.matched==DVR_RIGID_MATCH_MAX&&!r.ambiguous&&!r.invalid&&!r.missing);
    for(unsigned i=0;i<DVR_RIGID_MATCH_MAX;i++)assert(map[i]==DVR_RIGID_MATCH_MAX-i-1);
    assert(!dvr_rigid_match_explicit(prev,DVR_RIGID_MATCH_MAX+1,cur,1,&scratch,map,&r));
    assert(!dvr_rigid_match_explicit(prev,1,cur,1,NULL,map,&r));
    assert(!dvr_rigid_match_explicit(NULL,1,cur,1,&scratch,map,&r));
    assert(dvr_rigid_match_explicit(NULL,0,NULL,0,&scratch,NULL,&r)&&!r.matched);
    printf("RT64 explicit-ID native merge PASS 400 oracle cases + %u reversed unique IDs; scratch=%zu bytes; duplicate/eye/lifetime/pass/submesh/unknown/overflow/strict admission\n",DVR_RIGID_MATCH_MAX,sizeof scratch);
    return 0;
}
