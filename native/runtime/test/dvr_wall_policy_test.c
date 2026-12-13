#include "../dvr_wall_policy.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void near(float a,float b) { assert(fabsf(a-b)<.0001f); }

static void self_test(void) {
    /* Near wall at z=0, inward=-z. The center opening is actual missing
     * geometry, not a special case in the policy. */
    const DvrWallTri t[]={
        {{{-3,0,0},{-1,0,0},{-1,4,0}}},
        {{{-3,0,0},{-1,4,0},{-3,4,0}}},
        {{{1,0,0},{3,0,0},{3,4,0}}},
        {{{1,0,0},{3,4,0},{1,4,0}}}
    };
    DvrWallPlane p={.key={1,0xabc,1,5,18,18,3},.inward={0,0,-1},
                    .offset=0,.tri=t,.count=4,.admitted=1};
    DvrWallVec eye[]={{-2,2,4},{-1.8f,2,4}};
    DvrWallSample samples[]={{{-2,1,-3},.5f},{{2,1,-3},.5f}};
    DvrWallOcclusion o=dvr_wall_occlusion(&p,eye,samples,2);
    assert(o.valid&&o.eye_hits[0]==1&&o.eye_hits[1]==1&&o.union_hits==1);
    near(o.score,.5f);
    /* One eye sees through the opening. The other hits the wall.
     * Both draws must receive the same amount, based on the union. */
    eye[0]=(DvrWallVec){-.5f,2,4};eye[1]=(DvrWallVec){-2,2,4};
    samples[0]=(DvrWallSample){{0,1,-4},1};
    o=dvr_wall_occlusion(&p,eye,samples,1);
    assert(o.valid&&!o.eye_hits[0]&&o.eye_hits[1]==1&&o.union_hits==1);
    near(o.score,1);
    DvrWallVec swap=eye[0];eye[0]=eye[1];eye[1]=swap;
    DvrWallOcclusion swapped=dvr_wall_occlusion(&p,eye,samples,1);
    assert(swapped.valid&&swapped.eye_hits[0]==1&&!swapped.eye_hits[1]);
    near(swapped.score,o.score);
    /* At a high viewing elevation the same rays pass above the wall. */
    eye[0]=(DvrWallVec){-2,20,4};eye[1]=(DvrWallVec){-1.8f,20,4};
    DvrWallOcclusion clear=dvr_wall_occlusion(&p,eye,samples,1);
    assert(clear.valid&&!clear.union_hits);near(clear.score,0);
    eye[0]=(DvrWallVec){-2,2,-6};eye[1]=(DvrWallVec){-1.8f,2,-6};
    assert(!dvr_wall_occlusion(&p,eye,samples,1).union_hits);
    /* An opening stays an opening. No infinite-plane or AABB fade. */
    eye[0]=(DvrWallVec){-.1f,2,4};eye[1]=(DvrWallVec){.1f,2,4};
    assert(!dvr_wall_occlusion(&p,eye,samples,1).union_hits);
    /* Preserve native state, invalid geometry, and nonstructural identity. */
    p.admitted=0;assert(!dvr_wall_occlusion(&p,eye,samples,1).valid);
    p.admitted=1;p.offset=1;assert(!dvr_wall_occlusion(&p,eye,samples,1).valid);
    p.offset=0;eye[0].x=NAN;assert(!dvr_wall_occlusion(&p,eye,samples,1).valid);
    eye[0].x=0;samples[0].weight=NAN;
    assert(!dvr_wall_occlusion(&p,eye,samples,1).valid);
    samples[0].weight=1;

    DvrWallTuning tuning=dvr_wall_default_tuning();
    DvrWallFade fade={0};
    float previous=1;
    for(unsigned frame=1;frame<=12;frame++){
        assert(dvr_wall_update(&fade,p.key,frame,1.f/60,o,tuning));
        float a=dvr_wall_multiplier(&fade,p.key,DVR_WALL_SHELL,tuning);
        assert(a<=previous&&a>=tuning.shell_min-.00001f);
        assert(previous-a<=.061f);
        assert(dvr_wall_update(&fade,p.key,frame,1.f/60,clear,tuning));
        near(dvr_wall_multiplier(&fade,p.key,DVR_WALL_SHELL,tuning),a);
        previous=a;
    }
    near(previous,tuning.shell_min);
    near(dvr_wall_multiplier(&fade,p.key,DVR_WALL_ATTACHED_DETAIL,tuning),tuning.detail_min);
    near(dvr_wall_multiplier(&fade,p.key,DVR_WALL_UNCHANGED,tuning),1);
    DvrWallKey other=p.key;other.plane++;
    near(dvr_wall_multiplier(&fade,other,DVR_WALL_SHELL,tuning),1);
    /* Native alpha multiplies the policy multiplier; never raises native
     * alpha or resurrects a hidden detail. */
    near(0*dvr_wall_multiplier(&fade,p.key,DVR_WALL_ATTACHED_DETAIL,tuning),0);
    /* Enter/exit hysteresis does not re-trigger at the same score. */
    DvrWallOcclusion borderline={.score=.12f,.valid=1};
    assert(dvr_wall_update(&fade,p.key,13,1.f/60,borderline,tuning)&&fade.latched);
    assert(dvr_wall_update(&fade,p.key,14,1.f/60,clear,tuning)&&!fade.latched);
    assert(dvr_wall_update(&fade,p.key,15,1.f/60,borderline,tuning)&&!fade.latched);
    previous=dvr_wall_multiplier(&fade,p.key,DVR_WALL_SHELL,tuning);
    for(unsigned frame=16;frame<=35;frame++){
        assert(dvr_wall_update(&fade,p.key,frame,1.f/60,clear,tuning));
        float a=dvr_wall_multiplier(&fade,p.key,DVR_WALL_SHELL,tuning);
        assert(a>=previous&&a<=1);assert(a-previous<=.041f);previous=a;
    }
    near(previous,1);
    assert(dvr_wall_update(&fade,p.key,36,5.f,o,tuning));
    assert(fade.amount<=.251f);
    other=p.key;other.generation++;
    near(dvr_wall_multiplier(&fade,other,DVR_WALL_SHELL,tuning),1);
    assert(dvr_wall_update(&fade,other,37,1.f/60,clear,tuning));
    near(fade.amount,0);
    assert(dvr_wall_update(&fade,other,38,1.f/60,o,tuning));
    assert(dvr_wall_update(&fade,other,40,1.f/60,clear,tuning));
    near(fade.amount,0); /* skipped simulation generation does not inherit */
    assert(!dvr_wall_update(&fade,other,41,1.f/60,(DvrWallOcclusion){0},tuning));
    near(dvr_wall_multiplier(&fade,other,DVR_WALL_SHELL,tuning),1);
    puts("wall policy self-test: triangle openings, two-eye union, near/far/high, eligibility, hysteresis, generation, smooth bounded restore passed");
}

/* Read only small generated source-geometry probes. The test fixture
 * adapter verifies actual resource identity and decoded triangle ordinals;
 * no raw geometry is checked into the repository. */
static int read_vec(DvrWallVec *v) {
    return scanf("%f%f%f",&v->x,&v->y,&v->z)==3;
}
static int probe(void) {
    unsigned count;
    if(scanf("%u",&count)!=1||count>4096)return 2;
    for(unsigned k=0;k<count;k++){
        DvrWallTri tris[DVR_WALL_MAX_TRIANGLES];
        DvrWallSample samples[DVR_WALL_MAX_SAMPLES];
        DvrWallVec eye[2];
        unsigned nt,ns,id;
        DvrWallPlane p={.key={1,1,1,0,0,0,0},.tri=tris};
        if(scanf("%u%d%u%u",&id,&p.admitted,&nt,&ns)!=4||
           !nt||nt>DVR_WALL_MAX_TRIANGLES||!ns||ns>DVR_WALL_MAX_SAMPLES||
           !read_vec(&p.inward)||scanf("%f",&p.offset)!=1)return 2;
        p.count=nt;
        for(unsigned i=0;i<nt;i++)for(unsigned j=0;j<3;j++)
            if(!read_vec(&tris[i].v[j]))return 2;
        for(unsigned e=0;e<2;e++)if(!read_vec(&eye[e]))return 2;
        for(unsigned i=0;i<ns;i++)
            if(!read_vec(&samples[i].point)||scanf("%f",&samples[i].weight)!=1)return 2;
        DvrWallOcclusion o=dvr_wall_occlusion(&p,eye,samples,ns);
        printf("%u %d %08x %08x %08x %.9g\n",id,o.valid,(unsigned)o.eye_hits[0],
               (unsigned)o.eye_hits[1],(unsigned)o.union_hits,(double)o.score);
    }
    return 0;
}
int main(int argc,char **argv) {
    if(argc==2&&!strcmp(argv[1],"--probe"))return probe();
    if(argc!=1)return 2;
    self_test();return 0;
}
