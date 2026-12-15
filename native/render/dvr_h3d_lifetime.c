/* This file is deliberately in native/render: tools/gen_ssmap.py excludes
 * that entire host-side directory. Restored guest addresses can never
 * restore our lifetime serial or a previous live registry. */
#include "dvr_h3d_lifetime.h"
#include <pthread.h>
#include <string.h>

typedef struct {
    uint32_t address;
    uint64_t generation,reset;
} Camera;
typedef struct {
    uint64_t pass,camera,projection;
    uint32_t view_object,projection_object;
} Slot;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static struct {
    uint64_t serial,construct,renderer_generation;
    uint32_t renderer,pending_renderer;
    Camera camera[6];
    Slot slot[3][3];
} live;

static uint64_t next(void){
    return live.serial==UINT64_MAX?0:++live.serial;
}
static void forget(void){
    /* Preserve the serial even across failed construction and memory load. */
    live.construct=live.renderer_generation=0;
    live.renderer=live.pending_renderer=0;
    memset(live.camera,0,sizeof live.camera);
    memset(live.slot,0,sizeof live.slot);
}
static void forget_camera(unsigned n){
    if(n<3){
        live.slot[0][n]=(Slot){0};
        live.slot[1][n]=(Slot){0};
    }else live.slot[2][n-3]=(Slot){0};
}
static int camera_index(uint32_t camera){
    if(camera)for(unsigned i=0;i<6;i++)if(live.camera[i].address==camera)return (int)i;
    return -1;
}
uint64_t dvr_h3d_lifetime_construct_begin(uint32_t renderer){
    pthread_mutex_lock(&lock);
    int nested=live.construct!=0;forget();
    uint64_t token=!nested&&renderer&&renderer<=UINT32_MAX-0x2c34u?next():0;
    if(token){live.construct=token;live.pending_renderer=renderer;}
    pthread_mutex_unlock(&lock);return token;
}
void dvr_h3d_lifetime_construct_end(uint64_t token,uint32_t renderer,const uint32_t camera[6]){
    pthread_mutex_lock(&lock);
    if(!token||token!=live.construct){pthread_mutex_unlock(&lock);return;}
    int ok=renderer==live.pending_renderer&&camera;
    for(unsigned i=0;i<6&&ok;i++){
        /* These are the original six distinct constructor outputs, not a
         * later scan of a live object. The maximum is the end of the
         * last proved matrix region, not an assumed allocation size. */
        unsigned end=i<3?0x768u:0x27cu;
        if(!camera[i]||camera[i]>UINT32_MAX-end||
           (camera[i]>=renderer&&camera[i]-renderer<0x2c34u))ok=0;
        for(unsigned j=0;j<i;j++)if(camera[i]==camera[j])ok=0;
    }
    if(ok&&live.serial<=UINT64_MAX-7u){
        live.renderer=renderer;live.renderer_generation=next();
        for(unsigned i=0;i<6;i++)live.camera[i]=(Camera){camera[i],next(),0};
        live.construct=0;live.pending_renderer=0;
    }else forget();
    pthread_mutex_unlock(&lock);
}
void dvr_h3d_lifetime_retire_renderer(uint32_t renderer){
    pthread_mutex_lock(&lock);
    if(renderer&&(renderer==live.renderer||renderer==live.pending_renderer))forget();
    pthread_mutex_unlock(&lock);
}
void dvr_h3d_lifetime_retire_camera(uint32_t camera){
    pthread_mutex_lock(&lock);
    /* A destructor during the original construction leaves the complete
     * six-camera registration unproved. Never read a retired guest object. */
    if(live.construct)forget();
    else{
        int i=camera_index(camera);
        if(i>=0){live.camera[i]=(Camera){0};forget_camera((unsigned)i);}
    }
    pthread_mutex_unlock(&lock);
}
void dvr_h3d_lifetime_reconstruct_camera(uint32_t camera){
    pthread_mutex_lock(&lock);
    /* The base ctor also runs inside the derived ctor. During renderer
     * construction there is no live camera identity to retire. A later
     * placement ctor at a registered address cannot inherit its ID. */
    int i=camera_index(camera);
    if(i>=0){live.camera[i]=(Camera){0};forget_camera((unsigned)i);}
    pthread_mutex_unlock(&lock);
}
uint64_t dvr_h3d_lifetime_camera_reset_begin(uint32_t camera){
    pthread_mutex_lock(&lock);
    int i=camera_index(camera);uint64_t token=0;
    if(i>=0){
        Camera *c=live.camera+i;forget_camera((unsigned)i);
        /* Nested or overlapping reset never renews an unproved lifetime. */
        token=c->generation&&!c->reset?next():0;
        c->generation=0;c->reset=token;
    }
    pthread_mutex_unlock(&lock);return token;
}
void dvr_h3d_lifetime_camera_reset_end(uint32_t camera,uint64_t token){
    pthread_mutex_lock(&lock);
    int i=camera_index(camera);
    if(token&&i>=0&&live.camera[i].reset==token){
        live.camera[i].generation=next();live.camera[i].reset=0;
    }
    pthread_mutex_unlock(&lock);
}
void dvr_h3d_pass_lifetime_reset(void){
    pthread_mutex_lock(&lock);forget();pthread_mutex_unlock(&lock);
}

/* Source: 0012FC20 selects the actual camera in the ctor-owned six slots.
 * 0055A3C8: derived view mode1 +6d0, mode0 +734. 0055A478 constructs
 * the role0/1 projection in renderer+2a00 from the selected mode's
 * projection at camera+528/+5fc. 0053AB78/64: role2 base view and
 * projection choose one of the two original embedded objects. The
 * original selector calls those getters; exact returned subobjects are
 * required, not merely any pointer inside their allocations. */
static Slot *selection(uint32_t renderer,unsigned role,unsigned eye,
        uint32_t camera,uint32_t view,uint32_t projection){
    if(role>2||eye>2||!renderer||renderer!=live.renderer||!live.renderer_generation)return 0;
    unsigned n=(role==2?3:0)+eye;
    Camera *c=live.camera+n;
    if(!camera||camera!=c->address||!c->generation||c->reset)return 0;
    if(role<2){
        if(view!=camera+(role?0x734u:0x6d0u)||projection!=renderer+0x2a00u)return 0;
    }else if((view!=camera+0x10u&&view!=camera+0x190u)||
             (projection!=camera+0x68u&&projection!=camera+0x1f4u))return 0;
    return &live.slot[role][eye];
}
int dvr_h3d_lifetime_select(uint32_t renderer,unsigned role,unsigned eye,
        uint32_t camera,uint32_t view,uint32_t projection,DvrH3dLifetimeProof *out){
    if(!out)return 0;
    *out=(DvrH3dLifetimeProof){0};
    pthread_mutex_lock(&lock);
    Slot *s=selection(renderer,role,eye,camera,view,projection);
    if(s){
        if(!s->pass||s->view_object!=view||s->projection_object!=projection){
            /* A changed original subobject selection is a new scope. A
             * return to a formerly selected region never resurrects it.
             * Matrix contents/actual pose are intentionally not compared. */
            *s=(Slot){0};
            if(live.serial<=UINT64_MAX-3u)*s=(Slot){next(),next(),next(),view,projection};
        }
        if(s->pass)*out=(DvrH3dLifetimeProof){live.renderer_generation,s->pass,s->camera,s->projection};
    }else if(renderer&&renderer==live.renderer){
        /* A failed original selection is evidence of a gap, not permission
         * to resurrect the previously selected subobject on a later call. */
        if(role<3&&eye<3)live.slot[role][eye]=(Slot){0};
        else memset(live.slot,0,sizeof live.slot);
    }
    pthread_mutex_unlock(&lock);return out->pass!=0;
}
int dvr_h3d_lifetime_current(uint32_t renderer,unsigned role,unsigned eye,
        uint32_t camera,uint32_t view,uint32_t projection,const DvrH3dLifetimeProof *proof){
    if(!proof||!proof->renderer||!proof->pass||!proof->camera||!proof->projection)return 0;
    pthread_mutex_lock(&lock);
    Slot *s=selection(renderer,role,eye,camera,view,projection);
    int ok=s&&s->view_object==view&&s->projection_object==projection&&
        proof->renderer==live.renderer_generation&&proof->pass==s->pass&&
        proof->camera==s->camera&&proof->projection==s->projection;
    pthread_mutex_unlock(&lock);return ok;
}
