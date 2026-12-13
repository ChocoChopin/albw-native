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
    puts("PASS: 6 rejected/neutral settings and 16 rigid gateway transform settings");
    return 0;
}
