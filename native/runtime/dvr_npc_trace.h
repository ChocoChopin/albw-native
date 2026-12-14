#ifndef DVR_NPC_TRACE_H
#define DVR_NPC_TRACE_H

/* Diagnostic only. Match exact factory-table pointer and authored UNQ/SER;
 * matching tuples in another scene are not source ownership proof. Read
 * nested pointers only through the supplied committed-memory check. A hash
 * is a change detector, not equality proof or a lifetime ticket. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef const uint8_t *(*DvrNpcRead)(uint32_t,size_t);
typedef struct {
    uint32_t pointer, current, previous, pending, blend, listener, bind_count;
    uint32_t slot, holder, object, name, resource, frame, prev_frame, rate, end, weight;
    unsigned mapped, slot_mapped, object_mapped, name_known, wait, kind, loop, restarted, changed;
    int bind;
} DvrNpcAnimTrace;

typedef struct {
    uint32_t actor, handle, primary, secondary, owner, owner_pair[2], node, res, skeleton, world;
    uint32_t position[3], pose_hash, model_world_hash, materials, material_count;
    unsigned profile, unq, ser, generation, retiring, hidden, secondary_hidden, native_cull, second_active;
    int room;
    unsigned model_mapped, owner_mapped, node_mapped, registered, enabled, passes, bone_count, res_mapped, pose_mapped, material_table_mapped;
    DvrNpcAnimTrace anim[2];
} DvrNpcTrace;

static inline uint32_t dvr_npc_u32(const uint8_t *p,size_t off){uint32_t v;memcpy(&v,p+off,4);return v;}
static inline uint16_t dvr_npc_u16(const uint8_t *p,size_t off){uint16_t v;memcpy(&v,p+off,2);return v;}
static inline uint32_t dvr_npc_hash(const uint8_t *p,size_t n){
    uint32_t h=2166136261u;for(size_t i=0;i<n;i++)h=(h^p[i])*16777619u;return h;
}

static inline DvrNpcAnimTrace dvr_npc_anim(DvrNpcRead read,uint32_t va){
    DvrNpcAnimTrace t={0};t.pointer=va;t.bind=-1;
    const uint8_t *a=read(va,0xa8);if(!a)return t;
    t.mapped=1;t.current=dvr_npc_u32(a,0xc);t.previous=dvr_npc_u32(a,0x18);t.pending=dvr_npc_u32(a,0x24);
    t.blend=dvr_npc_u32(a,0x88);t.listener=dvr_npc_u32(a,0xa4);t.bind_count=dvr_npc_u32(a,0x90);
    t.slot=dvr_npc_u32(a,0x14);
    /* A multi-layer state is reported, but not interpreted as one clip. */
    if(t.current!=1)return t;
    const uint8_t *s=read(t.slot,0x28);if(!s)return t;
    t.slot_mapped=1;t.holder=dvr_npc_u32(s,4);t.frame=dvr_npc_u32(s,8);t.prev_frame=dvr_npc_u32(s,0xc);
    t.rate=dvr_npc_u32(s,0x10);t.end=dvr_npc_u32(s,0x14);t.weight=dvr_npc_u32(s,0x20);
    t.loop=s[0x1c];t.bind=(int)(int8_t)s[0x24];t.restarted=s[0x25];t.changed=s[0x26];
    const uint8_t *h=read(t.holder,4);if(!h)return t;t.object=dvr_npc_u32(h,0);
    const uint8_t *o=read(t.object,0x10);if(!o)return t;
    t.object_mapped=1;t.name=dvr_npc_u32(o,0);t.kind=o[5];t.resource=dvr_npc_u32(o,0xc);
    const uint8_t *name=read(t.name,5);if(name){t.name_known=1;t.wait=!memcmp(name,"wait",5);}
    return t;
}

static inline int dvr_npc_trace_capture(DvrNpcRead read,uint32_t actor,const uint32_t profiles[3],DvrNpcTrace *out){
    if(!read||!out||!profiles)return 0;
    const uint8_t *a=read(actor,0x91a);if(!a)return 0;
    uint32_t p=dvr_npc_u32(a,0x2d0);unsigned unq=dvr_npc_u16(a,0x58),ser=dvr_npc_u16(a,0x5a);
    unsigned profile=0,bones=0;
    if(p&&p==profiles[0]&&((unq==260&&ser==55)||(unq==288&&ser==70)||(unq==415&&ser==105))){profile=442;bones=18;}
    else if(p&&p==profiles[1]&&unq==255&&ser==51){profile=443;bones=16;}
    else if(p&&p==profiles[2]&&unq==286&&ser==68){profile=403;bones=16;}
    if(!profile)return 0;
    DvrNpcTrace t={0};t.actor=actor;t.profile=profile;t.unq=unq;t.ser=ser;t.room=(int)(int16_t)dvr_npc_u16(a,0x54);
    t.handle=dvr_npc_u32(a,0x2cc);t.generation=a[0x2d4];t.retiring=a[0x2d7];
    t.primary=dvr_npc_u32(a,0x7a0);t.secondary=dvr_npc_u32(a,0x7a4);
    memcpy(t.position,a+0x3d0,12);t.hidden=(a[0x860]!=0)||(a[0x85e]!=0);t.secondary_hidden=a[0x919];
    t.native_cull=a[0x915];t.second_active=a[0x916];
    t.anim[0]=dvr_npc_anim(read,dvr_npc_u32(a,0x7ac));t.anim[1]=dvr_npc_anim(read,dvr_npc_u32(a,0x7b0));
    const uint8_t *m=read(t.primary,0x16c);
    if(m){
        t.model_mapped=1;t.enabled=m[0x30];t.passes=m[0x168];t.node=dvr_npc_u32(m,0x4c);t.owner=dvr_npc_u32(m,0x54);
        const uint8_t *owner=read(t.owner,8);if(owner){t.owner_mapped=1;memcpy(t.owner_pair,owner,8);}
        const uint8_t *node=read(t.node,5);t.node_mapped=node!=NULL;t.registered=node&&dvr_npc_u32(node,0)==t.primary&&!node[4];
        t.model_world_hash=dvr_npc_hash(m+0x104,0x30);
        const uint8_t *holder=read(dvr_npc_u32(m,0x50),12);
        if(holder)t.res=dvr_npc_u32(holder,8);
        const uint8_t *res=read(t.res,0x78);if(res){t.res_mapped=1;t.bone_count=dvr_npc_u32(res,0x74);}
        t.skeleton=dvr_npc_u32(m,0x24);const uint8_t *sk=read(t.skeleton,0x18);
        if(sk)t.world=dvr_npc_u32(sk,0x14);
        if(t.bone_count==bones){const uint8_t *w=read(t.world,bones*0x30u);if(w){t.pose_mapped=1;t.pose_hash=dvr_npc_hash(w,bones*0x30u);}}
        const uint8_t *table=read(dvr_npc_u32(m,0x20),8);if(table){t.material_table_mapped=1;t.materials=dvr_npc_u32(table,0);t.material_count=dvr_npc_u32(table,4);}
    }
    *out=t;return 1;
}

/* Defined beside the existing native actor-gate diagnostic. */
void albw_dvr_npc_trace(uint32_t actor,const char *phase,int native_visible,int render_visible);
#endif
