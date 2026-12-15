/* Exercise the actual common actor gate and render admission with native
 * layout memory, a controlled native room predicate and model registration.
 * No game, stage or GPU is needed. */
#include <assert.h>
#define DVR_TEST_LEGACY_WRITER_GROUP 1
#include "../native/compilefix/func_004BFD14.c"
#include "../native/render/dvr_model_lifetime.h"

static unsigned char arena[0x90000];
static unsigned char *a=arena+0x1000,*m=arena+0x2000,*second=arena+0x2200;
static unsigned char *sm=arena+0x4000,*map=arena+0x4100,*rooms=arena+0x5000;
static unsigned char *manager=arena+0x20000;
static unsigned char *pair=arena+0x3000,*pair2=arena+0x3010,*holder=arena+0x3020;
static unsigned char *shadow=arena+0x3200;
static unsigned char *volume=arena+0x3700,*shadow_manager=arena+0x3900;
static unsigned char *render_manager=arena+0x60000,*node=arena+0x65000,*node2=arena+0x65010;
uint32_t data_0070C8E0,data_00709DF8[1],data_00706E20[1],data_0070BCD0;
uint32_t data_0070FB60;
char data_00727C28[2000],data_0070B960[4];
long g_plat_frames=100;
unsigned dvr_native_observer_enabled;
static DvrModelLifetime lifetime_registry;
static int native_visible,room_ok=1,full,registrations,shadow_updates,live_actor=1,shadow_legacy;
int func_004BC7BC(uint32_t actor);
void func_004BCAD8(int actor);
int func_004CF478(uint32_t model,int enabled);

int albw_mem_ss_region(int i,uint8_t **base,uint32_t *committed){
    if(i)return -1;
    *base=arena;*committed=sizeof arena;return 0;
}
int func_00324A1C(int actor){assert((uint32_t)actor==GPTR_OF(a));RF(a,0x471,uint8_t)=native_visible;return native_visible;}
void func_0010C0B8(void *cs){assert(cs==render_manager+0x2bc8);++registrations;}
int func_0010EEE0(void *cs){assert(cs==render_manager+0x2bc8);return 0;}
int func_001300D4(int mgr,uint32_t model){
    assert((uint32_t)mgr==GPTR_OF(render_manager));
    assert(model==GPTR_OF(m)||model==GPTR_OF(second));
    return (int)GPTR_OF(model==GPTR_OF(m)?node:node2);
}
void interp_model_register(uint32_t n,uint32_t owner){
    assert((n==GPTR_OF(node)&&owner==GPTR_OF(m))||(n==GPTR_OF(node2)&&owner==GPTR_OF(second))||(n==GPTR_OF(volume)&&owner==n));
    assert(dvr_model_lifetime_register(&lifetime_registry,n,owner));
}
void interp_model_retire(uint32_t n){assert(n==GPTR_OF(node)||n==GPTR_OF(node2)||n==GPTR_OF(volume));dvr_model_lifetime_retire(&lifetime_registry,n);}
uint64_t interp_model_lifetime(uint32_t n,uint32_t owner){return dvr_model_lifetime_lookup(&lifetime_registry,n,owner);}
int func_002C34A4(int object,int listed){
    assert((uint32_t)object==GPTR_OF(volume)||(uint32_t)object==GPTR_OF(arena+0x3b00));
    RF(GPTR_TO(char,object),0xa1,uint8_t)=listed;++shadow_updates;return 0;
}
int func_00581C9C(int mgr,int room){assert((uint32_t)mgr==data_0070C8E0);assert(room==3);return room_ok;}
int func_0052FBA0(int list,uint32_t handle){
    assert((uint32_t)list==GPTR_OF(manager)+0x3dbbc);
    return live_actor&&handle==RF(a,0x2cc,uint32_t)?(int)GPTR_OF(a):0;
}
int albw_neighbour_full_course_active(void){return full;}
int albw_neighbour_local_bounds(float box[6]){(void)box;return full;}
int albw_dvr_shadow_range_legacy(void){return shadow_legacy;}
int dvr_visual_trace_frame(long frame){(void)frame;return 0;}

/* Link the actual original shadow constructor/destructor overrides. The
 * stubs implement only their allocator, list and constant dependencies. */
static uint32_t volume_constants[12],rng_word;
uint32_t DAT_002c3ac0,DAT_002c3ac4,DAT_002c3ac8,DAT_002c3b44;
uint32_t *DAT_002c3acc=volume_constants,*DAT_002c3ad0=volume_constants,
    *DAT_002c3ad4=volume_constants,*DAT_002c3ad8=volume_constants,*DAT_002c3adc=&rng_word;
static int volume_manager_word;
int *DAT_002c3ae0=&volume_manager_word,*DAT_002c3b48=&volume_manager_word;
uint32_t *func_002C3980(uint32_t *,unsigned);
uint32_t *func_002C3B08(uint32_t *);
int func_0010DA7C(uint32_t *p,uint32_t ignored,int type){assert(type==3);(void)ignored;return (int)(uintptr_t)p;}
int func_001119F4(uint32_t *p,uint32_t *q){memcpy(p,q,48);return 0;}
int func_00111A64(uint32_t *p){assert(p==&rng_word);return 0;}
int func_0010F1DC(int *list,int *link){assert(list==(int *)(shadow_manager+0x118)&&link==(int *)(volume+0x10));link[0]=1;return 0;}
void func_0010F1F8(int *link,float ignored){assert(link==(int *)(volume+0x10));(void)ignored;link[0]=link[1]=0;}
int func_004A1520(uint32_t *p){assert(p==(uint32_t *)volume&&!interp_model_lifetime(GPTR_OF(p),GPTR_OF(p)));return (int)(uintptr_t)p;}

static int draw(unsigned char *model,int optical){return albw_dvr_indoor_actor_draw(GPTR_OF(model),optical);}
static int enabled(unsigned char *model){return RF(model,0x30,uint8_t);}
static void gate(void){assert(func_004BFD14((int)GPTR_OF(a))==native_visible);assert(RF(a,0x915,uint8_t)==!native_visible);}
static void tick(void){++g_plat_frames;assert(albw_dvr_indoor_actor_packet(1));}

int main(void){
    assert((uintptr_t)arena<=UINT32_MAX);
    data_0070C8E0=GPTR_OF(map);data_00709DF8[0]=GPTR_OF(sm);data_00706E20[0]=GPTR_OF(manager);
    RF(sm,0x18,int8_t)=3;RF(sm,0x1c,int32_t)=0;RF(sm,0x48,int8_t)=-1;
    RF(map,0x38,uint32_t)=GPTR_OF(rooms);
    assert(albw_dvr_indoor_scope_active());
    RF(a,0x2d6,uint8_t)=1;RF(a,0x2cc,uint32_t)=77;RF(a,0x54,int16_t)=3;
    RF(a,0x3ac,float)=10;RF(a,0x7a0,uint32_t)=GPTR_OF(m);RF(a,0x7a4,uint32_t)=GPTR_OF(second);
    RF(a,0x78c,uint32_t)=GPTR_OF(shadow);
    RF(shadow,0x1c,uint32_t)=GPTR_OF(volume);
    data_0070BCD0=GPTR_OF(shadow_manager);
    RF(pair,0,uint32_t)=1;RF(pair,4,uint32_t)=77;RF(pair2,0,uint32_t)=1;RF(pair2,4,uint32_t)=77;
    RF(m,0x54,uint32_t)=GPTR_OF(pair);RF(second,0x54,uint32_t)=GPTR_OF(pair2);
    RF(m,0x50,uint32_t)=RF(second,0x50,uint32_t)=GPTR_OF(holder);RF(holder,8,uint32_t)=GPTR_OF(arena+0x3500);
    RF(data_0070B960,0,uint32_t)=GPTR_OF(render_manager);
    RF(m,0x30,uint8_t)=RF(second,0x30,uint8_t)=1;
    RF(m,0x4c,uint32_t)=GPTR_OF(node);RF(second,0x4c,uint32_t)=GPTR_OF(node2);
    RF(m,0x164,uint32_t)=RF(second,0x164,uint32_t)=0x3e;
    /* Native range rejection alone, before any actual optical packet. */
    gate();assert(!enabled(m)&&!enabled(second)&&registrations==2&&shadow_updates==1);
    assert(!draw(m,0));
    /* Full-course recovery is an actual registration override. Leaving
     * that course while the native range flag remains hidden must revoke
     * the exact override even if no indoor optical packet ever existed. */
    RF(sm,0x18,int8_t)=0;full=1;gate();
    assert(enabled(m)&&enabled(second)&&RF(a,0x471,uint8_t)==0);
    full=0;assert(draw(m,0)==-1&&draw(second,0)==-1);
    gate();assert(!enabled(m)&&!enabled(second)&&!draw(m,0));
    full=1;gate();assert(enabled(m)&&enabled(second));
    /* Room eligibility changes without a native range transition. */
    room_ok=0;gate();assert(!enabled(m)&&!enabled(second));
    room_ok=1;gate();assert(enabled(m)&&enabled(second));
    /* Explicit hides are not undone by recovery cleanup. The secondary
     * model remains governed by the native secondary suppression flag. */
    RF(a,0x919,uint8_t)=1;RF(a,0x860,uint8_t)=1;
    full=0;gate();assert(draw(m,0)==-1&&draw(second,0)==-1);
    RF(a,0x860,uint8_t)=0;gate();assert(!enabled(m)&&draw(second,0)==-1);
    RF(a,0x919,uint8_t)=0;gate();assert(!enabled(second));
    /* Recycled pointer/handle cannot inherit a retired registration. */
    full=1;gate();assert(enabled(m)&&enabled(second));
    full=0;RF(a,0x2cc,uint32_t)=78;RF(pair,4,uint32_t)=RF(pair2,4,uint32_t)=78;
    assert(!draw(m,0));gate();assert(enabled(m)&&enabled(second));
    /* Return to the original test's native hidden baseline. */
    RF(m,0x30,uint8_t)=RF(second,0x30,uint8_t)=0;
    RF(a,0x2cc,uint32_t)=77;RF(pair,4,uint32_t)=RF(pair2,4,uint32_t)=77;
    gate();assert(!enabled(m)&&!enabled(second));
    RF(sm,0x18,int8_t)=3;
    assert(albw_dvr_indoor_actor_packet(1));gate();
    assert(enabled(m)&&enabled(second)&&draw(m,1)==1&&draw(second,1)==1);
    assert(RF(a,0x471,uint8_t)==0&&RF(a,0x915,uint8_t)==1&&shadow_updates==1);
    assert(!draw(arena+0x2600,1));
    /* Rejection must immediately suppress a recovered model before the
     * next registration update, then remove just that override. */
    room_ok=0;assert(draw(m,1)==-1);gate();assert(!enabled(m)&&!enabled(second)&&!draw(m,1));
    room_ok=1;tick();gate();assert(enabled(m)&&draw(m,1)==1);
    RF(a,0x919,uint8_t)=1;assert(draw(second,1)==-1);gate();assert(draw(second,1)==-1);
    RF(a,0x919,uint8_t)=0;gate();assert(draw(second,1)==1);
    RF(a,0x860,uint8_t)=1;assert(draw(m,1)==-1);gate();assert(RF(a,0x471,uint8_t)==0);
    RF(a,0x860,uint8_t)=0;gate();assert(draw(m,1)==1);
    RF(a,0x2d7,uint8_t)=1;assert(draw(m,1)==-1);RF(a,0x2d7,uint8_t)=0;
    live_actor=0;assert(!draw(m,1));live_actor=1;
    /* A rebinding changes optical identity, but the old registration is
     * still ours. Missing binding must remove the recovery, and a fresh
     * valid binding may be observed only through the normal actor gate. */
    RF(holder,8,uint32_t)=GPTR_OF(arena+0x3600);assert(draw(m,1)==-1);
    gate();assert(enabled(m)&&draw(m,1)==1);
    RF(holder,8,uint32_t)=0;assert(draw(m,1)==-1);gate();assert(!enabled(m)&&!enabled(second));
    RF(holder,8,uint32_t)=GPTR_OF(arena+0x3500);gate();assert(enabled(m)&&draw(m,1)==1);
    RF(pair,4,uint32_t)=99;assert(!draw(m,1));RF(pair,4,uint32_t)=77;
    /* Same pointer but new room generation cannot reuse admission. */
    RF(sm,0x6a,uint8_t)=1;tick();assert(draw(m,1)==-1);gate();assert(!enabled(m));
    RF(a,0x2d4,uint8_t)=1;gate();assert(enabled(m)&&draw(m,1)==1);
    RF(sm,0x48,int8_t)=0;assert(!albw_dvr_indoor_scope_active());assert(!albw_dvr_indoor_actor_packet(1));assert(draw(m,0)==-1);gate();assert(!enabled(m));
    RF(sm,0x48,int8_t)=-1;tick();gate();assert(enabled(m));
    ++g_plat_frames;assert(!albw_dvr_indoor_actor_packet(0));assert(draw(m,0)==-1);gate();assert(!enabled(m));
    tick();gate();assert(enabled(m));g_plat_frames+=2;gate();assert(!enabled(m));
    tick();gate();assert(enabled(m));
    /* Native visibility and its shadow transitions remain independent. */
    native_visible=1;gate();assert(enabled(m)&&RF(a,0x471,uint8_t)==1&&shadow_updates==2);
    assert(!albw_dvr_indoor_actor_packet(0));assert(!draw(m,0));gate();assert(enabled(m));
    native_visible=0;gate();assert(!enabled(m)&&shadow_updates==3);
    RF(sm,0x18,int8_t)=0;assert(!albw_dvr_indoor_scope_active());assert(!albw_dvr_indoor_actor_packet(1));gate();assert(!enabled(m));
    RF(sm,0x18,int8_t)=3;RF(sm,0x1c,int32_t)=16;assert(!albw_dvr_indoor_actor_packet(1));
    RF(sm,0x1c,int32_t)=0;RF(sm,0x6a,uint8_t)=2;assert(!albw_dvr_indoor_actor_packet(1));
    /* A native-visible transition takes back ownership from the full
     * recovery. Conversely, a changed resource alone cannot strand the
     * recovered registration, and indoor transfer needs fresh admission. */
    RF(sm,0x18,int8_t)=0;RF(sm,0x6a,uint8_t)=RF(a,0x2d4,uint8_t)=0;
    full=1;live_actor=0;gate();assert(!enabled(m)&&!enabled(second));
    live_actor=1;gate();assert(enabled(m)&&enabled(second));
    native_visible=1;gate();full=0;assert(!draw(m,0)&&enabled(m));
    native_visible=0;gate();assert(!enabled(m)&&!enabled(second));
    full=1;gate();assert(enabled(m)&&enabled(second));
    RF(holder,8,uint32_t)=0;full=0;assert(draw(m,0)==-1);
    gate();assert(!enabled(m)&&!enabled(second));
    RF(holder,8,uint32_t)=GPTR_OF(arena+0x3500);
    full=1;gate();assert(enabled(m)&&enabled(second));
    full=0;RF(sm,0x18,int8_t)=3;assert(albw_dvr_indoor_actor_packet(1));
    assert(draw(m,1)==-1);gate();assert(draw(m,1)==1&&enabled(m));
    assert(!albw_dvr_indoor_actor_packet(0));gate();assert(!enabled(m)&&!enabled(second));
    /* A range-only native transition holds an already listed shadow.
     * The native cull byte does not change on leaving full-course mode.
     * Only the skipped unlink is ours; an explicit authored setter can
     * take it back even when the list byte was already 1. */
    RF(sm,0x18,int8_t)=0;full=1;native_visible=1;gate();
    assert(RF(volume,0xa1,uint8_t)==1);
    native_visible=0;gate();assert(RF(volume,0xa1,uint8_t)==1);
    full=0;gate();assert(!RF(volume,0xa1,uint8_t));
    full=1;native_visible=1;gate();native_visible=0;gate();
    assert(RF(volume,0xa1,uint8_t)==1);
    func_00151148(GPTR_OF(shadow),1); /* authored idempotent enable */
    /* Native hidden state is unchanged while room eligibility falls.
     * The authored setter already reclaimed the listed volume. */
    room_ok=0;gate();assert(RF(volume,0xa1,uint8_t)==1);
    assert(!albw_dvr_shadow_hold_count);room_ok=1;
    full=0;gate();assert(RF(volume,0xa1,uint8_t)==1);
    func_00151148(GPTR_OF(shadow),0);
    full=1;native_visible=1;gate();native_visible=0;gate();
    func_00151148(GPTR_OF(shadow),0);func_00151148(GPTR_OF(shadow),1);
    full=0;gate();assert(RF(volume,0xa1,uint8_t)==1);
    func_00151148(GPTR_OF(shadow),0);
    /* Same actor, replaced shadow volume: an unrelated new list entry
     * must not inherit the old held-unlink obligation. */
    full=1;native_visible=1;gate();native_visible=0;gate();
    RF(shadow,0x1c,uint32_t)=GPTR_OF(arena+0x3b00);
    RF(arena+0x3b00,0xa1,uint8_t)=1;full=0;gate();
    assert(RF(arena+0x3b00,0xa1,uint8_t)==1);
    RF(shadow,0x1c,uint32_t)=GPTR_OF(volume);func_00151148(GPTR_OF(shadow),0);
    assert(!albw_dvr_shadow_hold_count);
    /* A native-visible transition and a genuine room rejection both use
     * the original setter and end ownership, as does the legacy switch. */
    full=1;native_visible=1;gate();native_visible=0;gate();
    assert(albw_dvr_shadow_hold_count==1);
    native_visible=1;gate();full=0;gate();
    assert(RF(volume,0xa1,uint8_t)==1&&!albw_dvr_shadow_hold_count);
    full=1;native_visible=0;gate();room_ok=0;gate();
    assert(!RF(volume,0xa1,uint8_t)&&!albw_dvr_shadow_hold_count);room_ok=1;
    /* The native gate still owns its ordinary changed-state disable,
     * even if an authored setter enabled a volume while out of range. */
    native_visible=1;gate();func_00151148(GPTR_OF(shadow),1);
    room_ok=0;native_visible=0;gate();
    assert(!RF(volume,0xa1,uint8_t)&&!albw_dvr_shadow_hold_count);room_ok=1;
    native_visible=1;gate();native_visible=0;gate();
    shadow_legacy=1;gate();
    assert(!RF(volume,0xa1,uint8_t)&&!albw_dvr_shadow_hold_count);shadow_legacy=0;
    /* List-manager replacement or a recycled actor handle cannot consume
     * the old obligation, even with the exact same volume pointer. */
    native_visible=1;gate();native_visible=0;gate();
    data_0070BCD0=GPTR_OF(arena+0x3d00);full=0;gate();
    assert(RF(volume,0xa1,uint8_t)==1&&!albw_dvr_shadow_hold_count);
    data_0070BCD0=GPTR_OF(shadow_manager);func_00151148(GPTR_OF(shadow),0);
    full=1;native_visible=1;gate();native_visible=0;gate();
    RF(a,0x2cc,uint32_t)=78;RF(pair,4,uint32_t)=RF(pair2,4,uint32_t)=78;
    full=0;gate();assert(RF(volume,0xa1,uint8_t)==1&&!albw_dvr_shadow_hold_count);
    RF(a,0x2cc,uint32_t)=77;RF(pair,4,uint32_t)=RF(pair2,4,uint32_t)=77;
    func_00151148(GPTR_OF(shadow),0);
    /* No mapped manager means no provable native list ownership.
     * Keep the original unlink rather than retain an untracked volume. */
    full=1;native_visible=1;gate();data_0070BCD0=0;native_visible=0;gate();
    assert(!RF(volume,0xa1,uint8_t)&&!albw_dvr_shadow_hold_count);
    data_0070BCD0=GPTR_OF(shadow_manager);
    /* Actual original hide/show callbacks can change draw registration
     * without changing actor+0x915. Room loss in that unchanged state
     * must not overwrite the authored show of an unowned model. */
    full=0;native_visible=1;gate();native_visible=0;gate();
    assert(!enabled(m)&&!enabled(second));
    func_004BC7BC(GPTR_OF(a));func_004BCAD8((int)GPTR_OF(a));
    assert(enabled(m)&&enabled(second)&&RF(a,0x915,uint8_t)==1);
    full=1;room_ok=0;gate();assert(enabled(m)&&enabled(second));
    /* A genuine changed native state still has its original authority. */
    native_visible=1;gate();native_visible=0;gate();
    assert(!enabled(m)&&!enabled(second));
    /* Even when the compatibility gate previously owned the enabled
     * registration, an authored hide/show supersedes that obligation. */
    room_ok=1;native_visible=1;gate();native_visible=0;gate();
    assert(enabled(m)&&enabled(second)&&albw_dvr_model_override_count==2);
    func_004BC7BC(GPTR_OF(a));func_004BCAD8((int)GPTR_OF(a));
    assert(!albw_dvr_model_override_count);
    room_ok=0;gate();assert(enabled(m)&&enabled(second));
    full=0;gate();assert(enabled(m)&&enabled(second));
    /* An idempotent native write also reclaims just its own model. */
    full=1;room_ok=1;native_visible=1;gate();native_visible=0;gate();
    assert(albw_dvr_model_override_count==2);
    assert(indoor_owned_buckets[indoor_hash(GPTR_OF(m))]==1);
    assert(indoor_owned_buckets[indoor_hash(GPTR_OF(second))]==1);
    int before=registrations;assert(func_004CF478(GPTR_OF(m),1)==1);
    assert(registrations==before&&albw_dvr_model_override_count==1);
    room_ok=0;gate();assert(enabled(m)&&!enabled(second)&&!albw_dvr_model_override_count);
    for(unsigned i=0;i<INDOOR_MODEL_SLOTS;i++)assert(!indoor_owned_buckets[i]);
    /* The fast rejection filter is a count, not a one-bit collision
     * marker: removing one exact owner cannot hide a colliding owner. */
    uint32_t one=GPTR_OF(m),two=one+16u*INDOOR_MODEL_SLOTS;
    assert(indoor_hash(one)==indoor_hash(two));
    DvrIndoorModel *p=indoor_find(one,1);
    assert(p);indoor_store(p,(DvrIndoorModel){.key.model=one,.recovered=1});
    p=indoor_find(two,1);
    assert(p);indoor_store(p,(DvrIndoorModel){.key.model=two,.recovered=1});
    assert(indoor_owned_buckets[indoor_hash(one)]==2&&albw_dvr_model_override_count==2);
    albw_dvr_model_draw_state_write(one+16);
    assert(albw_dvr_model_override_count==2);
    albw_dvr_model_draw_state_write(two);
    assert(indoor_owned_buckets[indoor_hash(one)]==1&&albw_dvr_model_override_count==1);
    albw_dvr_model_draw_state_write(one);
    assert(!indoor_owned_buckets[indoor_hash(one)]&&!albw_dvr_model_override_count);
    /* The constructor inserts before any visibility setter. Its generation
     * survives idempotent and ordinary list toggles, not destruction/reuse. */
    volume_manager_word=(int)GPTR_OF(shadow_manager);
    RF(shadow_manager,0x124,int)=0x10;
    rng_word=GPTR_OF(&rng_word);
    memset(volume,0,0xa8);
    assert(func_002C3980((uint32_t *)volume,7)==(uint32_t *)volume);
    uint64_t vgen=interp_model_lifetime(GPTR_OF(volume),GPTR_OF(volume));
    assert(vgen&&RF(volume,0xa1,uint8_t)==1&&RF(shadow_manager,0x120,int)==1);
    func_00151148(GPTR_OF(shadow),0);func_00151148(GPTR_OF(shadow),1);
    assert(interp_model_lifetime(GPTR_OF(volume),GPTR_OF(volume))==vgen);
    /* An exact actor relation is admitted only after the common gate and
     * requires the current handle, registered models and constructed volume. */
    full=0;room_ok=1;native_visible=1;
    RF(a,0x915,uint8_t)=0;RF(a,0x860,uint8_t)=RF(a,0x85e,uint8_t)=0;
    RF(m,0x30,uint8_t)=RF(second,0x30,uint8_t)=1;
    RF(node,0,uint32_t)=GPTR_OF(m);RF(node2,0,uint32_t)=GPTR_OF(second);
    RF(node,4,uint8_t)=RF(node2,4,uint8_t)=0;
    interp_model_register(GPTR_OF(node),GPTR_OF(m));interp_model_register(GPTR_OF(node2),GPTR_OF(second));
    dvr_native_observer_enabled=1;DvrCmdWriterGroup group;
    ++g_plat_frames;assert(!albw_dvr_writer_group(GPTR_OF(m),&group));
    gate();assert(albw_dvr_writer_group(GPTR_OF(m),&group));
    assert(group.shadow_lifetime==vgen&&group.primary==GPTR_OF(m)&&group.secondary==GPTR_OF(second));
    assert(albw_dvr_writer_group(GPTR_OF(volume),&group));
    live_actor=0;assert(!albw_dvr_writer_group(GPTR_OF(volume),&group));live_actor=1;
    func_00151148(GPTR_OF(shadow),0);assert(!albw_dvr_writer_group(GPTR_OF(m),&group));
    func_00151148(GPTR_OF(shadow),1);assert(albw_dvr_writer_group(GPTR_OF(volume),&group));
    assert(func_002C3B08((uint32_t *)volume)==(uint32_t *)volume);
    assert(!interp_model_lifetime(GPTR_OF(volume),GPTR_OF(volume))&&!albw_dvr_writer_group(GPTR_OF(m),&group));
    assert(!RF(shadow_manager,0x120,int));
    assert(func_002C3980((uint32_t *)volume,7)==(uint32_t *)volume);
    assert(interp_model_lifetime(GPTR_OF(volume),GPTR_OF(volume))>vgen);
    ++g_plat_frames;assert(!albw_dvr_writer_group(GPTR_OF(volume),&group));
    gate();assert(albw_dvr_writer_group(GPTR_OF(volume),&group)&&group.shadow_lifetime>vgen);
    /* Player_SyncModel has a separate controller and shadow. The old
     * common slots deliberately contain no usable player binding. */
    unsigned char *player_data=arena+0x3c00,*controller=arena+0x3d00;
    data_0070FB60=GPTR_OF(player_data);RF(player_data,0x10,uint32_t)=GPTR_OF(a);
    RF(a,0x600,uint32_t)=GPTR_OF(controller);RF(a,0x60c,uint32_t)=GPTR_OF(shadow);
    RF(controller,0x10,uint32_t)=GPTR_OF(m);RF(controller,0x14,uint32_t)=GPTR_OF(second);
    RF(shadow,0,uint32_t)=GPTR_OF(a);
    RF(a,0x7a0,uint32_t)=RF(a,0x7a4,uint32_t)=RF(a,0x78c,uint32_t)=0;
    ++g_plat_frames;
    assert(albw_dvr_writer_group(GPTR_OF(m),&group)&&group.secondary==GPTR_OF(second));
    assert(albw_dvr_writer_group(GPTR_OF(volume),&group)&&group.shadow==GPTR_OF(shadow));
    RF(second,0x30,uint8_t)=0;RF(second,0x4c,uint32_t)=0;
    assert(albw_dvr_writer_group(GPTR_OF(m),&group)&&!group.secondary);
    assert(!albw_dvr_writer_group(GPTR_OF(second),&group));
    RF(second,0x4c,uint32_t)=GPTR_OF(node2);
    assert(!albw_dvr_writer_group(GPTR_OF(m),&group));
    RF(second,0x4c,uint32_t)=0;
    RF(shadow,0,uint32_t)=0;assert(!albw_dvr_writer_group(GPTR_OF(m),&group));
    RF(shadow,0,uint32_t)=GPTR_OF(a);
    live_actor=0;assert(!albw_dvr_writer_group(GPTR_OF(m),&group));live_actor=1;
    RF(pair,4,uint32_t)=78;assert(!albw_dvr_writer_group(GPTR_OF(m),&group));RF(pair,4,uint32_t)=77;
    interp_model_retire(GPTR_OF(node));assert(!albw_dvr_writer_group(GPTR_OF(volume),&group));
    puts("dedicated player controller and shadow binding: pass");
    puts("original volume construction/destruction and actor writer group generations: pass");
    puts("indoor and full-course native actor gate: pass");return 0;
}
