/* USA 004BFD14 (EU 004BFCEC): update the common actor's model registration
 * from the authored camera range/room test. Derived from the linked
 * build/decomp/ghidra_fallback/ghidra_analyzed5_v4/004/func_004BFD14.c.
 *
 * 0014F794 combines a camera-relative squared XY range (0051D588) with
 * 00581C9C room eligibility. 00324A1C also writes the original result
 * into actor+0x471. Keep that result, the return value, and the original
 * actor+0x915 cull state: 004BC9E8 consumes that state for later actor
 * updates. Separate primary/secondary model and shadow render registration.
 * 004BC7BC/004BCAD8 explicitly hide/show the models using +0x860; retain
 * that guard, +0x85e, and the secondary-model suppression at +0x919.
 */
#include "../route/route.h"
#include <stdlib.h>
#include <stdio.h>
#include "../runtime/dvr_visual_trace.h"
#include "../runtime/dvr_npc_trace.h"
#include "../runtime/dvr_indoor_actor_view.h"
#include "../runtime/dvr_terrain_draw_trace.h"
#include "../render/dvr_command_authored.h"
#include <pthread.h>

int func_00324A1C(int actor);
int albw_dvr_range_set_model_draw_state(uint32_t model,int enabled);
int func_00151148(uint32_t object,int enabled);
int func_00581C9C(int manager,int room);
int albw_neighbour_full_course_active(void);
int albw_neighbour_local_bounds(float box[6]);
extern uint32_t data_0070C8E0;
extern uint32_t data_00709DF8[];
extern uint32_t data_00706E20[];
extern uint32_t data_0070BCD0;
extern uint32_t data_0070FB60;
int func_0052FBA0(int,uint32_t);
extern long g_plat_frames;

static const uint8_t *dvr_npc_read(uint32_t va,size_t bytes){
    extern int albw_mem_ss_region(int,uint8_t **,uint32_t *) __attribute__((weak));
    if(!va||!albw_mem_ss_region)return NULL;
    for(int i=0;i<2;i++){
        uint8_t *base=NULL;uint32_t committed=0;
        if(albw_mem_ss_region(i,&base,&committed)!=0||!base)continue;
        uint64_t start=(uintptr_t)base;
        if(va>=start&&(uint64_t)va-start<=committed&&bytes<=committed-((uint64_t)va-start))return base+((uint64_t)va-start);
    }
    return NULL;
}

/* Only the common actor gate records these model identities. The draw
 * producer consumes them under its own native render lock. Never hold
 * this small host lock while invoking the native registration method. */
enum { INDOOR_MODEL_SLOTS=2048, INDOOR_MODEL_PROBES=8 };
static pthread_mutex_t indoor_lock=PTHREAD_MUTEX_INITIALIZER;
static DvrIndoorPacket indoor_packet;
static DvrIndoorModel indoor_models[INDOOR_MODEL_SLOTS];
unsigned albw_dvr_model_override_count;
/* A native setter for an unrelated model must not acquire the compatibility
 * mutex merely because some other actor has a live range override. Each
 * bucket admits at most INDOOR_MODEL_PROBES records. */
static uint8_t indoor_owned_buckets[INDOOR_MODEL_SLOTS];
/* Also set by a real full-course registration recovery. The same native
 * model/actor registration identity must be revoked on leaving that mode,
 * even if an indoor optical packet has never existed in this process. */
static int indoor_seen;

static int indoor_scope(DvrIndoorScope *out){
    uint32_t scene_manager=data_00709DF8[0];
    const uint8_t *s=dvr_npc_read(scene_manager,0x6b);
    if(!s)return 0;
    DvrIndoorScope v={.scene_manager=scene_manager,.map=data_0070C8E0,
        .course=(int8_t)s[0x18],.scene=(int32_t)dvr_npc_u32(s,0x1c),.generation=s[0x6a]};
    const uint8_t *map=dvr_npc_read(v.map,0x3c);
    if(!map)return 0;
    v.rooms=dvr_npc_u32(map,0x38);
    if(!dvr_indoor_scope_valid(v,(int8_t)s[0x48])||!dvr_npc_read(v.rooms,0x15b42))return 0;
    *out=v;return 1;
}

int albw_dvr_indoor_scope_active(void){
    DvrIndoorScope scope;
    return indoor_scope(&scope);
}

int albw_dvr_indoor_actor_packet(int have_optical){
    const char *off=getenv("ALBW_DVR_ACTOR_VIEW");
    DvrIndoorScope scope={0};
    int valid=have_optical&&(!off||strcmp(off,"0"))&&indoor_scope(&scope);
    if(!valid&&!__atomic_load_n(&indoor_seen,__ATOMIC_RELAXED))return 0;
    pthread_mutex_lock(&indoor_lock);
    indoor_packet=(DvrIndoorPacket){scope,g_plat_frames,valid};
    if(valid)__atomic_store_n(&indoor_seen,1,__ATOMIC_RELAXED);
    pthread_mutex_unlock(&indoor_lock);
    return valid;
}

static int indoor_model_key(uint32_t actor,const uint8_t *a,uint32_t model,DvrIndoorModelKey *out){
    uint32_t handle=dvr_npc_u32(a,0x2cc);
    const uint8_t *m=dvr_npc_read(model,0x16c);
    if(!handle||!m)return 0;
    uint32_t owner=dvr_npc_u32(m,0x54),holder=dvr_npc_u32(m,0x50);
    const uint8_t *pair=dvr_npc_read(owner,8);
    const uint8_t *h=dvr_npc_read(holder,12);
    if(!pair||!dvr_npc_u32(pair,0)||dvr_npc_u32(pair,4)!=handle)return 0;
    *out=(DvrIndoorModelKey){actor,handle,model,owner,dvr_npc_u32(pair,0),holder,h?dvr_npc_u32(h,8):0};return 1;
}

static uint32_t indoor_actor_lookup(uint32_t handle){
    uint32_t mgr=data_00706E20[0];
    if(!mgr||!dvr_npc_read(mgr,0x3dbcc))return 0;
    return (uint32_t)func_0052FBA0((int)(mgr+0x3dbbc),handle);
}

/* Historical group-relation regression fixture. Production correspondence
 * is now recorded at original matrix loads; the visibility gate must not
 * build a parallel per-tick identity table. */
#ifdef DVR_TEST_LEGACY_WRITER_GROUP
/* The common gate is the actual producer of these model/volume relations.
 * Cache only this tick's relation, under the existing native-only lock.
 * The lookup rechecks guest membership and registration generations; no
 * consumer thread ever dereferences a guest actor or takes this lock. */
extern unsigned dvr_native_observer_enabled __attribute__((weak));
extern uint64_t interp_model_lifetime(uint32_t,uint32_t) __attribute__((weak));
typedef struct {uint32_t key,actor,handle;long frame;unsigned conflict;} WriterOwner;
static WriterOwner writer_owner[INDOOR_MODEL_SLOTS];
static void writer_owner_record(uint32_t key,uint32_t actor,uint32_t handle){
    if(!key)return;
    unsigned first=((key>>4)*2654435761u)&(INDOOR_MODEL_SLOTS-1);
    WriterOwner *spare=NULL;
    for(unsigned i=0;i<INDOOR_MODEL_PROBES;i++){
        WriterOwner *p=&writer_owner[(first+i)&(INDOOR_MODEL_SLOTS-1)];
        if(p->key==key&&p->frame==g_plat_frames){
            if(p->actor!=actor||p->handle!=handle)p->conflict=1;
            return;
        }
        if(!spare&&(!p->key||p->frame!=g_plat_frames))spare=p;
    }
    if(spare)*spare=(WriterOwner){key,actor,handle,g_plat_frames,0};
}
static void writer_group_record(uint32_t actor,const uint8_t *a){
    if(!&dvr_native_observer_enabled||!__atomic_load_n(&dvr_native_observer_enabled,__ATOMIC_RELAXED)||!interp_model_lifetime)return;
    uint32_t handle=dvr_npc_u32(a,0x2cc);
    if(!handle||!a[0x2d6]||a[0x2d7])return;
    uint32_t primary=dvr_npc_u32(a,0x7a0),secondary=dvr_npc_u32(a,0x7a4),shadow=dvr_npc_u32(a,0x78c);
    const uint8_t *s=dvr_npc_read(shadow,0x20);uint32_t volume=s?dvr_npc_u32(s,0x1c):0;
    pthread_mutex_lock(&indoor_lock);
    writer_owner_record(primary,actor,handle);writer_owner_record(secondary,actor,handle);writer_owner_record(volume,actor,handle);
    pthread_mutex_unlock(&indoor_lock);
}
static uint64_t writer_model_generation(uint32_t actor,const uint8_t *a,uint32_t model,uint32_t *node_out){
    DvrIndoorModelKey k;
    const uint8_t *m=dvr_npc_read(model,0x16c);
    if(!m||!m[0x30]||!indoor_model_key(actor,a,model,&k))return 0;
    uint32_t node=dvr_npc_u32(m,0x4c);
    const uint8_t *n=dvr_npc_read(node,5);
    if(!n||dvr_npc_u32(n,0)!=model||n[4])return 0;
    uint64_t lifetime=interp_model_lifetime(node,model);
    if(lifetime)*node_out=node;
    return lifetime;
}
/* Player_SyncModel (001DC9C8) writes the dedicated controller at +600
 * and the shadow wrapper at +60c. Neither is the common range gate's
 * +7a0/+7a4/+78c. Read the original live PlayerData binding under the
 * render owner, rather than guessing a player from a model name. */
static int writer_player_group(uint32_t key,DvrCmdWriterGroup *out){
    const uint8_t *root=dvr_npc_read(data_0070FB60,0x14);
    uint32_t actor=root?dvr_npc_u32(root,0x10):0;
    const uint8_t *a=dvr_npc_read(actor,0x610);
    if(!a)return 0;
    DvrTerrainPlayerModels models=dvr_terrain_player_models(a,dvr_npc_read);
    uint32_t shadow=dvr_npc_u32(a,0x60c);
    const uint8_t *s=dvr_npc_read(shadow,0x20);
    uint32_t volume=s?dvr_npc_u32(s,0x1c):0;
    if(key!=models.models[0]&&key!=models.models[1]&&key!=volume)return 0;
    uint32_t handle=dvr_npc_u32(a,0x2cc);
    if(!models.valid||!handle||a[0x2d7]||indoor_actor_lookup(handle)!=actor)return -1;
    DvrCmdWriterGroup g={.actor=actor,.handle=handle,.primary=models.models[0],.secondary=models.models[1],
        .shadow=shadow,.volume=volume};
    g.primary_lifetime=writer_model_generation(actor,a,g.primary,&g.primary_node);
    if(g.secondary){
        const uint8_t *m=dvr_npc_read(g.secondary,0x16c);DvrIndoorModelKey k;
        /* The alternate player model may exist without ever having been
         * submitted to TaskRender. Only that exact inactive state can be
         * omitted. An active or ambiguously registered part must be proven. */
        if(m&&!m[0x30]&&!dvr_npc_u32(m,0x4c)&&indoor_model_key(actor,a,g.secondary,&k))g.secondary=0;
        else g.secondary_lifetime=writer_model_generation(actor,a,g.secondary,&g.secondary_node);
    }
    const uint8_t *v=dvr_npc_read(volume,0xa3);
    if(s&&dvr_npc_u32(s,0)==actor&&v&&v[0xa1]==1&&v[0xa2]<2)
        g.shadow_lifetime=interp_model_lifetime(volume,volume);
    if((key!=g.primary&&key!=g.secondary&&key!=g.volume)||!dvr_cmd_writer_group_valid(&g))return -1;
    *out=g;return 1;
}
int albw_dvr_writer_group(uint32_t key,DvrCmdWriterGroup *out){
    if(!key||!out||!interp_model_lifetime)return 0;
    int player=writer_player_group(key,out);
    if(player)return player>0;
    WriterOwner owner={0};unsigned first=((key>>4)*2654435761u)&(INDOOR_MODEL_SLOTS-1);
    pthread_mutex_lock(&indoor_lock);
    for(unsigned i=0;i<INDOOR_MODEL_PROBES;i++){
        const WriterOwner *p=&writer_owner[(first+i)&(INDOOR_MODEL_SLOTS-1)];
        if(p->key==key&&p->frame==g_plat_frames){owner=*p;break;}
    }
    pthread_mutex_unlock(&indoor_lock);
    if(!owner.actor||owner.conflict||indoor_actor_lookup(owner.handle)!=owner.actor)return 0;
    const uint8_t *a=dvr_npc_read(owner.actor,0x7a8);
    if(!a||!a[0x2d6]||a[0x2d7]||dvr_npc_u32(a,0x2cc)!=owner.handle)return 0;
    DvrCmdWriterGroup g={.actor=owner.actor,.handle=owner.handle,.primary=dvr_npc_u32(a,0x7a0),
        .secondary=dvr_npc_u32(a,0x7a4),.shadow=dvr_npc_u32(a,0x78c)};
    g.primary_lifetime=writer_model_generation(owner.actor,a,g.primary,&g.primary_node);
    if(g.secondary)g.secondary_lifetime=writer_model_generation(owner.actor,a,g.secondary,&g.secondary_node);
    if(g.shadow){
        const uint8_t *s=dvr_npc_read(g.shadow,0x20);g.volume=s?dvr_npc_u32(s,0x1c):0;
        const uint8_t *v=dvr_npc_read(g.volume,0xa3);
        /* 002C3980 constructs and initially lists the volume itself;
         * 002C3B08 retires it before destruction. The wrapper/actor
         * relationship is established separately by this original gate.
         * A list toggle or manager migration is not a construction. */
        if(v&&v[0xa1]==1&&v[0xa2]<2)g.shadow_lifetime=interp_model_lifetime(g.volume,g.volume);
    }
    if((key!=g.primary&&key!=g.secondary&&key!=g.volume)||!dvr_cmd_writer_group_valid(&g))return 0;
    *out=g;return 1;
}

#endif
/* The shadow override skips exactly one native list unlink. Track that
 * obligation independently of model registration (an actor can replace a
 * model without replacing its shadow). All fields are native identities
 * saved together with the original list state by the existing ssmap.
 * The common native list setter cancels ownership even on an idempotent
 * authored enable: a later scope loss must not undo an authored action. */
typedef struct {
    uint32_t volume,shadow,actor,handle,manager,list_type,list_offset;
} DvrShadowHold;
static DvrShadowHold shadow_holds[INDOOR_MODEL_SLOTS];
unsigned albw_dvr_shadow_hold_count;

static int shadow_hold_key(uint32_t actor,const uint8_t *a,uint32_t shadow,DvrShadowHold *out){
    uint32_t handle=dvr_npc_u32(a,0x2cc),manager=data_0070BCD0;
    const uint8_t *s=dvr_npc_read(shadow,0x20);
    uint32_t volume=s?dvr_npc_u32(s,0x1c):0;
    const uint8_t *v=dvr_npc_read(volume,0xa3),*mgr=dvr_npc_read(manager,0x138);
    if(!handle||!a[0x2d6]||a[0x2d7]||!v||!mgr||v[0xa1]!=1||v[0xa2]>=2||
       indoor_actor_lookup(handle)!=actor)return 0;
    *out=(DvrShadowHold){volume,shadow,actor,handle,manager,v[0xa2],
        dvr_npc_u32(mgr,0x124+0x10*v[0xa2])};
    return 1;
}
static void shadow_hold_drop(DvrShadowHold *p){
    if(p&&p->volume){
        memset(p,0,sizeof *p);
        __atomic_sub_fetch(&albw_dvr_shadow_hold_count,1,__ATOMIC_RELAXED);
    }
}
/* Protected by indoor_lock, as are the existing exact actor identities.
 * No live entry is evicted to admit another hold. */
static DvrShadowHold *shadow_hold_find(uint32_t volume,int allocate){
    unsigned first=((volume>>4)*2654435761u)&(INDOOR_MODEL_SLOTS-1);
    DvrShadowHold *spare=NULL;
    for(unsigned i=0;i<INDOOR_MODEL_PROBES;i++){
        DvrShadowHold *p=&shadow_holds[(first+i)&(INDOOR_MODEL_SLOTS-1)];
        if(p->volume==volume)return p;
        if(!spare&&!p->volume)spare=p;
    }
    if(!allocate)return NULL;
    if(!spare)for(unsigned i=0;i<INDOOR_MODEL_PROBES;i++){
        DvrShadowHold *p=&shadow_holds[(first+i)&(INDOOR_MODEL_SLOTS-1)];
        if(p->manager!=data_0070BCD0||indoor_actor_lookup(p->handle)!=p->actor){
            shadow_hold_drop(p);spare=p;break;
        }
    }
    return spare;
}
void albw_dvr_shadow_list_write(uint32_t volume){
    if(!volume||!__atomic_load_n(&albw_dvr_shadow_hold_count,__ATOMIC_RELAXED))return;
    pthread_mutex_lock(&indoor_lock);
    shadow_hold_drop(shadow_hold_find(volume,0));
    pthread_mutex_unlock(&indoor_lock);
}
static int shadow_hold_record(uint32_t actor,const uint8_t *a,uint32_t shadow){
    DvrShadowHold key;
    if(!shadow_hold_key(actor,a,shadow,&key))return 0;
    pthread_mutex_lock(&indoor_lock);
    DvrShadowHold *p=shadow_hold_find(key.volume,1);
    if(p){
        if(!p->volume)__atomic_add_fetch(&albw_dvr_shadow_hold_count,1,__ATOMIC_RELAXED);
        *p=key;
    }
    pthread_mutex_unlock(&indoor_lock);
    return p!=NULL;
}
static int shadow_hold_consume(uint32_t actor,const uint8_t *a,uint32_t shadow){
    DvrShadowHold key;
    if(!__atomic_load_n(&albw_dvr_shadow_hold_count,__ATOMIC_RELAXED)||
       !shadow_hold_key(actor,a,shadow,&key))return 0;
    pthread_mutex_lock(&indoor_lock);
    DvrShadowHold *p=shadow_hold_find(key.volume,0);
    int owned=p&&!memcmp(p,&key,sizeof key);
    /* A reused volume with a different live owner cannot inherit it. */
    shadow_hold_drop(p);
    pthread_mutex_unlock(&indoor_lock);
    return owned;
}

/* The fixed table only holds observations, never borrowed resources. A
 * collision cannot evict an override still owned by a live actor. */
static unsigned indoor_hash(uint32_t model){
    return ((model>>4)*2654435761u)&(INDOOR_MODEL_SLOTS-1);
}
static void indoor_store(DvrIndoorModel *p,DvrIndoorModel value){
    uint32_t old=p->recovered?p->key.model:0;
    uint32_t next=value.recovered?value.key.model:0;
    if(old!=next){
        if(next&&(!old||indoor_hash(old)!=indoor_hash(next)))
            __atomic_add_fetch(&indoor_owned_buckets[indoor_hash(next)],1,__ATOMIC_RELAXED);
        if(old&&(!next||indoor_hash(old)!=indoor_hash(next)))
            __atomic_sub_fetch(&indoor_owned_buckets[indoor_hash(old)],1,__ATOMIC_RELAXED);
        if(!old)__atomic_add_fetch(&albw_dvr_model_override_count,1,__ATOMIC_RELAXED);
        else if(!next)__atomic_sub_fetch(&albw_dvr_model_override_count,1,__ATOMIC_RELAXED);
    }
    *p=value;
}
static DvrIndoorModel *indoor_find(uint32_t model,int allocate){
    unsigned first=indoor_hash(model);
    DvrIndoorModel *spare=NULL;
    for(unsigned i=0;i<INDOOR_MODEL_PROBES;i++){
        DvrIndoorModel *p=&indoor_models[(first+i)&(INDOOR_MODEL_SLOTS-1)];
        if(p->key.model==model)return p;
        if(!spare&&(!p->key.model||(!p->recovered&&g_plat_frames-p->frame>1)))spare=p;
    }
    if(!allocate)return NULL;
    if(!spare)for(unsigned i=0;i<INDOOR_MODEL_PROBES;i++){
        DvrIndoorModel *p=&indoor_models[(first+i)&(INDOOR_MODEL_SLOTS-1)];
        if(g_plat_frames-p->frame>1&&indoor_actor_lookup(p->key.handle)!=p->key.actor){spare=p;break;}
    }
    if(spare)indoor_store(spare,(DvrIndoorModel){0});
    return spare;
}

/* Original model setters own their registration writes, even if idempotent.
 * Range-gate calls use the distinct internal entry and retain our obligation.
 * Never hold indoor_lock across the native render manager lock. */
void albw_dvr_model_draw_state_write(uint32_t model){
    if(!model||!__atomic_load_n(&indoor_owned_buckets[indoor_hash(model)],__ATOMIC_RELAXED))return;
    pthread_mutex_lock(&indoor_lock);
    DvrIndoorModel *p=indoor_find(model,0);
    if(p&&p->recovered)indoor_store(p,(DvrIndoorModel){0});
    pthread_mutex_unlock(&indoor_lock);
}

static int indoor_slot(uint32_t actor,const uint8_t *a,uint32_t model,DvrIndoorScope scope,
        int eligible,int native_visible,int native_changed,int hidden){
    DvrIndoorModelKey key={0};
    if(!eligible){
        pthread_mutex_lock(&indoor_lock);
        int known=indoor_find(model,0)!=NULL;
        pthread_mutex_unlock(&indoor_lock);
        if(!known){if(native_changed&&!hidden)albw_dvr_range_set_model_draw_state(model,native_visible);return native_visible;}
    }
    int valid=indoor_model_key(actor,a,model,&key);
    if(!valid){if(native_changed&&!hidden)albw_dvr_range_set_model_draw_state(model,native_visible);return native_visible;}
    eligible=eligible&&key.holder&&key.resource;
    pthread_mutex_lock(&indoor_lock);
    DvrIndoorModel *p=indoor_find(model,eligible&&!hidden);
    if(p&&p->key.model&&!dvr_indoor_registration_same(p->key,key)&&(!eligible||hidden))p=NULL;
    int recovered=p&&dvr_indoor_registration_same(p->key,key)&&p->recovered;
    int optical=eligible&&!hidden&&p&&dvr_indoor_packet_current(indoor_packet,scope,g_plat_frames);
    int want=native_visible||optical;
    int was=RF(GPTR_TO(char,model),0x30,uint8_t)!=0;
    int change=!hidden&&(native_changed||(!native_visible&&((optical&&!was)||recovered)));
    int remove_recovery=p&&recovered&&!hidden&&!want&&change;
    if(p){
        if(hidden){if(dvr_indoor_registration_same(p->key,key))p->admitted=0;}
        else indoor_store(p,(DvrIndoorModel){key,scope,g_plat_frames,(unsigned)optical,
            (unsigned)(remove_recovery||(!native_visible&&optical&&(recovered||native_changed||!was)))});
    }
    pthread_mutex_unlock(&indoor_lock);
    if(change&&(native_changed||was!=want))albw_dvr_range_set_model_draw_state(model,want);
    if(remove_recovery){
        pthread_mutex_lock(&indoor_lock);
        p=indoor_find(model,0);
        if(p&&dvr_indoor_registration_same(p->key,key)&&!p->admitted){
            DvrIndoorModel next=*p;next.recovered=0;indoor_store(p,next);
        }
        pthread_mutex_unlock(&indoor_lock);
    }
    if(change&&want&&!native_visible&&!was)
        fprintf(stderr,"DVR_ACTOR_GATE: f=%ld actor=%08x model=%08x room=%d native=0 render=1 indoor=1\n",
            g_plat_frames,actor,model,(int)(int16_t)dvr_npc_u16(a,0x54));
    return want;
}

/* Full-course recovery historically changed the native registration while
 * leaving the actor's native cull flag alone. If the course disappears
 * while that flag is still hidden, the next gate has no native transition
 * and cannot know it must undo the change. Record only the registration
 * actually recovered here, using the same live ownership key and cleanup
 * as indoor recovery. No new state is consulted on the ordinary native
 * path before the first actual recovery. */
static int full_model_slot(uint32_t actor,const uint8_t *a,uint32_t model,
        int native_visible,int render_visible,int native_changed){
    int was=RF(GPTR_TO(char,model),0x30,uint8_t)!=0;
    DvrIndoorModelKey key={0};
    if(!native_visible&&render_visible&&(native_changed||!was)){
        /* Registration identity, rather than the currently bound resource,
         * is what we must own to undo this change. The native draw gate
         * still validates the model and its actual live owner. */
        int valid=a[0x2d6]&&!a[0x2d7]&&indoor_model_key(actor,a,model,&key)&&
            indoor_actor_lookup(key.handle)==actor;
        if(valid){
            pthread_mutex_lock(&indoor_lock);
            DvrIndoorModel *p=indoor_find(model,1);
            if(p){
                indoor_store(p,(DvrIndoorModel){.key=key,.frame=g_plat_frames,.recovered=1});
                __atomic_store_n(&indoor_seen,1,__ATOMIC_RELAXED);
            }else valid=0;
            pthread_mutex_unlock(&indoor_lock);
        }
        /* An untracked enable could outlive its native room. Keep the
         * original native result when exact recovery ownership is absent. */
        if(!valid)render_visible=0;
    }
    int revoke=0;
    if((native_visible||!render_visible)&&__atomic_load_n(&indoor_seen,__ATOMIC_RELAXED)&&
       indoor_model_key(actor,a,model,&key)){
        pthread_mutex_lock(&indoor_lock);
        DvrIndoorModel *p=indoor_find(model,0);
        if(p&&dvr_indoor_registration_same(p->key,key)){
            revoke=p->recovered;indoor_store(p,(DvrIndoorModel){0});
        }
        pthread_mutex_unlock(&indoor_lock);
    }
    /* On unchanged native cull, only a registration actually recovered by
     * us may be disabled. Authored show can leave it enabled independently. */
    if(native_changed||(was!=render_visible&&(render_visible||revoke)))
        albw_dvr_range_set_model_draw_state(model,render_visible);
    return render_visible;
}

int albw_dvr_indoor_actor_draw(uint32_t model,int optical){
    if(!__atomic_load_n(&indoor_seen,__ATOMIC_RELAXED))return 0;
    pthread_mutex_lock(&indoor_lock);
    DvrIndoorModel *p=indoor_find(model,0);
    DvrIndoorModel r=p?*p:(DvrIndoorModel){0};
    DvrIndoorPacket packet=indoor_packet;
    pthread_mutex_unlock(&indoor_lock);
    if(!r.key.model||indoor_actor_lookup(r.key.handle)!=r.key.actor)return 0;
    const uint8_t *a=dvr_npc_read(r.key.actor,0x91a);
    DvrIndoorModelKey key={0};
    if(!a||!indoor_model_key(r.key.actor,a,model,&key)||
       (dvr_npc_u32(a,0x7a0)!=model&&dvr_npc_u32(a,0x7a4)!=model))return 0;
    int current=optical&&dvr_indoor_packet_current(packet,packet.scope,g_plat_frames);
    int room_ok=current&&a[0x2d6]&&!a[0x2d7]&&a[0x2d4]==packet.scope.generation&&
        !a[0x860]&&!a[0x85e]&&(dvr_npc_u32(a,0x7a0)==model||!a[0x919])&&
        func_00581C9C((int)packet.scope.map,(int)(int16_t)dvr_npc_u16(a,0x54));
    return dvr_indoor_draw_policy(r,key,packet.scope,g_plat_frames,current,room_ok);
}

void albw_dvr_npc_trace(uint32_t actor,const char *phase,int native_visible,int render_visible){
    if(!dvr_visual_trace_frame(g_plat_frames))return;
    extern char data_00727C28[];
    uint32_t profiles[3],mgr=0;memcpy(&profiles[0],data_00727C28+442*4,4);
    memcpy(&profiles[1],data_00727C28+443*4,4);memcpy(&profiles[2],data_00727C28+403*4,4);
    DvrNpcTrace t;if(!dvr_npc_trace_capture(dvr_npc_read,actor,profiles,&t))return;
    memcpy(&mgr,data_00709DF8,4);const uint8_t *sc=dvr_npc_read(mgr,0x20);
    int course=sc?sc[0x18]:-1,scene=sc?(int)dvr_npc_u32(sc,0x1c):-1;
    fprintf(stderr,"DVR_NPC_STATE: f=%ld phase=%s course=%d scene=%d profile=%u unq=%u ser=%u room=%d actor=%08x handle=%08x gen_selector=%u retiring=%u native=%d render=%d cull=%u hidden=%u secondary_hidden=%u second_active=%u pos_bits=%08x,%08x,%08x primary=%08x secondary=%08x model_mapped=%u owner=%08x owner_mapped=%u pair0=%08x pair1=%08x node=%08x node_mapped=%u registered=%u enabled=%u previous_passes=%02x res=%08x res_mapped=%u skel=%08x bone_count=%u world=%08x pose_mapped=%u pose_hash=%08x model_world_hash=%08x materials=%08x material_table_mapped=%u material_count=%u\n",
        g_plat_frames,phase,course,scene,t.profile,t.unq,t.ser,t.room,t.actor,t.handle,t.generation,t.retiring,native_visible,render_visible,t.native_cull,t.hidden,t.secondary_hidden,t.second_active,t.position[0],t.position[1],t.position[2],t.primary,t.secondary,t.model_mapped,t.owner,t.owner_mapped,t.owner_pair[0],t.owner_pair[1],t.node,t.node_mapped,t.registered,t.enabled,t.passes,t.res,t.res_mapped,t.skeleton,t.bone_count,t.world,t.pose_mapped,t.pose_hash,t.model_world_hash,t.materials,t.material_table_mapped,t.material_count);
    for(unsigned i=0;i<2;i++){
        const DvrNpcAnimTrace *a=&t.anim[i];
        fprintf(stderr,"DVR_NPC_ANIM: f=%ld phase=%s actor=%08x handle=%08x animator=%u ptr=%08x mapped=%u current=%u previous=%u pending=%u blend_bits=%08x listener=%08x bind_count=%u slot=%08x slot_mapped=%u holder=%08x object=%08x object_mapped=%u kind=%u name=%08x name_known=%u wait=%u resource=%08x frame_bits=%08x prev_bits=%08x rate_bits=%08x end_bits=%08x weight_bits=%08x loop=%u bind=%d restarted=%u changed=%u\n",
            g_plat_frames,phase,t.actor,t.handle,i,a->pointer,a->mapped,a->current,a->previous,a->pending,a->blend,a->listener,a->bind_count,a->slot,a->slot_mapped,a->holder,a->object,a->object_mapped,a->kind,a->name,a->name_known,a->wait,a->resource,a->frame,a->prev_frame,a->rate,a->end,a->weight,a->loop,a->bind,a->restarted,a->changed);
    }
}

static void dvr_shadow_gate_trace(char *a,int native_visible,int render_visible,int native_changed,int held){
    if(!dvr_visual_trace_frame(g_plat_frames))return;
    uint32_t shadow=RF(a,0x78c,uint32_t);
    if(!shadow)return;
    char *volume=RP(GPTR_TO(char,shadow),0x1c);
    if(!volume)return;
    fprintf(stderr,"DVR_SHADOW_GATE_STATE: f=%ld actor=%08x model=%08x shadow=%08x volume=%08x room=%d native=%d render=%d transition=%d held=%d listed=%u hide=%u/%u/%u native_cull=%u pos=%g,%g,%g\n",
        g_plat_frames,GPTR_OF(a),RF(a,0x7a0,uint32_t),shadow,GPTR_OF(volume),(int)RF(a,0x54,int16_t),native_visible,render_visible,native_changed,held,
        (unsigned)RF(volume,0xa1,uint8_t),(unsigned)RF(a,0x860,uint8_t),(unsigned)RF(a,0x85e,uint8_t),(unsigned)RF(a,0x919,uint8_t),(unsigned)RF(a,0x915,uint8_t),
        (double)RF(a,0x3d0,float),(double)RF(a,0x3d4,float),(double)RF(a,0x3d8,float));
}

int func_004BFD14(int actor)
{
    char *a=GPTR_TO(char,(uint32_t)actor);
    int result=func_00324A1C(actor);
    if(RF(a,0x860,uint8_t)||RF(a,0x85e,uint8_t)){
        if(actor!=-0x410&&__atomic_load_n(&indoor_seen,__ATOMIC_RELAXED)){
            uint32_t primary=RF(a,0x7a0,uint32_t),secondary=RF(a,0x7a4,uint32_t);
            if(primary)indoor_slot((uint32_t)actor,(const uint8_t *)a,primary,(DvrIndoorScope){0},0,0,0,1);
            if(secondary)indoor_slot((uint32_t)actor,(const uint8_t *)a,secondary,(DvrIndoorScope){0},0,0,0,1);
        }
        if(actor!=-0x410)RF(a,0x471,uint8_t)=0;
        if(actor!=-0x410)dvr_shadow_gate_trace(a,result!=0,0,0,0);
        if(actor!=-0x410)albw_dvr_npc_trace((uint32_t)actor,"gate",result!=0,0);
#ifdef DVR_TEST_LEGACY_WRITER_GROUP
        if(actor!=-0x410)writer_group_record((uint32_t)actor,(const uint8_t *)a);
#endif
        return result;
    }

    int native_visible=result!=0;
    int native_changed=(RF(a,0x915,uint8_t)!=0)==native_visible;
    int render_visible=native_visible;
    const char *off=getenv("ALBW_DVR_ACTOR_VIEW");
    float local[6];
    /* Full-course mode may remain set briefly during actual scene
     * teardown. Require a valid currently loaded overworld area. */
    int vr=(!off||strcmp(off,"0"))&&albw_neighbour_full_course_active()
        &&albw_neighbour_local_bounds(local);
    DvrIndoorScope scope={0};
    int indoor=(!vr&&(!off||strcmp(off,"0"))&&
        __atomic_load_n(&indoor_seen,__ATOMIC_RELAXED)&&indoor_scope(&scope)&&
        RF(a,0x2d6,uint8_t)&&!RF(a,0x2d7,uint8_t)&&RF(a,0x2d4,uint8_t)==scope.generation&&
        func_00581C9C((int)scope.map,RF(a,0x54,int16_t))!=0);
    if(vr&&!native_visible&&RF(a,0x3ac,float)>=0.f&&data_0070C8E0){
        /* Do not relax the native room/stage check. If it passes, the
         * failure was only the old camera-plane range. Registered models
         * subsequently use the actual binocular selection in 001312BC. */
        render_visible=func_00581C9C((int)data_0070C8E0,
                                    RF(a,0x54,int16_t))!=0;
    }

    if(native_changed)RF(a,0x915,uint8_t)=!native_visible;
    if(!vr&&__atomic_load_n(&indoor_seen,__ATOMIC_RELAXED)){
        uint32_t primary=RF(a,0x7a0,uint32_t),secondary=RF(a,0x7a4,uint32_t);
        int eligible=indoor&&(native_visible||RF(a,0x3ac,float)>=0.f);
        if(primary)render_visible=indoor_slot((uint32_t)actor,(const uint8_t *)a,primary,scope,eligible,native_visible,native_changed,0);
        if(secondary)indoor_slot((uint32_t)actor,(const uint8_t *)a,secondary,scope,eligible,native_visible,native_changed,RF(a,0x919,uint8_t)!=0);
    }else if(native_changed||(vr&&!native_visible)){
        uint32_t primary=RF(a,0x7a0,uint32_t);
        uint32_t secondary=RF(a,0x7a4,uint32_t);
        int desired=render_visible;
        /* While the native range flag is hidden, room eligibility can
         * change without a native range transition. Reconcile through
         * the original idempotent model registration method, within
         * the exact same explicit-hide guards as the native gate. */
        if(primary){
            char *m=GPTR_TO(char,primary);
            int was=RF(m,0x30,uint8_t)!=0;
            if(vr)render_visible=full_model_slot((uint32_t)actor,(const uint8_t *)a,primary,native_visible,desired,native_changed);
            else if(native_changed||was!=render_visible)
                albw_dvr_range_set_model_draw_state(primary,render_visible);
            if(vr&&render_visible&&!native_visible&&(native_changed||!was))
                fprintf(stderr,"DVR_ACTOR_GATE: f=%ld actor=%08x model=%08x room=%d native=0 render=1\n",
                        g_plat_frames,(unsigned)actor,primary,(int)RF(a,0x54,int16_t));
        }
        if(secondary&&!RF(a,0x919,uint8_t)){
            char *m=GPTR_TO(char,secondary);
            if(vr)full_model_slot((uint32_t)actor,(const uint8_t *)a,secondary,native_visible,desired,native_changed);
            else if(native_changed||(RF(m,0x30,uint8_t)!=0)!=render_visible)
                albw_dvr_range_set_model_draw_state(secondary,render_visible);
        }
    }
    /* 00151148 -> 002C34A4 links/unlinks the volume at shadow+0x1c;
     * +0xa1 of that volume is its actual listed state. 00518694's
     * binocular caster path cannot recover a volume already unlinked by
     * the old actor camera range. Keep an already enabled caster through
     * a range-only rejection. Never enable a currently unlisted volume
     * just because its actor is optically eligible: 002CD4E0, for example,
     * explicitly disables the shadow during an authored animation. The
     * original native-visible transition still controls native re-enable.
     * Room loss must still remove the caster, including when +0x915 did
     * not change. Explicit actor hide/show above remains untouched. */
    uint32_t shadow=RF(a,0x78c,uint32_t);
    int held=0;
    if(shadow){
        int extend=vr&&!albw_dvr_shadow_range_legacy();
        if(!extend){
            if(native_changed)func_00151148(shadow,native_visible);
            else if(!native_visible&&shadow_hold_consume((uint32_t)actor,(const uint8_t *)a,shadow)){
                func_00151148(shadow,0);
                fprintf(stderr,"DVR_SHADOW_RANGE_RELEASE: f=%ld actor=%08x shadow=%08x room=%d\n",
                        g_plat_frames,(unsigned)actor,shadow,(int)RF(a,0x54,int16_t));
            }
        }else{
            char *volume=RP(GPTR_TO(char,shadow),0x1c);
            int listed=volume&&RF(volume,0xa1,uint8_t)!=0;
            if(native_changed&&native_visible)func_00151148(shadow,1);
            else if(!native_visible&&!render_visible){
                /* An unchanged native cull flag grants no new unlink.
                 * The authored setter may already have reclaimed the
                 * listed volume while the actor was out of range. */
                if(native_changed)func_00151148(shadow,0);
                else if(shadow_hold_consume((uint32_t)actor,(const uint8_t *)a,shadow)){
                    func_00151148(shadow,0);
                    fprintf(stderr,"DVR_SHADOW_RANGE_RELEASE: f=%ld actor=%08x shadow=%08x room=%d\n",
                            g_plat_frames,(unsigned)actor,shadow,(int)RF(a,0x54,int16_t));
                }
            }
            held=!native_visible&&render_visible&&listed;
            if(native_changed&&held&&!shadow_hold_record((uint32_t)actor,(const uint8_t *)a,shadow)){
                /* No exact ownership, no skipped native unlink. */
                func_00151148(shadow,0);held=0;
            }
            if(native_changed&&held)
                fprintf(stderr,"DVR_SHADOW_RANGE_HOLD: f=%ld actor=%08x shadow=%08x volume=%08x room=%d listed=1 pos=%.3f,%.3f,%.3f\n",
                    g_plat_frames,(unsigned)actor,shadow,GPTR_OF(volume),(int)RF(a,0x54,int16_t),
                    (double)RF(a,0x3d0,float),(double)RF(a,0x3d4,float),(double)RF(a,0x3d8,float));
        }
    }
    dvr_shadow_gate_trace(a,native_visible,render_visible,native_changed,held);
    albw_dvr_npc_trace((uint32_t)actor,"gate",native_visible,render_visible);
#ifdef DVR_TEST_LEGACY_WRITER_GROUP
    if(actor!=-0x410)writer_group_record((uint32_t)actor,(const uint8_t *)a);
#endif
    return result;
}
