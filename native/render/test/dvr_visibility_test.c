#include "../dvr_visibility.h"
#include <stdio.h>
#include <stdlib.h>
static unsigned tests,seed=0xbca12343;
static float rng(void){seed=seed*1664525u+1013904223u;return (float)(seed>>8)/16777216.f;}
static void require(int ok,const char *what){++tests;if(!ok){fprintf(stderr,"FAIL %s (%u)\n",what,tests);exit(1);}}
static void view_make(float v[12],float yaw,float pitch,const float pos[3]){
    float a=cosf(yaw),b=sinf(yaw),c=cosf(pitch),d=sinf(pitch);
    const float m[9]={a,0,b,b*d,c,-a*d,-b*c,d,a*c};
    for(int i=0;i<3;++i){
        for(int j=0;j<3;++j)v[4*i+j]=m[3*i+j];
        v[4*i+3]=-dvr_vis_dot(v+4*i,pos);
    }
}
static void point(const float v[12],const float q[3],float p[3]){
    for(int j=0;j<3;++j){
        p[j]=0;for(int k=0;k<3;++k)p[j]+=v[k*4+j]*(q[k]-v[k*4+3]);
    }
}
static int inside(const DvrVisibility *b,const float p[3],float eps){
    for(int j=0;j<3;++j)if(p[j]<b->box[j]-eps||p[j]>b->box[j+3]+eps)return 0;
    for(int i=0;i<6;++i)if(dvr_vis_dot(b->planes[i],p)+b->planes[i][3]>eps)return 0;
    return 1;
}
int main(void){
    for(int trial=0;trial<4000;++trial){
        float v[2][12],t[2][4],p[3],base[3]={rng()*200-100,rng()*200-100,rng()*200-100};
        float yaw=rng()*6.2f-3.1f,pitch=rng()*2.8f-1.4f;
        float n=.01f+rng()*3,f=n+10.f+rng()*2000.f,pad=rng()*5;
        for(int e=0;e<2;++e){
            float eye[3]={base[0]+(e?.1f:-.1f),base[1],base[2]};
            view_make(v[e],yaw+(e? .08f:-.08f),pitch+(e?.02f:0),eye);
            t[e][0]=-.3f-rng()*2;t[e][1]=.3f+rng()*2;
            t[e][2]=-.3f-rng()*2;t[e][3]=.3f+rng()*2;
        }
        DvrVisibility b;
        require(dvr_visibility_build(&b,v,t,n,f,pad),"valid frusta");
        require(b.box_enabled==1&&b.plane_count==6,"native flags");
        for(int e=0;e<2;++e){
            for(int z=0;z<2;++z)for(int y=0;y<2;++y)for(int x=0;x<2;++x){
                float d=z?f:n,q[3]={d*t[e][x],d*t[e][2+y],-d};
                point(v[e],q,p);require(inside(&b,p,.001f),"corner contained");
            }
            for(int i=0;i<20;++i){
                float d=n+(f-n)*rng(),q[3]={d*(t[e][0]+rng()*(t[e][1]-t[e][0])),
                    d*(t[e][2]+rng()*(t[e][3]-t[e][2])),-d};
                point(v[e],q,p);require(inside(&b,p,.001f),"interior contained");
            }
        }
        for(int i=0;i<6;++i)require(fabsf(dvr_vis_dot(b.planes[i],b.planes[i])-1)<.00001f,"normalized plane");
        // At least some genuinely non-visible world is excluded.
        float beyond[3]={b.box[3]+10,b.box[4]+10,b.box[5]+10};
        require(!inside(&b,beyond,0),"outside rejected");
        DvrVisibility scope;
        require(dvr_visibility_capture_scope(&scope,v,v[0],v[1]),"authored capture scope");
        require(dvr_visibility_capture_scope(&scope,v,v[1],v[0]),"swapped authored capture scope");
        require(!scope.box_enabled&&!scope.plane_count,"scope has no pose-derived cull");
        float bb[6]={beyond[0],beyond[1],beyond[2],beyond[0]+1,beyond[1]+1,beyond[2]+1};
        require(dvr_visibility_intersects(&scope,bb),"scope retains eligible offscreen geometry");
        float wrong[12];memcpy(wrong,v[0],sizeof wrong);wrong[3]+=10.f;
        require(!dvr_visibility_capture_scope(&scope,v,wrong,v[1]),"unrelated camera rejected");
        wrong[3]=NAN;
        require(!dvr_visibility_capture_scope(&scope,v,wrong,v[1]),"invalid camera rejected");
        require(!dvr_visibility_build(&b,v,t,0,f,pad),"invalid near");
        t[1][3]=NAN;require(!dvr_visibility_build(&b,v,t,n,f,pad),"invalid fov");
    }
    printf("DVR visibility: %u checks passed\n",tests);
    return 0;
}
