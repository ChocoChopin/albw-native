/* Standalone test of the actual runtime matrix; no game build required.
 * cc -std=c11 -Wall -Wextra -Werror tools/dvr_gateway_transform_test.c -lm -o /tmp/gateway-test */
#include "../native/render/dvr_architecture.h"
#include <assert.h>
#include <stdio.h>

static void point(const float m[12],const float p[3],float out[3]){
    for(int i=0;i<3;i++)out[i]=m[4*i]*p[0]+m[4*i+1]*p[1]+m[4*i+2]*p[2]+m[4*i+3];
}
int main(void){
    float d[12],sentinel[12];
    for(int i=0;i<12;i++)sentinel[i]=(float)i;
    const float bad[]={NAN,INFINITY,-INFINITY,-.1f,2.1f,1.f};
    for(unsigned i=0;i<sizeof bad/sizeof *bad;i++){
        memcpy(d,sentinel,sizeof d);
        assert(!dvr_gateway_delta(bad[i],d)&&!memcmp(d,sentinel,sizeof d));
    }
    for(int i=0;i<=16;i++){
        float ratio=i/8.f;
        if(ratio==1.f)continue;
        assert(dvr_gateway_delta(ratio,d));
        /* Both supports are anchored along the same local x-axis. */
        for(int j=0;j<2;j++){
            const float p[3]={21.2646f+4.433f*j,0,DVR_GATEWAY_FOOT_Z};
            float q[3];point(d,p,q);
            for(int k=0;k<3;k++)assert(fabsf(q[k]-p[k])<5e-6f);
        }
        float y=4.590199f,z=-1.647650f;
        float yy=d[5]*y+d[6]*z,zz=d[9]*y+d[10]*z;
        assert(fabsf(atan2f(-zz,yy)-DVR_GATEWAY_LEAN_RAD*ratio)<2e-6f);
        assert(fabsf(hypotf(y,z)-hypotf(yy,zz))<2e-6f);
        /* Rotation is rigid and proper, including transformed normals. */
        assert(d[0]==1.f&&d[1]==0.f&&d[2]==0.f&&d[3]==0.f);
        assert(fabsf(d[5]*d[10]-d[6]*d[9]-1.f)<2e-6f);
        assert(fabsf(d[5]*d[6]+d[9]*d[10])<2e-6f);
    }
    /* The production identity table must distinguish all six original
     * mesh shapes, and keep the second high/low pair on one exact pivot. */
    for(unsigned id=0;id<DVR_GATEWAY_COUNT;id++){
        const DvrGatewaySpec *s=&dvr_gateway_specs[id];
        assert(dvr_gateway_layout(s->mesh,s->material,s->meshes,s->materials));
        assert(dvr_gateway_shape(s->name,s->mesh,s->material,s->meshes,s->materials,s->centre)==s);
        assert(!dvr_gateway_shape("unrelated",s->mesh,s->material,s->meshes,s->materials,s->centre));
        assert(!dvr_gateway_shape(s->name,s->mesh+1,s->material,s->meshes,s->materials,s->centre));
        assert(!dvr_gateway_shape(s->name,s->mesh,s->material+1,s->meshes,s->materials,s->centre));
        float wrong[3]={s->centre[0],s->centre[1],s->centre[2]+.01f};
        assert(!dvr_gateway_shape(s->name,s->mesh,s->material,s->meshes,s->materials,wrong));
        wrong[2]=NAN;
        assert(!dvr_gateway_shape(s->name,s->mesh,s->material,s->meshes,s->materials,wrong));
        float world[12]={1,0,0,s->world[0],0,1,0,s->world[1]+.0000052f,0,0,1,s->world[2]};
        assert(dvr_gateway_world_match(s,world));
        world[3]+=.01f;assert(!dvr_gateway_world_match(s,world));world[3]=s->world[0];
        world[1]=.001f;assert(!dvr_gateway_world_match(s,world));world[1]=0;
        world[7]=NAN;assert(!dvr_gateway_world_match(s,world));
        for(int i=0;i<=16;i++){
            float ratio=i/8.f;
            if(ratio==1.f){assert(!dvr_gateway_delta_for(s,ratio,d));continue;}
            assert(dvr_gateway_delta_for(s,ratio,d));
            const float p[3]={3.f,0,s->pivot};float q[3];point(d,p,q);
            for(int k=0;k<3;k++)assert(fabsf(q[k]-p[k])<5e-6f);
            float y=cosf(s->lean),z=-sinf(s->lean);
            assert(fabsf(atan2f(-(d[9]*y+d[10]*z),d[5]*y+d[6]*z)-s->lean*ratio)<2e-6f);
        }
    }
    for(int i=0;i<=16;i++){
        float a[12],b[12],ratio=i/8.f;
        if(ratio==1.f)continue;
        assert(dvr_gateway_delta_for(&dvr_gateway_specs[DVR_GATEWAY_PAIR_HIGH],ratio,a));
        assert(dvr_gateway_delta_for(&dvr_gateway_specs[DVR_GATEWAY_PAIR_LOW],ratio,b));
        assert(!memcmp(a,b,sizeof a));
        assert(dvr_gateway_delta_for(&dvr_gateway_specs[DVR_GATEWAY_DARK_PAIR_HIGH],ratio,a));
        assert(dvr_gateway_delta_for(&dvr_gateway_specs[DVR_GATEWAY_DARK_PAIR_LOW],ratio,b));
        assert(!memcmp(a,b,sizeof a));
    }
    puts("PASS: original primary transform and six exact mesh calibrations, shared high/low transforms, rejection controls");
    return 0;
}
