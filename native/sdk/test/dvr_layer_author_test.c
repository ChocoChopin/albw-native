/* Real original translated 0012FC20 (renamed by the test link), actual SDK
 * wrapper and camera writers. Only their guest virtual methods and recording
 * transport are mocked; the selector and both row writes execute unchanged. */
#include "../dvr_h3d_layer_author.h"
#include "../../render/dvr_command_native.h"
#include "../../render/h3d.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t rnd[0x2c34/4],camera[6][0x820/4],vt[9],views[6][13],projections[6][34];
static uint32_t env[0x1bc/4],envblock[8],words[32];
static uint32_t layer[3][0x48/4],system_state[0x78/4],queue[0x60/4],system_pointer;
int DAT_0013237c=0x28c8,DAT_00132380=0x2c1b;
int DAT_00132774=0x2c1b,DAT_00132778=0x29fc,DAT_0013277c=0x29f8;
int *DAT_00132780;
int *DAT_001329a0;
uint32_t DAT_001329a4=0x208;
int DAT_001329a8=0x28e4,DAT_001329ac=0x28c8,DAT_001329b0=0x2c1b;
static uint64_t epoch=1;
unsigned dvr_native_observer_enabled=1;
uint32_t data_00712F70,data_0070B960;
static unsigned getview,getproj,builder,writes,opens,advances,closes;
static uint32_t current;
static uint32_t selected_camera,selected_mode;
static ROp observed[2];
static DvrCmdCameraWriter tagged[2];
static unsigned tags;
static uint64_t generation,allocated,active;
static unsigned began,ended,scope_role,scope_eye,scope_taken,submissions,local_draws;
static int reject_scope,lifetime_layout;
static uint32_t addr(const void *p){return (uint32_t)(uintptr_t)p;}
static unsigned index_of(uint32_t c){for(unsigned k=0;k<6;k++)if(c==addr(camera[k]))return k;assert(0);return 0;}
static uint32_t view_object(unsigned i,int mode){
    return lifetime_layout?addr(camera[i])+(i<3?(mode?0x6d0:0x734):0x10):addr(views[i]);
}
static uint32_t proj_object(unsigned i){return lifetime_layout?addr(camera[i])+0x68:addr(projections[i]);}
static uint32_t view_get(void *self,int mode){++getview;selected_camera=addr(self);selected_mode=mode;return view_object(index_of(addr(self)),mode);}
static uint32_t proj_get(void *self,int mode){++getproj;assert(mode==1);return proj_object(index_of(addr(self)));}
int func_0055A478(int c,int p,int mode,float a,float b){
    ++builder;assert((uint32_t)c==selected_camera&&mode==(int)selected_mode&&p==(int)(addr(rnd)+0x2a00));
    assert(a==3.f&&b==4.f);return 0;
}
uint64_t dvr_native_author_epoch(void){return epoch;}
uint64_t dvr_native_pass_begin(uint32_t r,uint32_t role,uint32_t eye){
    assert(!active&&r==addr(rnd)&&eye<3);
    ++began;
    if(!epoch||role>2||reject_scope)return 0;
    scope_role=role;scope_eye=eye;scope_taken=0;active=++generation;
    return active;
}
void dvr_native_pass_end(uint64_t token){assert(active&&token==active);active=0;++ended;}
uint64_t dvr_native_camera_generation(void){
    ++allocated;
    if(!active||scope_taken)return 0;
    scope_taken=1;return active;
}
const char *render_env(RenderEnv which){(void)which;return NULL;}
H3dStats h3d_stats(void){return (H3dStats){0};}
uint32_t *render_rec(uint32_t *p,const ROp *op){assert(writes<2);observed[writes++]=*op;return p+2;}
uint32_t *render_rec_camera(uint32_t *p,const ROp *op,const DvrCmdCameraWriter *w){
    assert(tags<2&&active==w->generation&&scope_role==w->role&&scope_eye==w->eye);
    tagged[tags++]=*w;return render_rec(p,op);
}
void func_003CC090(uint32_t *c,uint32_t a,uint32_t b,uint32_t x){(void)c;(void)a;(void)b;(void)x;assert(0);}
void func_005FFDC0(void){++opens;assert(opens==1);current=addr(words);}
void func_006003D8(uint32_t p,uint32_t *v){assert(p==0x208);*v=opens?current:addr(words);}
uint32_t *func_003CC124(uint32_t *c,uint32_t p){assert(p==addr(words));memset(c,0,20);c[0]=c[1]=c[2]=p;return c;}
void func_00601378(int32_t b){assert(b==16&&writes==2);++advances;current+=(uint32_t)b;}
void func_005FFF7C(uint32_t b){(void)b;assert(0);}
void func_003CC054(uint32_t *c,uint32_t x){assert(c[0]==addr(words+4)&&x==current&&advances==1);++closes;}
uint32_t func_0057D5C4(uint32_t *p){return addr(p)+0x48;}
uint32_t func_002FE918(uint32_t l){
    assert(writes==2&&closes==1&&l==rnd[0x4c/4]);
    if(active)assert(tags==2&&l==addr(layer[scope_eye]));
    ++submissions;return 0x1234;
}
void func_001309A4(uint32_t r,uint32_t *c,uint32_t camera_addr,int mode){
    assert(r==addr(rnd)&&c[0]==addr(words+4)&&writes==2);
    if(active)assert(tags==2&&scope_role==2&&mode==(scope_eye==0?1:5));
    assert(camera_addr==addr(camera[3]));
    ++local_draws;
}
void func_003C1C74(uint32_t a){(void)a;assert(0);}
void func_00323158(uint32_t a,uint32_t b,uint32_t c){(void)a;(void)b;(void)c;assert(0);}
uint32_t func_005FFBDC(uint32_t p){assert(p==current||p==addr(words));return 0x4321;}
void func_0016C058(uint32_t s,uint32_t v){assert(s==system_pointer&&v==addr(views[5])+4);}
uint32_t func_0016AA24(uint32_t s){assert(s==system_pointer);return 0x5678;}

void func_0012FC20(uint32_t,int32_t,uint32_t);
uint32_t *func_00130C1C(uint32_t,const float *,const float *,uint32_t *);
uint32_t *func_00131244(uint32_t,uint32_t *,const float *,const float *);
int dvr_h3d_test_camera_selection(DvrH3dLayerEvidence *);
uint8_t *func_001321B8(uint32_t,int32_t);
void func_001326D8(uint32_t,int32_t);
uint8_t *func_00132784(uint32_t,int32_t);
static const float *view(void){return (const float*)(uintptr_t)(rnd[0x29f8/4]+4);}
static const float *proj(void){return (const float*)(uintptr_t)(rnd[0x29fc/4]+0x48);}
static void choose(int role,unsigned eye){
    unsigned v=getview,p=getproj,b=builder;
    func_0012FC20(addr(rnd),role,eye);
    if(role<0||role>2){assert(v==getview&&p==getproj&&b==builder);return;}
    unsigned i=(role==2?3:0)+(eye<3?eye:0);
    assert(rnd[0x28e8/4]==addr(camera[i])&&rnd[0x29f8/4]==view_object(i,role!=1));
    assert(getview==v+1&&selected_mode==(unsigned)(role!=1));
    if(role==2)assert(getproj==p+1&&builder==b&&rnd[0x29fc/4]==proj_object(i));
    else assert(getproj==p&&builder==b+1&&rnd[0x29fc/4]==addr(rnd)+0x2a00);
}
/* 0 = existing chunk, 1 = direct writer, 2 = original own-chunk writer. */
static void issue(int direct,const float *v,const float *p,int known,unsigned role,unsigned eye){
    writes=opens=advances=closes=tags=0;uint64_t before=allocated;
    uint64_t token=known?dvr_native_pass_begin(addr(rnd),role,eye):0;
    uint32_t ctx[5]={addr(words),addr(words),addr(words),0,0};
    uint32_t *end=direct==1?func_00131244(addr(rnd),words,v,p):func_00130C1C(addr(rnd),v,p,direct==2?NULL:ctx);
    assert(writes==2);
    if(direct==2)assert(end[0]==addr(words+4)&&opens==1&&advances==1&&closes==1);
    else assert(end==words+4&&(!direct?ctx[0]==addr(end):1)&&!opens&&!advances&&!closes);
    assert(observed[0].type==ROP_VS_FLOAT&&observed[0].unit==4&&observed[0].u.vsf.reg==86&&!memcmp(observed[0].u.vsf.v,p,64));
    assert(observed[1].type==ROP_VS_FLOAT&&observed[1].unit==3&&observed[1].u.vsf.reg==90&&!memcmp(observed[1].u.vsf.v,v,48));
    DvrH3dLayerEvidence e;assert(dvr_h3d_test_camera_selection(&e)==known);
    assert(tags==(known?2u:0u)&&allocated==before+(unsigned)known);
    if(known){
        assert(e.renderer==addr(rnd)&&e.role==role&&e.eye==eye&&e.camera==rnd[0x28e8/4]&&e.view_object==rnd[0x29f8/4]&&e.projection_object==rnd[0x29fc/4]);
        for(unsigned i=0;i<2;i++){
            const DvrCmdCameraWriter *w=&tagged[i];
            assert(w->generation==generation&&w->renderer==e.renderer&&w->camera==e.camera&&
                   w->view_object==e.view_object&&w->projection_object==e.projection_object&&
                   w->role==role&&w->eye==eye&&w->part==i+1&&!w->reserved);
            assert(w->reg==(i?90u:86u)&&w->count==(i?3u:4u));
        }
    }
    if(token)dvr_native_pass_end(token);
}
/* Real translated submission bodies, not calls to a fabricated pass loop.
 * Stub only their actual chunk/guest draw helpers and observer transport. */
static void pass(unsigned role,unsigned eye,int enabled,int observer,int rejected){
    unsigned b=began,e=ended,s=submissions,d=local_draws;
    writes=opens=advances=closes=tags=0;
    for(unsigned i=0;i<3;i++)((uint8_t*)layer[i])[0x47]=(uint8_t)enabled;
    rnd[0x28a0/4]=rnd[0x28c4/4]=(uint32_t)enabled;
    dvr_native_observer_enabled=(unsigned)observer;reject_scope=rejected;
    if(eye==0)(void)func_001321B8(addr(rnd),role);
    else if(eye==1)func_001326D8(addr(rnd),role);
    else (void)func_00132784(addr(rnd),role);
    assert(!active&&began==b+(unsigned)observer&&ended==e+(unsigned)(observer&&!rejected));
    int camera_written=enabled||(eye==0&&role!=2);
    assert(writes==(camera_written?2u:0u));
    assert(tags==(camera_written&&observer&&!rejected?2u:0u));
    assert(submissions==s+(unsigned)(enabled&&role!=2));
    assert(local_draws==d+(unsigned)(enabled&&role==2));
    if(tags)assert(tagged[0].role==role&&tagged[0].eye==eye&&tagged[0].generation==tagged[1].generation);
    reject_scope=0;
}
int main(void){
    assert(sizeof(void*)==4);vt[0x18/4]=addr(view_get);vt[0x20/4]=addr(proj_get);
    for(unsigned i=0;i<6;i++){
        camera[i][0]=addr(vt);rnd[(0x28d0/4)+i]=addr(camera[i]);
        for(unsigned k=0;k<12;k++)views[i][k+1]=100*i+k;
        for(unsigned k=0;k<16;k++)projections[i][0x48/4+k]=1000*i+k;
    }
    float a=3,b=4;memcpy((uint8_t*)rnd+0x2c10,&a,4);memcpy((uint8_t*)rnd+0x2c14,&b,4);
    ((uint8_t*)rnd)[0x2b62]=86;((uint8_t*)rnd)[0x2b5a]=90;
    data_00712F70=addr(env);env[0x1b8/4]=addr(envblock);
    for(unsigned role=0;role<3;role++)for(unsigned eye=0;eye<3;eye++){
        choose(role,eye);issue(role==2?0:2,view(),proj(),1,role,eye);issue(0,view(),proj(),0,0,0);
    }
    choose(0,0);issue(1,view(),proj(),0,0,0);issue(0,view(),proj(),0,0,0);
    choose(1,2);++epoch;issue(0,view(),proj(),0,0,0);
    choose(0,0);choose(1,1);issue(0,view(),proj(),0,0,0);
    choose(0,3);issue(0,view(),proj(),0,0,0);choose(9,0);issue(0,view(),proj(),0,0,0);
    choose(2,0);issue(0,(const float*)(views[0]+1),proj(),0,0,0);
    choose(2,0);issue(0,view(),(const float*)(projections[0]+0x48/4),0,0,0);
    choose(0,0);rnd[0x28e8/4]=addr(camera[1]);issue(0,view(),proj(),0,0,0);
    dvr_native_observer_enabled=0;choose(1,1);issue(0,view(),proj(),0,0,0);
    dvr_native_observer_enabled=1;++epoch;choose(2,1);issue(0,view(),proj(),1,2,1);
    epoch=0;choose(0,2);issue(0,view(),proj(),0,0,0);
    epoch=10;
    for(unsigned i=0;i<3;i++)rnd[0x40/4+i]=addr(layer[i]);
    system_pointer=addr(system_state);system_state[0x74/4]=addr(queue);
    DAT_001329a0=DAT_00132780=(int*)&system_pointer;
    for(unsigned eye=0;eye<3;eye++)for(unsigned role=0;role<2;role++){
        pass(role,eye,1,1,0);pass(role,eye,0,1,0);
        pass(role,eye,1,0,0);pass(role,eye,1,1,1);
    }
    for(unsigned eye=0;eye<3;eye+=2){
        pass(2,eye,1,1,0);pass(2,eye,0,1,0);
        pass(2,eye,1,0,0);pass(2,eye,1,1,1);
    }
    /* Lifecycle registration is tested against the actual wrappers and
     * translated reset in dvr_h3d_lifecycle_test. Here use the real selector
     * and SDK camera writer, with getter subobjects in their original slots,
     * to distinguish a pose change from an identity or projection change. */
    lifetime_layout=1;uint32_t owned[6];for(unsigned i=0;i<6;i++)owned[i]=addr(camera[i]);
    uint64_t ctor=dvr_h3d_lifetime_construct_begin(addr(rnd));assert(ctor);
    dvr_h3d_lifetime_construct_end(ctor,addr(rnd),owned);
    ++epoch;choose(0,0);issue(0,view(),proj(),1,0,0);
    DvrH3dLayerEvidence first,second;assert(dvr_h3d_test_camera_selection(&first)&&first.lifetime.pass);
    ROp original_projection=observed[0],original_view=observed[1];
    float changed=2.5f;memcpy((void*)((uintptr_t)view()+3*sizeof(float)),&changed,sizeof changed);
    ++epoch;choose(0,0);issue(0,view(),proj(),1,0,0);
    assert(dvr_h3d_test_camera_selection(&second)&&!memcmp(&first.lifetime,&second.lifetime,sizeof first.lifetime));
    assert(!memcmp(&original_projection.u.vsf,&observed[0].u.vsf,sizeof original_projection.u.vsf));
    assert(memcmp(original_view.u.vsf.v,observed[1].u.vsf.v,48)&&observed[1].u.vsf.v[3]==changed);
    choose(0,0);uint64_t reset=dvr_h3d_lifetime_camera_reset_begin(addr(camera[0]));assert(reset);
    dvr_h3d_lifetime_camera_reset_end(addr(camera[0]),reset);
    issue(0,view(),proj(),1,0,0);assert(dvr_h3d_test_camera_selection(&second)&&!second.lifetime.pass);
    ++epoch;choose(0,0);issue(0,view(),proj(),1,0,0);
    assert(dvr_h3d_test_camera_selection(&second)&&second.lifetime.pass&&second.lifetime.pass!=first.lifetime.pass);
    dvr_h3d_pass_lifetime_reset();
    puts("original layer selector and actual SDK camera rows/pass submission: role/eye, disabled/owner-denied and unknown/overwrite/stale/duplicate negatives PASS");
    return 0;
}
