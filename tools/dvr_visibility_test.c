/* Regression of the actual native visibility packet, not a mock culler. */
#include <assert.h>
#include <stdio.h>
#include "../native/render/dvr_visibility.h"

static void camera(float v[12],float yaw,float pitch,float ex){
    float c=cosf(yaw),s=sinf(yaw),p=cosf(pitch),q=sinf(pitch);
    float a[12]={c,0,-s,ex, q*s,p,q*c,0, p*s,-q,p*c,-20};
    memcpy(v,a,sizeof a);
}
static int contains(const DvrVisibility *v,const float q[3]){
    for(int j=0;j<3;j++)if(q[j]<v->box[j]-.002f||q[j]>v->box[j+3]+.002f)return 0;
    for(int i=0;i<v->plane_count;i++){
        const float *p=v->planes[i];
        if(p[0]*q[0]+p[1]*q[1]+p[2]*q[2]+p[3]>.002f)return 0;
    }
    return 1;
}
int main(void){
    const float tan[2][4]={{-1.04f,.92f,-.95f,1.08f},{-.92f,1.04f,-.95f,1.08f}};
    const float local[6]={-28,-12,-12,28,12,28};
    int tests=0;
    for(int pitch=-60;pitch<=60;pitch+=10)for(int yaw=-80;yaw<=80;yaw+=5){
        float v[2][12];DvrVisibility optical,native;
        camera(v[0],yaw*.01745329252f,pitch*.01745329252f,.5f);
        camera(v[1],yaw*.01745329252f,pitch*.01745329252f,-.5f);
        assert(dvr_visibility_build(&optical,v,tan,.2f,180.f,.15f));
        for(int eye=0;eye<2;eye++)for(int z=0;z<2;z++)for(int y=0;y<2;y++)for(int x=0;x<2;x++){
            float d=z?180.f:.2f;
            float e[3]={d*tan[eye][x],d*tan[eye][2+y],-d},w[3]={0};
            for(int j=0;j<3;j++)for(int k=0;k<3;k++)w[j]+=v[eye][k*4+j]*(e[k]-v[eye][k*4+3]);
            assert(contains(&optical,w));tests++;
        }
        native=optical;dvr_visibility_include_box(&native,local);
        for(int i=0;i<8;i++){
            float w[3]={local[(i&1)?3:0],local[(i&2)?4:1],local[(i&4)?5:2]};
            assert(contains(&native,w));tests++;
        }
        assert(dvr_visibility_intersects(&native,local));
    }
    for(int yaw=0;yaw<=70;yaw+=5){
        float v[2][12],w[2][12];DvrVisibility l,r;
        camera(v[0],yaw*.01745329252f,0,.5f);camera(v[1],yaw*.01745329252f,0,-.5f);
        camera(w[0],-yaw*.01745329252f,0,.5f);camera(w[1],-yaw*.01745329252f,0,-.5f);
        assert(dvr_visibility_build(&l,v,tan,.2f,180,.15f));
        assert(dvr_visibility_build(&r,w,tan,.2f,180,.15f));
        for(int x=-100;x<=100;x+=5)for(int z=-120;z<=100;z+=5){
            float a[6]={x-2,-2,z-2,x+2,2,z+2};
            float b[6]={-a[3],a[1],a[2],-a[0],a[4],a[5]};
            /* A boundary tie may differ at floating-point precision; use
               the reflected optical packet's exact support margin. */
            int q=dvr_visibility_intersects(&l,a),t=dvr_visibility_intersects(&r,b);
            if(q!=t){
                /* Conservative union uses the left-eye plane directions.
                 * Equal eye rotations imply only numerical error here. */
                assert(!"left/right culling asymmetry");
            }
            tests++;
        }
    }
    DvrVisibility v;float eye[2][12];
    camera(eye[0],0,0,.5f);camera(eye[1],0,0,-.5f);
    assert(dvr_visibility_build(&v,eye,tan,.2f,180,.15f));
    const float behind[6]={-2,-2,40,2,2,44},ahead[6]={-2,-2,-40,2,2,-36};
    assert(!dvr_visibility_intersects(&v,behind));
    assert(dvr_visibility_intersects(&v,ahead));
    printf("%d stereo corner, local protection and mirror-yaw tests passed.\n",tests);
    return 0;
}
