/* Zoom-out: the terrain of the overworld areas around the current one (native/NEIGHBOUR_TERRAIN.md).
 *
 * The problem. The game keeps ONE overworld area loaded (two while the screen scrolls from one
 * to the next). On the 3DS screen nothing else is ever visible. With the port's zoom-out
 * (Esc > Video > Zoom, up to 200 %) the camera sees past the area's edge, where nothing is
 * loaded: the clear colour (blue) shows. Culling is not the cause (ALBW_CULL_MARGIN=100 +
 * ALBW_NO_CULL_LISTS=1 give the same picture).
 *
 * What this does. While zoomed out on the overworld, it creates the terrain model of each
 * area within view distance of Link, exactly as the game creates its own (actor MapField,
 * USA 004D1E9C), but standalone: no actor, no collision, no objects, no resource-manager entry.
 * The models are ordinary game models, so the game's renderer draws them with the same
 * lighting, fog and culling as the current area. Only the terrain model (its big trees, cliffs,
 * fences, paths and water are part of it): the neighbours' people, enemies, grass tufts, rocks
 * and pots are not there, and its animated materials (MapField 0016A2FC..) stand still.
 *
 * Per neighbour ("slot"):
 *   1. bytes: Archive/<area>.szs from the ROM (native/assets romfs + yaz0 + sarc), entry
 *      World/MapActor/<model>.bch (the name from field_areas.h, tools/gen_field_areas.py),
 *      cut down to the area's square (clip_to_square: the strip past it is dropped);
 *   2. memory: one block of the pmem arena (saved with save states) holding a sead ExpHeap
 *      (0010CC7C ExpHeap::create(addr, size, name, lock), on no heap list); the BCH bytes and
 *      every object below are allocated in it, with it as the current heap (0010983C), so
 *      allocations made without an explicit heap land there too;
 *   3. resource: the "bch" resource factory's newResource (006893EC: a 0x120-byte BCH resource,
 *      constructor 00234700), filled like sead's DirectResourceFactoryBase (0049A690): +0x14
 *      data, +0x18 size, +0x1C buffer size, +0x20 bit 0 = "owns the buffer" (0: the heap owns
 *      it); then doCreate_ (vtable +0x18, 00233F4C) and the set-up the area loader runs on
 *      every BCH (0023387C: relocation, GPU registration -> sdk/h3d.c h3d_register_file);
 *   4. model: 00533400(res, name) finds the model resource; ModelFactory::create (002C2D00)
 *      with MapField's argument (EU 004D1E74 ... sp+0x58: flags 1, kind 0, +0x38 = 1, +0x39 =
 *      0xC4); +0x164 |= 0x90000 as MapField does. ModelFactory registers it with the scene
 *      (001329C4) and the render list, which draws it from then on;
 *   5. place: model+0x80 (3x4 local matrix) = translation to the area's centre, +0x164 |=
 *      0x40000000 (matrix changed), 004CEAF0 (world matrix). A terrain model's matrix is a
 *      plain translation (measured on FieldLight24/25 terrain) to the course position + the
 *      stage file's offset of the model (field_areas.h x / z, the centre of its square).
 *
 * Removal: model destructor (vtable slot 0, 004D0A60: unlinks it from the scene list, the
 * render list and the list-draw registry), resource deleting destructor (vtable +0xC,
 * 002347C8), both with the slot's heap current so their frees find it (sead findContainHeap
 * 0010E2A4 tries the current heap first); then the block goes back to the arena.
 *
 * The game's own models always win: every neighbour draw is pushed back in depth (render/h3d.c
 * recognises it by its vertex data lying in a slot's BCH bytes, albw_neighbour_draw; polygon
 * offset ALBW_NEIGHBOUR_DEPTH units, default 20000), so wherever the game draws (the current
 * area, the strips its model draws past its square, the low-detail copies of neighbours some
 * areas carry, the area being scrolled to), its pixels stay and the neighbours only fill what
 * would be the clear colour. Without that, the desert's plateau (y 5.5) covered FieldLight24's
 * southern trees (y 3.8), and skipping areas the game "had" left the graveyard's (FieldLight12)
 * neighbours blue: its fld_o_15_low etc. reach only a few units into them (user, slots 1 / 2).
 * With ALBW_NEIGHBOUR_DEPTH=0 (debug) an area where the game has a terrain model at its centre
 * is not loaded, and a loaded one is hidden (+0x164 bit 0x1000: submit_models,
 * compilefix/func_001312BC.c, skips the list draw), so two copies never z-fight.
 *
 * When: once per frame, at the frame end (plat_frame_end_hook, platform.c), between two game
 * frames - the point where save states are taken, nothing of the game runs. Active only with
 * zoom > 100 %, on course 0 (FieldLight) or 1 (FieldDark), the scene manager present and no
 * scene change pending (scene manager +0x48 = -1, set by 004EF418); otherwise every slot is
 * removed at once, before the game starts tearing the area down. At most one area is loaded per
 * frame (nearest first), so entering an area while zoomed out spreads the work.
 *
 * Save states: the slot table (statics of this file) and the arena are saved and restored
 * together, so the models of a loaded state are those its slots name. Nothing host-side is kept
 * between frames (the ROM bytes are freed in the same call), and no host state may be kept in a
 * static here: a state loaded in a new process brings the saved value back (a "romfs opened"
 * flag did, and every later load failed).
 *
 * Switches: ALBW_NEIGHBOURS=0 off; ALBW_NEIGHBOUR_REACH (view reach in world units at 100 %,
 * default 16, times the zoom); ALBW_NEIGHBOUR_MAX (slots, default 8, at most NT_SLOTS);
 * ALBW_NEIGHBOUR_LOG=1 one line per frame with the wanted / loaded / hidden areas, =2 also every
 * second each terrain model of the scene with its world matrix;
 * ALBW_NEIGHBOUR_ONLY=FieldLight25[,FieldLight32...] (debug) only those areas;
 * ALBW_NEIGHBOUR_CUT=0 (debug) draw the models uncut;
 * ALBW_NEIGHBOUR_DEPTH=N polygon offset units of the depth push (render/h3d.c, default 20000; at
 * 200000 neighbours were pushed past the far plane and vanished; 0 = off, see above). */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include "runtime.h"
#include "../route/route.h"
#include "../assets/romfs.h"
#include "../assets/yaz0.h"
#include "../assets/sarc.h"
#include "../assets/bch.h"
#include "field_areas.h"
#include "../render/dvr_visibility.h"
#include "dvr_visual_trace.h"
#include "dvr_terrain_light.h"
#include "dvr_terrain_draw_trace.h"
#include "dvr_house_terrain_story.h"
#include "dvr_periodic_detail.h"

/* Decompiler-derived shadow draw translation uses ghidra_types.h, so keep
 * the stdlib/environment parser in the native runtime translation unit. */
int albw_dvr_visual_trace_active(void){
    extern long g_plat_frames;
    return dvr_visual_trace_frame(g_plat_frames);
}

/* ------------------------------------------------------------------ game symbols */
extern char data_00709DF8[];   /* scene manager (004EECD4): +0x18 s8 course, +0x1C scene, +0x48 s8 pending */
extern uint32_t data_00715210[]; /* sead::HeapMgr::sInstancePtr ("this" of setCurrentHeap) */
extern long g_plat_frames;
float albw_view_zoom(void);              /* platform.c: 1 = 100 % */
const float *albw_debug_player_pos(void); /* debug_spawn.c: Link's position */
const char *albw_rom_path(void);          /* sdk/fs.c: the ROM the game runs from */

void *func_0010CC7C(void *addr, uint32_t size, route_safestr *name, int lock); /* ExpHeap::create */
void *func_0010983C(void *heap_mgr, void *heap);  /* HeapMgr::setCurrentHeap_ -> previous */
void *func_0010CF28(uint32_t size, void *heap, int32_t align); /* operator new(size, heap, align) */
void *func_006893EC(void *factory, void *heap, int32_t align); /* "bch" factory newResource */
int func_0023387C(void *res, void *heap);         /* BCH resource set-up */
uint32_t func_00533400(void *res, route_safestr *name); /* model resource by name */
uint32_t func_002C2D00(void *arg);                /* ModelFactory::create */
void func_004CEAF0(int model);                    /* model: world matrix from +0x80 */
void func_004CE804(int model,int environment,int direct,int force,float blend);

typedef void (*vfn_do_create)(void *self, void *data, uint32_t size, void *heap);
typedef void (*vfn_self)(void *self);

/* ------------------------------------------------------------------ constants */
enum {
    NT_SLOTS = sizeof field_areas / sizeof *field_areas,
    COURSE_FIELD_LIGHT = 0, COURSE_FIELD_DARK = 1,
    SM_COURSE = 0x18, SM_SCENE = 0x1C, SM_PENDING = 0x48,      /* scene manager */
    SCENE_MODELS = 0x50,                                       /* *data_0070B960: model list */
    M_LOCAL = 0x80, M_WORLD = 0x104, M_FLAGS = 0x164,          /* model */
    M_FLAG_HIDDEN = 0x1000, M_FLAG_LISTDRAW = 0x2000000, M_FLAG_DIRTY = 0x40000000,
    M_FLAG_MAPFIELD = 0x90000,
    R_DATA = 0x14, R_SIZE = 0x18, R_BUFSIZE = 0x1C, R_FLAGS = 0x20, /* sead::DirectResource */
};
#define SAME_CENTRE 0.5f  /* a game terrain model "is" at an area centre within this */

/* Fast exact identity from the same generated authored table. The checked
 * hit has no mutable cache or save-state dependency. Fall back to the old
 * exact search for a malformed/unknown name or an inconsistent index. */
static int nt_hex_digit(unsigned char c){
    if(c>='0'&&c<='9')return c-'0';
    if(c>='A'&&c<='F')return c-'A'+10;
    return -1;
}
static int nt_area_lookup(int course,const char *name,size_t len){
    if(!name)return -1;
    if(course>=0&&course<2&&len==8&&!strncmp(name,course?"fld_u_":"fld_o_",6)){
        int hi=nt_hex_digit((unsigned char)name[6]),lo=nt_hex_digit((unsigned char)name[7]);
        if(hi>=0&&lo>=0){
            unsigned row=field_area_by_code[course][hi*16+lo];
            if(row&&row<=NT_SLOTS){
                const FieldArea *a=field_areas+row-1;
                if(a->course==course&&strlen(a->model)==len&&!strncmp(name,a->model,len))
                    return (int)row-1;
            }
        }
    }
    for(int a=0;a<NT_SLOTS;a++){
        const FieldArea *fa=field_areas+a;
        if(fa->course==course&&strlen(fa->model)==len&&!strncmp(name,fa->model,len))return a;
    }
    return -1;
}

/* ------------------------------------------------------------------ saved state (statics) */
typedef struct {
    int area;          /* index into field_areas[], -1 = free */
    uint32_t block;    /* arena block (game address) holding the heap */
    uint32_t block_bytes; /* exact requested allocation extent, saved with the slot */
    uint32_t heap, res, model;
    int hidden;
    int house_story;    /* exact original asset verified before clipping */
} NtSlot;
static NtSlot g_slot[NT_SLOTS] = {[0 ... NT_SLOTS - 1] = {.area = -1}};
/* per area: the frame before which a failed load is not tried again */
static long g_retry_at[sizeof field_areas / sizeof *field_areas];
static int g_full_course=-1;
static int g_full_reported=-1;
/* Immutable, unrelocated terrain bytes survive native scene graph teardown.
 * The game-address arena and these offsets are both serialized by save states.
 * No raw host pointer is retained. No actor or simulation object is cached. */
/* The story proof travels with the immutable cached bytes, not the live mask. */
typedef struct {uint32_t data,size;int policy,kept,dropped,other,house_story;} NtAsset;
static NtAsset g_asset[NT_SLOTS];
static size_t g_asset_bytes;
static int g_area_slot[NT_SLOTS],g_native_covered[NT_SLOTS];
static unsigned char g_native_ready_frames[NT_SLOTS];
static uint32_t g_native_submit_owner[NT_SLOTS],g_native_previous_owner[NT_SLOTS];
/* A visibility bit is not evidence of actual mesh submission. Retain
 * low-detail fallback unless the matching resident tile queued all of
 * its elements in this submission pass. Store the exact model identity
 * so a freed or newly allocated slot cannot inherit coverage. */
static uint32_t g_resident_complete[NT_SLOTS];
static int g_nt_coverage_probe;
/* Ephemeral receipt from the existing post-004D033C callback. It is
 * consumed by the immediately following native/resident note. No queue
 * pointers or borrowed model state survive that call. */
static struct {uint32_t model;long frame;int pass,added;} g_nt_pair_receipt;
static int g_nt_light_course=-1,g_nt_light_id=-1;
static DvrTerrainLight g_nt_submit_light={-1,-1,-1,0};

static uint32_t g_low_models[256];
static unsigned g_low_count;
typedef struct {uint32_t start,size;} NtRange;
static NtRange g_ranges[NT_SLOTS];
static unsigned g_range_count;
/* Same lifetime as g_slot: changed only between complete game frames.
 * Render-side provenance tests are now binary searches, rather than
 * pointer-chasing all resident resources on each mesh draw. */
static void nt_rebuild_ranges(void){
    g_range_count=0;
    for(int i=0;i<NT_SLOTS;i++){
        uint32_t r=g_slot[i].res;
        if(g_slot[i].area<0||!r)continue;
        NtRange q={*(uint32_t *)(uintptr_t)(r+R_DATA),*(uint32_t *)(uintptr_t)(r+R_BUFSIZE)};
        if(!q.start||!q.size)continue;
        unsigned j=g_range_count++;
        while(j&&g_ranges[j-1].start>q.start){g_ranges[j]=g_ranges[j-1];j--;}
        g_ranges[j]=q;
    }
}

static int g_ownership_ready;
#define NT_ASSET_BUDGET (64u<<20)
/* Full course: retain every registered tile, including the active one.
 * A scene teardown can destroy the native model list, so release only
 * at an actual lifecycle boundary, never based on distance or gaze. */
int albw_neighbour_full_course_active(void){return g_full_course>=0;}


/* ------------------------------------------------------------------ render side */
/* render/h3d.c, every draw (GL thread): 1 when the draw's vertex data lies in a loaded
 * neighbour's BCH bytes (resource +0x14 data, +0x1C buffer size); it is then drawn behind. Pushing
 * the neighbours back in depth makes the game's own area win wherever both draw: its model
 * reaches a few units past its square, and a higher neighbour (the desert's plateau, y 5.5,
 * next to FieldLight24's trees, y 3.8) covered that strip. ALBW_NEIGHBOUR_DEPTH sets the units
 * (read in render/h3d.c: a cached setting must not live in a saved static here). Slots change
 * only at the frame end, between frames; a slot freed there reads as a stale range for at most
 * that moment (no access beyond the arena). */
int albw_neighbour_draw(uint32_t a){
    unsigned lo=0,hi=g_range_count;
    while(lo<hi){unsigned mid=lo+(hi-lo)/2;if(g_ranges[mid].start<=a)lo=mid+1;else hi=mid;}
    return lo&&a-g_ranges[lo-1].start<g_ranges[lo-1].size;
}

/* ------------------------------------------------------------------ helpers */
static int env_int(const char *name, int dflt) {
    const char *v = getenv(name);
    return v && *v ? atoi(v) : dflt;
}

/* Detailed periodic output is diagnostic only. Native coverage and
 * residency decisions still run; the explicit sweep-frame list below
 * remains authoritative for a requested visual/compatibility probe. */
static int nt_periodic_detail(void){
    return g_plat_frames%600==0&&env_int("ALBW_DVR_PERIODIC_DETAIL",0)>0;
}

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* Extract only exact verified raw scenery from an already parsed terrain
 * archive; implemented with the scenery resource selection policy. */
static void sc_cache_terrain_scarecrow(const FieldArea *a,const Sarc *s);
/* the BCH bytes of an area's terrain (malloc'd), NULL on failure */
static uint8_t *read_terrain(const FieldArea *a, size_t *size) {
    /* no "opened" flag here: statics of this file are saved with states, the romfs table is not
     * (native/assets is host side); romfs_open returns at once when the ROM is open */
    if (romfs_open(albw_rom_path()) != 0) return NULL;
    char path[96];
    snprintf(path, sizeof path, "Archive/%s.szs", a->archive);
    size_t zn = 0;
    uint8_t *z = romfs_read(path, &zn);
    if (!z) return NULL;
    size_t n = 0;
    uint8_t *arc = yaz0_decompress_alloc(z, zn, &n);
    free(z);
    if (!arc) return NULL;
    uint8_t *out = NULL;
    Sarc s;
    if (sarc_open(&s, arc, n) == 0) {
        snprintf(path, sizeof path, "World/MapActor/%s.bch", a->model);
        const SarcFile *f = sarc_find(&s, path);
        if (f && (out = malloc(f->size))) {
            memcpy(out, f->data, f->size);
            *size = f->size;
            sc_cache_terrain_scarecrow(a,&s);
        }
        sarc_close(&s);
    }
    free(arc);
    return out;
}

/* Cut a terrain model down to its area's square, in the private copy of its BCH bytes.
 * A terrain model reaches a few units past its square: the strip the game shows while it scrolls
 * to the neighbour (FieldLight25 +1.7, the desert FieldLight31 +6: its raised sand floor and
 * cliffs, which would cover the south of FieldLight24, an area it never scrolls to). Areas tile
 * the world exactly (field_areas.h), so with every neighbour cut to its square each place is
 * drawn by one neighbour only; the current area (the game's own model) keeps its strips.
 *
 * Decided per connected piece (triangles of one mesh joined by shared vertices):
 *  - small pieces (at most NT_PIECE_MAX units across: a tree, rock, fence, house) are kept or
 *    dropped WHOLE, by the centre of their box, so nothing standing on the edge is sliced;
 *  - large pieces (the ground sheets, the desert's plateau) are cut per triangle: a triangle stays
 *    when it overlaps the square at all (tri_overlaps_square), then every vertex of the piece
 *    past the square is moved onto its edge. The ground so ends exactly on the edge, a cliff
 *    wall that straddles it stands at the edge, and the neighbour on the other side does the
 *    same from its side: no gap, no overlap. (A first version kept a triangle by its centroid:
 *    where four areas meet, large triangles had their centroid outside the square of every
 *    model holding them and nobody drew that patch: the clear colour showed, and the desert's
 *    fan triangles ended in a slanted edge.) The texture of a moved triangle is squeezed by
 *    the few units it lost. Positions are written back in their own encoding, rounded inwards;
 *    skinned meshes are not moved.
 * A dropped triangle becomes degenerate (its three indices the same vertex: nothing is
 * rasterised), so the index lists, the culling boxes and every pointer of the file stay as they
 * are. The model is placed at the square's centre with no rotation (slot_load), so local x / z
 * are offsets from the centre. Triangle lists only (strips and fans would be kept whole).
 * native/assets/bch.c reads the file (a relocated copy; vertex and index data are not
 * relocated, so their offsets are those of `raw`). Returns the dropped triangles, -1 if the
 * file is not readable. */
#define NT_PIECE_MAX 8.0f
/* Does the triangle (x[i], z[i]) overlap the square |x| <= hx, |z| <= hz? Separating axes: the
 * square's two (the boxes), then each triangle edge's normal: the square is wholly on the far
 * side of the edge's line from the third vertex when its extent on the normal (+-r around 0)
 * stays past the line (d). */
static int tri_overlaps_square(const float *x, const float *z, float hx, float hz) {
    if (fmaxf(x[0], fmaxf(x[1], x[2])) < -hx || fminf(x[0], fminf(x[1], x[2])) > hx ||
        fmaxf(z[0], fmaxf(z[1], z[2])) < -hz || fminf(z[0], fminf(z[1], z[2])) > hz)
        return 0;
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3, k = (i + 2) % 3;
        float nx = z[j] - z[i], nz = x[i] - x[j];               /* normal of edge i-j */
        float d = nx * x[i] + nz * z[i], dk = nx * x[k] + nz * z[k];
        float r = fabsf(nx) * hx + fabsf(nz) * hz;
        if (dk >= d ? r < d : -r > d) return 0;                 /* third vertex on the > / < side */
    }
    return 1;
}
static uint32_t uf_find(uint32_t *p, uint32_t x) {
    while (p[x] != x) x = p[x] = p[p[x]];
    return x;
}
/* Tree ownership is geometric, not indexed connectivity. UV/hard-normal
 * seams deliberately duplicate vertices; merge them only in the temporary
 * union-find used for deciding which complete pieces belong to this tile.
 * Never modify vertex attributes or the indices of a retained triangle.
 * Scope this to the audited discrete tree materials, not ground sheets. */
typedef struct { int32_t x,y,z; uint32_t vertex; } NtTreeKey;
static int nt_tree_material(const BchModel *md,const BchMesh *m){
    if(m->material>=md->material_count)return 0;
    const char *s=md->materials[m->material].name;
    return s&&(strstr(s,"TreeLight")||strstr(s,"TreeDark")||
               strstr(s,"TreeApple")||strstr(s,"TreeStump"));
}
static int nt_tree_key_cmp(const void *ap,const void *bp){
    const NtTreeKey *a=ap,*b=bp;
    if(a->x!=b->x)return a->x<b->x?-1:1;
    if(a->y!=b->y)return a->y<b->y?-1:1;
    if(a->z!=b->z)return a->z<b->z?-1:1;
    return 0;
}
static int32_t nt_tree_quant(float x){
    double v=(double)x*10000.0;
    return (int32_t)(v+(v<0?-.5:.5));
}
static uint32_t nt_tree_index(const BchSubMesh *sm,uint32_t i){
    return sm->index_16bit?(uint32_t)(sm->indices[2*i]|sm->indices[2*i+1]<<8):sm->indices[i];
}
/* Return -1 before touching bytes on unsupported input or allocation failure.
 * All selected meshes in the corpus were validated as triangle lists with
 * unambiguous rigid bone assignments. Do not partially edit an unverified mesh. */
static int nt_clip_tree(uint8_t *raw,size_t n,const BchFile *bf,
                        const BchModel *md,const BchMesh *m,
                        const BchAttrib *pa,const float (*bone)[12],
                        const FieldArea *a,int *kept_out){
    uint32_t nv=m->vertex_count;
    uint32_t *par=malloc((size_t)nv*sizeof *par);
    int *owner=malloc((size_t)nv*sizeof *owner);
    NtTreeKey *keys=malloc((size_t)nv*sizeof *keys);
    float (*pos)[3]=malloc((size_t)nv*sizeof *pos);
    float (*box)[4]=malloc((size_t)nv*sizeof *box);
    int result=-1,kept=0,dropped=0;
    if(!nv||!par||!owner||!keys||!pos||!box)goto done;
    for(uint32_t i=0;i<nv;i++){
        par[i]=i;owner[i]=-2;
        box[i][0]=box[i][2]=1e30f;
        box[i][1]=box[i][3]=-1e30f;
    }
    for(int si=0;si<m->submesh_count;si++){
        const BchSubMesh *sm=&m->submeshes[si];
        if(sm->primitive!=0||sm->index_count%3||sm->skinning==1||sm->skinning>2)goto done;
        int bi=-1;
        if(sm->skinning==2){
            if(!sm->bone_count||sm->bones[0]>=md->bone_count)goto done;
            bi=sm->bones[0];
        }
        size_t off=(size_t)(sm->indices-bf->data);
        if(off>n||sm->index_count>(n-off)/(sm->index_16bit?2:1))goto done;
        for(uint32_t i=0;i<sm->index_count;i++){
            uint32_t v=nt_tree_index(sm,i);
            if(v>=nv||(owner[v]!=-2&&owner[v]!=bi))goto done;
            if(owner[v]==-2){
                float p[4];bch_vertex_attr(m,pa,v,p);
                for(int j=0;j<3;j++)p[j]+=m->position_offset[j];
                for(int j=0;j<3;j++){
                    pos[v][j]=bi<0?p[j]:bone[bi][4*j]*p[0]+bone[bi][4*j+1]*p[1]+bone[bi][4*j+2]*p[2]+bone[bi][4*j+3];
                    if(!isfinite(pos[v][j])||fabsf(pos[v][j])>100000.f)goto done;
                }
                owner[v]=bi;
            }
        }
        for(uint32_t i=0;i<sm->index_count;i+=3){
            uint32_t r=uf_find(par,nt_tree_index(sm,i));
            par[uf_find(par,nt_tree_index(sm,i+1))]=r;
            par[uf_find(par,nt_tree_index(sm,i+2))]=r;
        }
    }
    size_t nk=0;
    for(uint32_t i=0;i<nv;i++)if(owner[i]!=-2)
        keys[nk++]=(NtTreeKey){nt_tree_quant(pos[i][0]),nt_tree_quant(pos[i][1]),nt_tree_quant(pos[i][2]),i};
    qsort(keys,nk,sizeof *keys,nt_tree_key_cmp);
    uint32_t rep=0;
    for(size_t i=0;i<nk;i++){
        if(!i||nt_tree_key_cmp(&keys[i-1],&keys[i]))rep=keys[i].vertex;
        par[uf_find(par,keys[i].vertex)]=uf_find(par,rep);
    }
    for(uint32_t i=0;i<nv;i++)if(owner[i]!=-2){
        float *b=box[uf_find(par,i)];
        b[0]=fminf(b[0],pos[i][0]);b[1]=fmaxf(b[1],pos[i][0]);
        b[2]=fminf(b[2],pos[i][2]);b[3]=fmaxf(b[3],pos[i][2]);
    }
    /* Only discrete pieces: an unexpectedly connected large sheet is not
     * one of the audited tree shapes. Leave its bytes untouched. */
    for(uint32_t i=0;i<nv;i++)if(box[i][1]-box[i][0]>NT_PIECE_MAX||
                                box[i][3]-box[i][2]>NT_PIECE_MAX)goto done;
    for(int si=0;si<m->submesh_count;si++){
        const BchSubMesh *sm=&m->submeshes[si];
        uint8_t *ix=raw+(sm->indices-bf->data);
        for(uint32_t i=0;i<sm->index_count;i+=3){
            uint32_t v=nt_tree_index(sm,i);
            const float *b=box[uf_find(par,v)];
            float x=(b[0]+b[1])*.5f,z=(b[2]+b[3])*.5f;
            if(x>=-a->half_x&&x<=a->half_x&&z>=-a->half_z&&z<=a->half_z){kept++;continue;}
            for(uint32_t j=i+1;j<=i+2;j++){
                if(sm->index_16bit){ix[2*j]=(uint8_t)v;ix[2*j+1]=(uint8_t)(v>>8);}
                else ix[j]=(uint8_t)v;
            }
            dropped++;
        }
    }
    *kept_out=kept;result=dropped;
done:
    free(par);free(owner);free(keys);free(pos);free(box);
    return result;
}

/* FieldDark26's missing tree at the Dark18/27 corner. Both authored
 * sources put it outside their own square; the nominal tile has no matching
 * canonical tree. Dark27 supplies 360 faces, Dark18 supplies 18 additional
 * faces (182 overlaps omitted). Keep the original index bytes and attributes.
 * These ordinal ranges are repair metadata, not replacement geometry.
 * Restrict to exact audited BCH contents, and to the full-course renderer.
 * The native model's authored border strips still have draw precedence.
 * See DVR-TREE-COMPAT.md and tools/dvr_tree_orphan_audit.py. */
typedef struct { unsigned first,end; } NtOrphanRange;
static const NtOrphanRange nt_orphan_dark18[]={
    {4215,4216},{4217,4218},{4221,4225},{4899,4900},
    {4901,4902},{4904,4905},{4907,4908},{4909,4910},
    {4911,4912},{4954,4955},{4956,4958},{4961,4964}
};
static const NtOrphanRange nt_orphan_dark27[]={
    {33,281},{393,471},{676,707},{935,938}
};
typedef struct {
    const char *area,*model;
    size_t bytes;
    uint64_t fingerprint;
    unsigned mesh,faces;
    const NtOrphanRange *ranges;
    unsigned count;
} NtOrphanRule;
static const NtOrphanRule nt_orphan_rules[]={
    {"FieldDark18","fld_u_1B",1121796,UINT64_C(0x12504cc4295ce07f),16,18,
     nt_orphan_dark18,sizeof nt_orphan_dark18/sizeof *nt_orphan_dark18},
    {"FieldDark27","fld_u_2C",326872,UINT64_C(0xc5fe1a5a2c801e0c),3,360,
     nt_orphan_dark27,sizeof nt_orphan_dark27/sizeof *nt_orphan_dark27}
};
/* Isolated source components in tree-less owner tiles (Light/Dark 3/31).
 * The independent coverage scan excludes any nearby retained component
 * and any overlapping dropped component from another source area.
 * Original assets only, exact-content guards; no new vertices.
 * See tools/dvr_tree_gap_recovery.py. */
static const NtOrphanRange nt_gap_dark12[]={
    {126,174},{178,214},{1421,1469},{1477,1513},
    {3079,3127},{3176,3212},{4254,4302},{4350,4386}
};
static const NtOrphanRange nt_gap_dark24[]={
    {8365,8400},{8448,8453},{8527,8551},{8587,8591},
    {9197,9232},{9397,9421},{9700,10057},{10084,10140},
    {10155,10285},{10289,10301},{10309,10345},{10398,10689},
    {10798,10811},{10815,10873},{11744,11792},{11838,11874},
    {12690,12738},{12784,12820}
};
static const NtOrphanRange nt_gap_dark32[]={
    {710,734},{808,828},{922,946},{948,972},
    {1060,1100},{1107,1119},{1135,1147},{1156,1192}
};
static const NtOrphanRange nt_gap_light11[]={
    {93,129}
};
static const NtOrphanRange nt_gap_light24[]={
    {9000,9014},{9261,9266},{9283,9291},{9426,9506},
    {9641,9813},{9826,9871},{9880,9882}
};
static const NtOrphanRange nt_gap_light32[]={
    {589,652}
};
static const NtOrphanRule nt_gap_rules[]={
    {"FieldDark12","fld_u_14",691540,UINT64_C(0xf630831c0d419da),12,336,
     nt_gap_dark12,sizeof nt_gap_dark12/sizeof *nt_gap_dark12},
    {"FieldDark24","fld_u_29",700656,UINT64_C(0x3fa40c4c7b5fbd06),0,1248,
     nt_gap_dark24,sizeof nt_gap_dark24/sizeof *nt_gap_dark24},
    {"FieldDark32","fld_u_32",383180,UINT64_C(0x22407b69542928be),5,192,
     nt_gap_dark32,sizeof nt_gap_dark32/sizeof *nt_gap_dark32},
    {"FieldLight11","fld_o_13",442200,UINT64_C(0x2839328ed5bb949f),8,36,
     nt_gap_light11,sizeof nt_gap_light11/sizeof *nt_gap_light11},
    {"FieldLight24","fld_o_29",533708,UINT64_C(0xb0e1c07b280b4014),6,326,
     nt_gap_light24,sizeof nt_gap_light24/sizeof *nt_gap_light24},
    {"FieldLight32","fld_o_32",237492,UINT64_C(0xe8f2665e48c31cb6),6,63,
     nt_gap_light32,sizeof nt_gap_light32/sizeof *nt_gap_light32}
};
/* Source-only components around the reported Kakariko/fortune-pool sites.
 * Unlike the earlier isolated-gap table, nearby components in the SAME
 * source are allowed to overlap: that coexistence is authored. Every other
 * canonical source (including its dropped components) has no overlapping
 * bounds within .25 world units. Restore only these exact original faces.
 * See tools/dvr_tree_source_only_recovery.py. */
static const NtOrphanRange nt_source_only_light9[]={{8092,8104},{12327,12363}};
static const NtOrphanRange nt_source_only_light16[]={
    {14673,14845},{15132,15168},{15500,15796},{15814,15823},{15855,15871},{20320,20332}};
static const NtOrphanRange nt_source_only_light23[]={
    {1148,1180},{1369,1401},{1436,1472},{1476,1480},{1887,1891},{2476,2478},
    {2644,2680},{2682,2692},{3750,3782},{3791,3803},{3920,3924},{4586,4595},{5206,5209}};
static const NtOrphanRule nt_source_only_rules[]={
    {"FieldLight9","fld_o_11",718364,UINT64_C(0x1012fe837929da5a),0,48,nt_source_only_light9,sizeof nt_source_only_light9/sizeof *nt_source_only_light9},
    {"FieldLight16","fld_o_18",1886968,UINT64_C(0x5e4d3ec60f12a291),13,541,nt_source_only_light16,sizeof nt_source_only_light16/sizeof *nt_source_only_light16},
    {"FieldLight23","fld_o_28",241608,UINT64_C(0xd1f6ae382280c801),0,216,nt_source_only_light23,sizeof nt_source_only_light23/sizeof *nt_source_only_light23},
};
/* The complete upper layers of two authored boundary trees are in Light9,
 * but their centres sit 0.0367 units across the nominal Light10 boundary.
 * Their lower/middle layers survive the ordinary cut. Intact translated
 * source templates and exact subsets in Light9's own low LOD establish their
 * source; no other canonical or adjacent Light10 low surface replaces them.
 * Keep the independent source-only rules and controls unchanged. */
static const NtOrphanRange nt_crown_light9[]={{10937,11046},{11895,11910},{12076,12176}};
static const NtOrphanRule nt_crown_rules[]={
    {"FieldLight9","fld_o_11",718364,UINT64_C(0x1012fe837929da5a),0,224,nt_crown_light9,sizeof nt_crown_light9/sizeof *nt_crown_light9},
};
/* FNV-1a over the original, unrelocated asset. Not a security checksum;
 * a version/content guard to avoid applying ordinals to a different mesh. */
static const NtOrphanRule *nt_find_recovery_rule(const uint8_t *raw,size_t n,const FieldArea *a,
                                                const NtOrphanRule *rules,unsigned count){
    for(unsigned i=0;i<count;i++){
        const NtOrphanRule *r=&rules[i];
        if(n!=r->bytes||strcmp(a->archive,r->area)||strcmp(a->model,r->model))continue;
        uint64_t h=UINT64_C(14695981039346656037);
        for(size_t j=0;j<n;j++)h=(h^raw[j])*UINT64_C(1099511628211);
        return h==r->fingerprint?r:NULL;
    }
    return NULL;
}
static const NtOrphanRule *nt_orphan_rule(const uint8_t *raw,size_t n,const FieldArea *a){
    return nt_find_recovery_rule(raw,n,a,nt_orphan_rules,sizeof nt_orphan_rules/sizeof *nt_orphan_rules);
}
static const NtOrphanRule *nt_gap_rule(const uint8_t *raw,size_t n,const FieldArea *a){
    return nt_find_recovery_rule(raw,n,a,nt_gap_rules,sizeof nt_gap_rules/sizeof *nt_gap_rules);
}
/* First validate every selected face against the completed tree cut.
 * Only then restore the exact original index triplets. On any discrepancy
 * leave the ordinary cut intact, never a partially applied correction. */
static int nt_restore_orphan(uint8_t *raw,size_t n,const BchFile *bf,
                            const BchMesh *m,const NtOrphanRule *r){
    for(int pass=0;pass<2;pass++){
        unsigned ri=0,ordinal=0,restored=0;
        for(int si=0;si<m->submesh_count;si++){
            const BchSubMesh *sm=&m->submeshes[si];
            size_t width=sm->index_16bit?2:1,off=(size_t)(sm->indices-bf->data);
            if(sm->primitive!=0||sm->skinning!=0||sm->index_count%3||
               off>n||sm->index_count>(n-off)/width)return 0;
            for(uint32_t i=0;i<sm->index_count;i+=3,ordinal++){
                while(ri<r->count&&ordinal>=r->ranges[ri].end)ri++;
                if(ri>=r->count||ordinal<r->ranges[ri].first)continue;
                const uint8_t *src=sm->indices+(size_t)i*width;
                uint8_t *dst=raw+off+(size_t)i*width;
                if(!pass){
                    /* Existing cut must have repeated the first index. */
                    if(memcmp(dst,src,width)||memcmp(dst,dst+width,width)||
                       memcmp(dst,dst+2*width,width)||
                       !memcmp(src,src+width,width)||!memcmp(src,src+2*width,width)||
                       !memcmp(src+width,src+2*width,width))return 0;
                }else memcpy(dst,src,3*width);
                restored++;
            }
        }
        if(restored!=r->faces)return 0;
    }
    return (int)r->faces;
}

static int clip_to_square(uint8_t *raw, size_t n, const FieldArea *a, int *kept_out, int *other_out) {
    const NtOrphanRule *orphan=g_full_course>=0&&!env_int("ALBW_DVR_TREE_ORPHAN_LEGACY",0)?
                               nt_orphan_rule(raw,n,a):NULL;
    const NtOrphanRule *gap=g_full_course>=0&&!env_int("ALBW_DVR_TREE_GAP_LEGACY",0)?
                            nt_gap_rule(raw,n,a):NULL;
    const NtOrphanRule *source_only=g_full_course>=0&&!env_int("ALBW_DVR_TREE_SOURCE_ONLY_LEGACY",0)?
        nt_find_recovery_rule(raw,n,a,nt_source_only_rules,sizeof nt_source_only_rules/sizeof *nt_source_only_rules):NULL;
    const NtOrphanRule *crown=g_full_course>=0&&!env_int("ALBW_DVR_TREE_CROWN_LEGACY",0)?
        nt_find_recovery_rule(raw,n,a,nt_crown_rules,sizeof nt_crown_rules/sizeof *nt_crown_rules):NULL;
    BchFile bf;
    memset(&bf, 0, sizeof bf);
    if (bch_load(&bf, raw, n) != 0) {
        fprintf(stderr, "neighbours: %s: %s\n", a->model, bf.error);
        bch_free(&bf);
        return -1;
    }
    int dropped = 0, kept = 0, other = 0;
    for (int mi = 0; mi < bf.model_count; mi++) {
        const BchModel *md = &bf.models[mi];
        float (*bone)[12] = calloc((size_t)md->bone_count + 1, sizeof *bone);
        if (!bone) break;
        bch_bone_world(md, bone);
        for (int k = 0; k < md->mesh_count; k++) {
            const BchMesh *m = &md->meshes[k];
            const BchAttrib *pa = bch_mesh_attr(m, BCH_ATTR_POSITION);
            uint32_t nv = m->vertex_count;
            if (!pa || !nv) continue;
            if (nt_tree_material(md,m)) {
                const char *legacy=getenv("ALBW_DVR_TREE_LEGACY");
                if(!legacy||strcmp(legacy,"1")){
                    int kkeep=0,cut=nt_clip_tree(raw,n,&bf,md,m,pa,bone,a,&kkeep);
                    if(cut>=0){
                        dropped+=cut;kept+=kkeep;
                        fprintf(stderr,"DVR_TREE_OWNERSHIP: area=%s model=%s mesh=%d material=%s kept=%d dropped=%d\n",
                            a->archive,md->name,k,md->materials[m->material].name,kkeep,cut);
                        if(orphan&&(unsigned)k==orphan->mesh&&!strcmp(md->name,orphan->model)&&
                           !strcmp(md->materials[m->material].name,"m_u_TreeDark")){
                            int restored=nt_restore_orphan(raw,n,&bf,m,orphan);
                            dropped-=restored;kept+=restored;
                            fprintf(stderr,"DVR_TREE_ORPHAN_RESTORE: area=%s model=%s mesh=%d restored=%d expected=%u\n",
                                    a->archive,md->name,k,restored,orphan->faces);
                        }
                        if(gap&&(unsigned)k==gap->mesh&&!strcmp(md->name,gap->model)&&
                           !strcmp(md->materials[m->material].name,a->course?"m_u_TreeDark":"m_o_TreeLight")){
                            int restored=nt_restore_orphan(raw,n,&bf,m,gap);
                            dropped-=restored;kept+=restored;
                            fprintf(stderr,"DVR_TREE_GAP_RESTORE: area=%s model=%s mesh=%d restored=%d expected=%u\n",
                                    a->archive,md->name,k,restored,gap->faces);
                        }
                        if(source_only&&(unsigned)k==source_only->mesh&&!strcmp(md->name,source_only->model)&&
                           !strcmp(md->materials[m->material].name,"m_o_TreeLight")){
                            int restored=nt_restore_orphan(raw,n,&bf,m,source_only);
                            dropped-=restored;kept+=restored;
                            fprintf(stderr,"DVR_TREE_SOURCE_ONLY_RESTORE: area=%s model=%s mesh=%d restored=%d expected=%u\n",
                                    a->archive,md->name,k,restored,source_only->faces);
                        }
                        if(crown&&(unsigned)k==crown->mesh&&!strcmp(md->name,crown->model)&&
                           !strcmp(md->materials[m->material].name,"m_o_TreeLight")){
                            int restored=nt_restore_orphan(raw,n,&bf,m,crown);
                            dropped-=restored;kept+=restored;
                            fprintf(stderr,"DVR_TREE_CROWN_RESTORE: area=%s model=%s mesh=%d restored=%d expected=%u\n",
                                    a->archive,md->name,k,restored,crown->faces);
                        }
                    }else{
                        /* Fail closed to intact original geometry, not fragmented trees. */
                        fprintf(stderr,"DVR_TREE_OWNERSHIP: area=%s model=%s mesh=%d unsupported; kept intact\n",a->archive,md->name,k);
                        for(int si=0;si<m->submesh_count;si++){
                            if(m->submeshes[si].primitive==0)kept+=m->submeshes[si].index_count/3;
                            else other++;
                        }
                    }
                    continue;
                }
            }
            /* model-space x / z of every vertex (rigid sub-meshes: through their bone) */
            float *vx = malloc(nv * sizeof *vx), *vz = malloc(nv * sizeof *vz);
            uint32_t *par = malloc(nv * sizeof *par);
            float *bx0 = malloc(nv * 4 * sizeof *bx0);
            if (!vx || !vz || !par || !bx0) { free(vx); free(vz); free(par); free(bx0); continue; }
            int skinned = 0;
            for (uint32_t i = 0; i < nv; i++) {
                float p[4];
                bch_vertex_attr(m, pa, i, p);
                vx[i] = p[0] + m->position_offset[0];
                vz[i] = p[2] + m->position_offset[2];
                par[i] = i;
            }
            for (int si = 0; si < m->submesh_count; si++) {
                const BchSubMesh *sm = &m->submeshes[si];
                skinned |= sm->skinning != 0;
                if (sm->skinning == 2 && sm->bone_count && sm->bones[0] < md->bone_count) {
                    /* rigid: these vertices are in the bone's space (a vertex is used by one
                     * sub-mesh's bone in practice) */
                    const uint8_t *ix = raw + (sm->indices - bf.data);
                    const float *w = bone[sm->bones[0]];
                    for (uint32_t e = 0; e < sm->index_count; e++) {
                        uint32_t v = sm->index_16bit ? (uint32_t)(ix[2 * e] | ix[2 * e + 1] << 8) : ix[e];
                        if (v >= nv) continue;
                        float p[4];
                        bch_vertex_attr(m, pa, v, p);
                        for (int q = 0; q < 3; q++) p[q] += m->position_offset[q];
                        vx[v] = w[0] * p[0] + w[1] * p[1] + w[2] * p[2] + w[3];
                        vz[v] = w[8] * p[0] + w[9] * p[1] + w[10] * p[2] + w[11];
                    }
                }
            }
            /* connected pieces: union the three vertices of every triangle */
            for (int si = 0; si < m->submesh_count; si++) {
                const BchSubMesh *sm = &m->submeshes[si];
                if (sm->primitive != 0) continue;
                const uint8_t *ix = raw + (sm->indices - bf.data);
                for (uint32_t t = 0; t + 2 < sm->index_count; t += 3) {
                    uint32_t v[3];
                    for (int c = 0; c < 3; c++) {
                        uint32_t e = t + (uint32_t)c;
                        v[c] = sm->index_16bit ? (uint32_t)(ix[2 * e] | ix[2 * e + 1] << 8) : ix[e];
                        if (v[c] >= nv) v[c] = 0;
                    }
                    uint32_t r0 = uf_find(par, v[0]), r1 = uf_find(par, v[1]), r2 = uf_find(par, v[2]);
                    par[r1] = r0;
                    par[uf_find(par, r2)] = r0;
                }
            }
            /* each piece's x / z box, at its root: min x, max x, min z, max z */
            for (uint32_t i = 0; i < nv; i++) {
                bx0[4 * i] = bx0[4 * i + 2] = 1e30f;
                bx0[4 * i + 1] = bx0[4 * i + 3] = -1e30f;
            }
            for (uint32_t i = 0; i < nv; i++) {
                float *b = bx0 + 4 * uf_find(par, i);
                if (vx[i] < b[0]) b[0] = vx[i];
                if (vx[i] > b[1]) b[1] = vx[i];
                if (vz[i] < b[2]) b[2] = vz[i];
                if (vz[i] > b[3]) b[3] = vz[i];
            }
            uint8_t *big = calloc(nv, 1);   /* vertex of a large piece (cut per triangle) */
            for (int si = 0; big && si < m->submesh_count; si++) {
                const BchSubMesh *sm = &m->submeshes[si];
                if (sm->primitive != 0) { other++; continue; }   /* not a triangle list */
                uint8_t *ix = raw + (sm->indices - bf.data);
                for (uint32_t t = 0; t + 2 < sm->index_count; t += 3) {
                    uint32_t v[3];
                    for (int c = 0; c < 3; c++) {
                        uint32_t e = t + (uint32_t)c;
                        v[c] = sm->index_16bit ? (uint32_t)(ix[2 * e] | ix[2 * e + 1] << 8) : ix[e];
                        if (v[c] >= nv) v[c] = 0;
                    }
                    const float *b = bx0 + 4 * uf_find(par, v[0]);
                    float cx, cz;
                    if (b[1] - b[0] <= NT_PIECE_MAX && b[3] - b[2] <= NT_PIECE_MAX) {
                        cx = (b[0] + b[1]) / 2;                    /* small piece: as a whole */
                        cz = (b[2] + b[3]) / 2;
                    } else {                                       /* ground sheet: per triangle */
                        const float tx[3] = {vx[v[0]], vx[v[1]], vx[v[2]]}, tz[3] = {vz[v[0]], vz[v[1]], vz[v[2]]};
                        big[v[0]] = big[v[1]] = big[v[2]] = 1;
                        cx = cz = tri_overlaps_square(tx, tz, a->half_x, a->half_z) ? 0 : 1e30f;
                    }
                    if (cx >= -a->half_x && cx <= a->half_x && cz >= -a->half_z && cz <= a->half_z) {
                        kept++;
                        continue;
                    }
                    for (int c = 1; c < 3; c++) {   /* degenerate: all three = the first vertex */
                        uint32_t e = t + (uint32_t)c;
                        if (sm->index_16bit) { ix[2 * e] = (uint8_t)v[0]; ix[2 * e + 1] = (uint8_t)(v[0] >> 8); }
                        else ix[e] = (uint8_t)v[0];
                    }
                    dropped++;
                }
            }
            /* ground sheets: vertices past the square onto its edge */
            if (big && !pa->fixed && !skinned && m->vertices && pa->scale != 0) {
                uint8_t *vb = raw + (m->vertices - bf.data);
                for (uint32_t i = 0; i < nv; i++) {
                    if (!big[i]) continue;
                    float p[4];
                    bch_vertex_attr(m, pa, i, p);
                    const float lim[3] = {a->half_x, 0, a->half_z};
                    for (int c = 0; c < 3 && c < pa->components; c += 2) {
                        float w = p[c] + m->position_offset[c];
                        if (w >= -lim[c] && w <= lim[c]) continue;
                        float edge = (w > 0 ? lim[c] : -lim[c]) - m->position_offset[c];
                        float r = edge / pa->scale;
                        r = w > 0 ? floorf(r) : ceilf(r);          /* integer encodings: inside */
                        uint8_t *q = vb + (size_t)i * m->stride + pa->offset;
                        switch (pa->type) {
                        case BCH_TYPE_S8: ((int8_t *)q)[c] = (int8_t)r; break;
                        case BCH_TYPE_U8: q[c] = (uint8_t)r; break;
                        case BCH_TYPE_S16: { int16_t v16 = (int16_t)r; memcpy(q + 2 * c, &v16, 2); break; }
                        default: { float f = edge / pa->scale; memcpy(q + 4 * c, &f, 4); break; }
                        }
                    }
                }
            }
            free(big); free(vx); free(vz); free(par); free(bx0);
        }
        free(bone);
    }
    bch_free(&bf);
    *kept_out = kept;
    *other_out = other;
    return dropped;
}

static void *heap_mgr(void) { return GPTR_TO(void, data_00715210[0]); }

/* the game's own terrain model at an area's centre? (its scene model list) */
static const char *nt_model_name(char *m){
    char *r=RP(m,0x50);
    char *mr=r?RP(r,8):NULL;
    return mr?RP(mr,0x84):NULL;
}
static int nt_same_centre(char *m,const FieldArea *a){
    float x=RF(m,M_WORLD+0x0C,float),z=RF(m,M_WORLD+0x2C,float);
    return fabsf(x-a->x)<SAME_CENTRE&&fabsf(z-a->z)<SAME_CENTRE;
}
/* Read the actual table selected by 004CE804, rather than assuming the
 * environment index proves its materials were rebound. */
static void nt_visual_model(const char *phase,const char *name,char *m,int added,int rejected,int covered){
    char *table=RP(m,0x20),*materials=table?RP(table,0):NULL;
    int count=table?RF(table,4,int32_t):0;
    uint32_t hash=2166136261u;
    unsigned first=0,last=0;
    if(materials&&count>0&&count<=4096){
        for(int i=0;i<count;i++){
            unsigned light=RF(materials+i*0x154,0x20,uint16_t);
            if(!i)first=light;
            last=light;
            hash=(hash^light)*16777619u;
        }
    }else count=-1;
    fprintf(stderr,"DVR_WORLD_VISUAL_MODEL: f=%ld phase=%s name=%s model=%08x owner=%08x enabled=%u flags=%08x passes=%02x base=%g alpha=%g env=%d tracked=%d table=%08x materials=%d light_first=%u light_last=%u light_hash=%08x added=%d rejected=%d covered=%d\n",
        g_plat_frames,phase,name,GPTR_OF(m),RF(m,0x54,uint32_t),(unsigned)RF(m,0x30,uint8_t),RF(m,M_FLAGS,uint32_t),(unsigned)RF(m,0x168,uint8_t),
        (double)RF(m,0x158,float),(double)RF(m,0x154,float),RF(m,0x15c,int32_t),g_nt_light_id,GPTR_OF(table),count,first,last,hash,added,rejected,covered);
}
/* Called under the existing render submission lock, immediately after
 * 004D033C; sb+1870/74/78 is the exact queue used by 0012F880. All pointers
 * are live only during this callback. Never call an eligibility vfunc again. */
/* Only dereference committed game regions for the optional player probe.
 * No fallback pointer cast: a missing mapping is an unknown observation. */
static const uint8_t *nt_trace_guest(uint32_t va,size_t bytes){
    extern int albw_mem_ss_region(int,uint8_t **,uint32_t *) __attribute__((weak));
    if(!va||!albw_mem_ss_region)return NULL;
    for(int i=0;i<2;i++){
        uint8_t *base=NULL;uint32_t committed=0;
        if(albw_mem_ss_region(i,&base,&committed)!=0||!base)continue;
        uint64_t start=(uintptr_t)base;
        if(va>=start&&(uint64_t)va-start<=committed&&bytes<=committed-((uint64_t)va-start))
            return base+((uint64_t)va-start);
    }
    return NULL;
}

/* The original paired constructor allocates the elements from the current
 * heap, and slot_load supplies that same private heap to the model factory
 * and resource. Resident models are in PMEM_ARENA, not either of the two
 * game-memory regions. Restrict every borrowed read to this exact live
 * slot allocation; neither another slot nor ordinary guest memory can
 * supply a resident descriptor or reciprocal element. No arena-wide scan. */
static const uint8_t *nt_pair_read(const void *context,uint32_t va,size_t bytes){
    const NtSlot *s=context;
    if(!s)return nt_trace_guest(va,bytes);
    if(s->area<0||s->area>=NT_SLOTS||!s->model||!s->block||!s->block_bytes||va<s->block||
       (uint64_t)s->block+s->block_bytes>UINT64_C(0x100000000))return NULL;
    uint32_t off=va-s->block;
    if(off>=s->block_bytes||bytes>s->block_bytes-off)return NULL;
    return GPTR_TO(const uint8_t,va);
}

static void nt_refresh_house_story(NtSlot *s){
    if(!s->house_story||g_full_course!=0)return;
    extern char data_0070B728[];
    uint32_t manager=0;memcpy(&manager,data_0070B728,4);
    const uint8_t *p=nt_trace_guest(manager,0x48+DVR_HOUSE_EVENT_BIT/8+1);
    /* The original category4 route returns false for a null manager.
     * A non-null but unobservable bank is unknown, not a false receipt. */
    int event=p?!!(p[0x48+DVR_HOUSE_EVENT_BIT/8]&(1u<<(DVR_HOUSE_EVENT_BIT%8))):manager?-1:0;
    size_t bytes=(DVR_HOUSE_TERRAIN_BYTES*2+0x100000+0xffff)&~(size_t)0xffff;
    int changed=dvr_house_story_apply(s->block,bytes,s->model,event);
    if(changed||dvr_visual_trace_frame(g_plat_frames))
        fprintf(stderr,"DVR_HOUSE_TERRAIN_STORY: f=%ld model=%08x event221=%d changed=%d\n",
            g_plat_frames,s->model,event,changed);
}
/* Independent identity at frame entry. A missing per-model submission
 * cannot distinguish a culled player from a model absent in TaskRender's
 * registration list without these live player slots. Player's dedicated
 * +600 controller has models at +10/+14; +4c is the model's
 * TaskRender registration node. Report unknown mappings explicitly. */
static void nt_visual_player_frame(void){
    extern char data_0070FB60[];
    uint32_t root=0,player=0,handle=0;
    memcpy(&root,data_0070FB60,4);
    const uint8_t *rp=nt_trace_guest(root,0x14);
    if(rp)memcpy(&player,rp+0x10,4);
    const uint8_t *ap=nt_trace_guest(player,0x604);
    if(ap)memcpy(&handle,ap+0x2cc,4);
    DvrTerrainPlayerModels models=dvr_terrain_player_models(ap,nt_trace_guest);
    fprintf(stderr,"DVR_WORLD_VISUAL_PLAYER_FRAME: f=%ld data=%08x data_valid=%d actor=%08x actor_valid=%d handle=%08x controller=%08x controller_valid=%d primary=%08x secondary=%08x\n",
        g_plat_frames,root,rp!=NULL,player,ap!=NULL,handle,models.controller,models.valid,models.models[0],models.models[1]);
    if(!ap)return;
    for(int slot=0;slot<2;slot++){
        uint32_t model=models.models[slot],owner=0,pair[2]={0},node=0,node_model=0,flags=0;
        unsigned enabled=0,passes=0,dead=0;
        const uint8_t *mp=nt_trace_guest(model,0x16c),*op=NULL,*np=NULL;
        if(mp){
            memcpy(&owner,mp+0x54,4);memcpy(&node,mp+0x4c,4);memcpy(&flags,mp+0x164,4);
            enabled=mp[0x30];passes=mp[0x168];
            op=nt_trace_guest(owner,sizeof pair);np=nt_trace_guest(node,5);
            if(op)memcpy(pair,op,sizeof pair);
            if(np){memcpy(&node_model,np,4);dead=np[4];}
        }
        int owner_match=op&&handle&&dvr_terrain_player_owner(player,handle,pair[0],pair[1]);
        int registered=!mp?-1:!node?0:!np?-1:node_model==model&&!dead;
        fprintf(stderr,"DVR_WORLD_VISUAL_PLAYER_SLOT: f=%ld slot=%d model=%08x model_valid=%d owner=%08x owner_valid=%d pair0=%08x pair1=%08x handle_match=%d node=%08x node_valid=%d node_model=%08x dead=%u registered=%d enabled=%u flags=%08x previous_passes=%02x\n",
            g_plat_frames,slot,model,mp!=NULL,owner,op!=NULL,pair[0],pair[1],owner_match,
            node,np!=NULL,node_model,dead,registered,enabled,flags,passes);
    }
}
static inline const char *nt_pair_failure(uint32_t model,const void *sb,int before,int pass,const DvrTerrainSubmitDecision *decision,int *descriptor){
    if(descriptor)*descriptor=-1;
    if(g_full_course<0||!model||!sb||!decision||!decision->native_ok||decision->optical_rejected)return "submit_decision";
    if((pass==0&&decision->resident>=0)||(pass==1&&decision->resident<=0)||
       (pass!=0&&pass!=1))return "submit_pass";
    char *m=GPTR_TO(char,model);
    uint32_t flags=RF(m,M_FLAGS,uint32_t);
    if(!(flags&M_FLAG_LISTDRAW)||(flags&M_FLAG_HIDDEN)||
       (flags&M_FLAG_MAPFIELD)!=M_FLAG_MAPFIELD||!(flags&0x20000000u)||
       !RF(m,0x30,uint8_t)||!RF(m,0x168,uint8_t))return "model_flags";
    int after=RF(sb,0x1870,int32_t),cap=RF(sb,0x1874,int32_t);
    if(before<0||after<=before||after>=cap||cap>4096)return "queue_bounds";
    int added=after-before;
    if(added>DVR_TERRAIN_PAIR_MAX||added!=RF(m,0x5c,int32_t)||added!=RF(m,0x68,int32_t))return "submit_count";
    const NtSlot *slot=NULL;
    int area;
    if(pass==1){
        /* The callback's model is live under the submission lock. Establish
         * the exact slot before following any resident resource pointers. */
        int si;
        for(si=0;si<NT_SLOTS;si++)if(g_slot[si].area>=0&&g_slot[si].model==model)break;
        if(si==NT_SLOTS)return "terrain_slot_owner";
        slot=g_slot+si;area=slot->area;
        if(area>=NT_SLOTS||g_area_slot[area]!=si||field_areas[area].course!=g_full_course)
            return "terrain_slot_owner";
        const uint8_t *owned=nt_pair_read(slot,model,0x16c);
        if(!owned)return "model_read";
        const uint8_t *r=nt_pair_read(slot,dvr_terrain_word(owned,0x50),0xc);
        const uint8_t *h=r?nt_pair_read(slot,dvr_terrain_word(r,8),0x8c):NULL;
        if(!h)return "resource_header_read";
        const char *expected=field_areas[area].model;
        size_t bytes=strlen(expected)+1;
        const uint8_t *name=nt_pair_read(slot,dvr_terrain_word(h,0x84),bytes);
        if(!name||memcmp(name,expected,bytes))return "terrain_name";
    }else{
        const char *name=nt_model_name(m);
        if(!name||strncmp(name,"fld_",4))return "terrain_name";
        area=nt_area_lookup(g_full_course,name,strlen(name));
        if(area<0)return "terrain_origin";
        int si=g_area_slot[area];
        if(si>=NT_SLOTS)return "terrain_slot_range";
        if(si>=0&&g_slot[si].model==model)return "terrain_slot_owner";
    }
    if(!nt_same_centre(m,field_areas+area))return "terrain_origin";
    const uint32_t *queue=GPTR_TO(uint32_t,RF(sb,0x1878,uint32_t));
    if(!queue)return "queue_read";
    /* These are the same relocated vtable literals read by 00330D98
     * and 002C3B70. Never compare a build-specific numeric address. */
    extern uint32_t DAT_00330f48,DAT_002c3d74;
    return dvr_terrain_paired_failure(model,DAT_00330f48,DAT_002c3d74,queue+before,added,
                                      nt_pair_read,slot,descriptor);
}
static inline int nt_pair_complete(uint32_t model,const void *sb,int before,int pass,const DvrTerrainSubmitDecision *decision){
    return !nt_pair_failure(model,sb,before,pass,decision,NULL);
}

static int nt_consume_pair(uint32_t model,int pass,int added){
    int complete=model&&g_nt_pair_receipt.model==model&&g_nt_pair_receipt.frame==g_plat_frames&&
                 g_nt_pair_receipt.pass==pass&&g_nt_pair_receipt.added==added;
    g_nt_pair_receipt.model=0;
    return complete;
}

void albw_neighbour_trace_draw_submission(uint32_t model,const void *sb,int before,int pass,const DvrTerrainSubmitDecision *decision){
    g_nt_pair_receipt.model=0;
    if(nt_pair_complete(model,sb,before,pass,decision)){
        g_nt_pair_receipt.model=model;g_nt_pair_receipt.frame=g_plat_frames;
        g_nt_pair_receipt.pass=pass;g_nt_pair_receipt.added=RF(sb,0x1870,int32_t)-before;
    }
    if(!dvr_visual_trace_frame(g_plat_frames)||!model||!sb||!decision)return;
    char *m=GPTR_TO(char,model);
    const char *name=nt_model_name(m);
    extern char data_0070FB60[];
    uint32_t player_data=0,player=0,handle=0,pair[2]={0};
    memcpy(&player_data,data_0070FB60,4);
    const uint8_t *root=nt_trace_guest(player_data,0x14);
    if(root)memcpy(&player,root+0x10,4);
    const uint8_t *actor=nt_trace_guest(player,0x2d0);
    uint32_t owner=RF(m,0x54,uint32_t);
    const uint8_t *owner_pair=nt_trace_guest(owner,sizeof pair);
    if(actor)memcpy(&handle,actor+0x2cc,4);
    if(owner_pair)memcpy(pair,owner_pair,sizeof pair);
    int player_match=actor&&owner_pair&&dvr_terrain_player_owner(player,handle,pair[0],pair[1]);
    if(player_match)fprintf(stderr,"DVR_WORLD_VISUAL_PLAYER: f=%ld data=%08x actor=%08x handle=%08x owner=%08x pair0=%08x pair1=%08x model=%08x name=%s native_ok=%d native_flags=%08x native_passes=%02x optical_flags=%08x optical_passes=%02x optical_rejected=%d added=%d resident=%d pass=%d\n",
        g_plat_frames,player_data,player,handle,owner,pair[0],pair[1],model,name?name:"-",
        decision->native_ok,decision->native_flags,decision->native_passes,decision->optical_flags,decision->optical_passes,
        decision->optical_rejected,RF(sb,0x1870,int32_t)-before,decision->resident,pass);
    if(!player_match&&(!name||strncmp(name,"fld_",4)))return;
    int n=RF(m,0x5c,int32_t),s=RF(m,0x68,int32_t);
    int after=RF(sb,0x1870,int32_t),cap=RF(sb,0x1874,int32_t);
    if(name&&!strncmp(name,"fld_",4)){
        int descriptor=-1;
        const char *failure=nt_pair_failure(model,sb,before,pass,decision,&descriptor);
        fprintf(stderr,"DVR_WORLD_PAIR_CHECK: f=%ld name=%s model=%08x pass=%d added=%d primary=%d secondary=%d reason=%s descriptor=%d\n",
                g_plat_frames,name,model,pass,after-before,n,s,failure?failure:"complete",descriptor);
    }
    const uint32_t *p=GPTR_TO(uint32_t,RF(m,0x64,uint32_t));
    const uint32_t *secondary=GPTR_TO(uint32_t,RF(m,0x70,uint32_t));
    const uint32_t *queue=GPTR_TO(uint32_t,RF(sb,0x1878,uint32_t));
    DvrTerrainDrawTrace t;
    if(!queue||before<0||after<before||after>cap||cap>4096||
       !dvr_terrain_trace_classify(&t,p,n,secondary,s,queue+before,after-before)){
        fprintf(stderr,"DVR_WORLD_VISUAL_QUEUE_INVALID: f=%ld model=%08x pass=%d before=%d after=%d cap=%d primary=%d secondary=%d\n",
            g_plat_frames,model,pass,before,after,cap,n,s);
        return;
    }
    fprintf(stderr,"DVR_WORLD_VISUAL_QUEUE: f=%ld name=%s model=%08x pass=%d before=%d after=%d cap=%d primary=%d secondary=%d primary_only=%d secondary_only=%d shared=%d unknown=%d duplicate=%d primary_missing=%d secondary_missing=%d saturated=%d\n",
        g_plat_frames,name?name:"-",model,pass,before,after,cap,n,s,t.primary_only,t.secondary_only,t.shared,t.unknown,t.duplicate,t.primary_missing,t.secondary_missing,after==cap);
    /* A bounded sample of individual elements retains original pointer and
     * resource identity without interpreting the second list's role. */
    if(!g_nt_coverage_probe)return;
    for(int list=0;list<2;list++){
        const uint32_t *a=list?secondary:p;int count=list?s:n;
        for(int i=0;i<count;i++){
            if(!a[i])continue;
            const char *e=GPTR_TO(char,a[i]);
            fprintf(stderr,"DVR_WORLD_VISUAL_ELEMENT: f=%ld model=%08x list=%d index=%d elem=%08x vtable=%08x owner=%08x resource=%08x eligible=%u forced=%u queued=%d\n",
                g_plat_frames,model,list,i,a[i],RF(e,0,uint32_t),RF(e,0x8c,uint32_t),RF(e,0x90,uint32_t),
                (unsigned)RF(e,0x9c,uint8_t),(unsigned)RF(e,0x9d,uint8_t),
                dvr_terrain_trace_count(queue+before,after-before,a[i]));
        }
    }
}
static int game_has_terrain_at(const FieldArea *a) {
    extern uint32_t data_0070B960[];
    char *scene = GPTR_TO(char, data_0070B960[0]);
    if (!scene) return 0;
    char *head = scene + SCENE_MODELS;               /* sead list: node {prev, next} */
    int guard = 0;
    for (char *n = RP(head, 4); n && n != head && guard < 100000; n = RP(n, 4), guard++) {
        char *m = n - 0x10;                          /* the model's node is at +0x10 */
        int ours = 0;
        for (int i = 0; i < NT_SLOTS; i++)
            if (g_slot[i].area >= 0 && GPTR_TO(char, g_slot[i].model) == m) ours = 1;
        if (ours || !(RF(m, M_FLAGS, uint32_t) & M_FLAG_LISTDRAW)) continue;
        if(!nt_same_centre(m,a))continue;
        return 1;
    }
    return 0;
}

/* One native list traversal per frame, rather than one traversal (and
 * nested resident-pointer search) per resident tile and per mesh draw. */
static void nt_refresh_ownership(void){
    extern uint32_t data_0070B960[];
    g_low_count=0;
    char *sm=GPTR_TO(char,*(uint32_t *)data_00709DF8);
    int current=sm?RF(sm,SM_SCENE,int32_t):-1;
    if(g_nt_light_course!=g_full_course){g_nt_light_course=g_full_course;g_nt_light_id=-1;}
    int native_light=-1;
    for(int i=0;i<NT_SLOTS;i++)g_area_slot[i]=-1;
    for(int i=0;i<NT_SLOTS;i++)if(g_slot[i].area>=0)g_area_slot[g_slot[i].area]=i;
    g_ownership_ready=0;
    char *scene=GPTR_TO(char,data_0070B960[0]);
    if(!scene)return;
    char *head=scene+SCENE_MODELS;
    int guard=0;
    for(char *n=RP(head,4);n&&n!=head&&guard++<100000;n=RP(n,4)){
        char *m=n-0x10;
        if(!(RF(m,M_FLAGS,uint32_t)&M_FLAG_LISTDRAW))continue;
        const char *name=nt_model_name(m);
        if(!name||strncmp(name,"fld_",4))continue;
        size_t len=strlen(name);
        int low=len>4&&!strcmp(name+len-4,"_low");
        for(int a=nt_area_lookup(g_full_course,name,len-(low?4:0));a>=0;a=-1){
            const FieldArea *fa=field_areas+a;
            if(!nt_same_centre(m,fa))continue;
            int si=g_area_slot[a];
            if(si>=0&&g_slot[si].model==GPTR_OF(m))break;
            if(dvr_visual_trace_frame(g_plat_frames))nt_visual_model("native_before_sync",fa->archive,m,-1,0,g_native_covered[a]);
            if(!low){
                /* Ownership is now decided from the current draw submission,
                 * not a render-eligibility byte left over from the last frame. */
                int id=RF(m,0x15c,int32_t);
                if(fa->scene==current&&id>=0&&id<=65535&&RF(m,0x30,uint8_t))native_light=id;
            }
            /* Keep native low-detail pieces until the matching resident
             * model is actually eligible to draw. They are a fallback,
             * not a reason to suppress unrelated game objects. */
            else if(si>=0&&g_low_count<sizeof g_low_models/sizeof *g_low_models)
                g_low_models[g_low_count++]=GPTR_OF(m);
            break;
        }
    }
    if(native_light>=0&&native_light!=g_nt_light_id){
        fprintf(stderr,"DVR_WORLD_LIGHT: f=%ld course=%d scene=%d native_environment=%d previous=%d\n",
                g_plat_frames,g_full_course,current,native_light,g_nt_light_id);
        g_nt_light_id=native_light;
    }
    g_ownership_ready=1;
}
/* Preserve the exact per-tile receipts but avoid a synchronous stderr
 * call for every resident tile during a native environment handoff. The
 * batch lives on the caller's stack, never across a frame or save state. */
typedef struct {
    unsigned count;
    int profile;
    double setter_ms;
    struct { int area, old, actual; } change[NT_SLOTS];
} NtLightBatch;

static void nt_light_batch_emit(const NtLightBatch *b,const char *phase){
    if(!b->count)return;
    double start=b->profile>0?now_ms():0.;
    char lines[NT_SLOTS*128];
    size_t used=0;
    for(unsigned i=0;i<b->count;i++){
        int n=snprintf(lines+used,sizeof lines-used,
            "DVR_WORLD_LIGHT_BIND: f=%ld area=%s old=%d new=%d\n",
            g_plat_frames,field_areas[b->change[i].area].archive,
            b->change[i].old,b->change[i].actual);
        if(n<0||(size_t)n>=sizeof lines-used){
            /* The fixed archive names and integer widths fit this bound.
             * Still preserve every receipt if that invariant changes. */
            if(used)fwrite(lines,1,used,stderr);
            used=0;
            fprintf(stderr,"DVR_WORLD_LIGHT_BIND: f=%ld area=%s old=%d new=%d\n",
                g_plat_frames,field_areas[b->change[i].area].archive,
                b->change[i].old,b->change[i].actual);
        }else used+=(size_t)n;
    }
    double formatted=b->profile>0?now_ms():0.;
    if(used)fwrite(lines,1,used,stderr);
    if(b->profile>0)fprintf(stderr,
        "DVR_TRANSITION_LIGHT: f=%ld phase=%s attempts=%u setter_ms=%.3f format_ms=%.3f write_ms=%.3f\n",
        g_plat_frames,phase,b->count,b->setter_ms,formatted-start,now_ms()-formatted);
}

/* Use the native environment binding routine (004CE804). It adds each
 * authored material's own light-set offset, rather than replacing the
 * authored diffuse/ambient/texture colours. No invented brightness gain. */
static int nt_sync_light(NtSlot *slot,NtLightBatch *batch){
    if(g_full_course<0||g_nt_light_id<0||slot->area<0||!slot->model)return 0;
    char *m=GPTR_TO(char,slot->model);
    int old=RF(m,0x15c,int32_t);
    if(old==g_nt_light_id)return 0;
    if(env_int("ALBW_DVR_WORLD_LIGHT",1)==0)return 0;
    if(batch&&batch->profile<0)batch->profile=env_int("ALBW_DVR_TRANSITION_PROFILE",0);
    int timed=batch&&batch->profile>0;
    double start=timed?now_ms():0.;
    func_004CE804((int)slot->model,g_nt_light_id,0,0,0.f);
    if(timed)batch->setter_ms+=now_ms()-start;
    int actual=RF(m,0x15c,int32_t);
    if(batch&&batch->count<NT_SLOTS){
        unsigned i=batch->count++;
        batch->change[i].area=slot->area;batch->change[i].old=old;batch->change[i].actual=actual;
    }else fprintf(stderr,"DVR_WORLD_LIGHT_BIND: f=%ld area=%s old=%d new=%d\n",
            g_plat_frames,field_areas[slot->area].archive,old,actual);
    return actual==g_nt_light_id;
}
int albw_neighbour_skip_low(uint32_t model){
    if(g_full_course<0||!g_ownership_ready||!model)return 0;
    unsigned j;
    for(j=0;j<g_low_count;j++)if(g_low_models[j]==model)break;
    if(j==g_low_count)return 0;
    char *m=GPTR_TO(char,model);
    const char *name=nt_model_name(m);
    if(!name||strncmp(name,"fld_",4))return 0;
    size_t n=strlen(name);
    if(n<=4||strcmp(name+n-4,"_low"))return 0;
    for(int a=nt_area_lookup(g_full_course,name,n-4);a>=0;a=-1){
        int si=g_area_slot[a];
        const FieldArea *fa=field_areas+a;
        if(si<0||!nt_same_centre(m,fa))continue;
        return !g_slot[si].hidden&&
               g_resident_complete[a]==g_slot[si].model&&g_slot[si].model!=0;
    }
    return 0;
}
/* Static terrain only. The native model's conservative bounding sphere
 * is tested against the current DRAW packet. No actor is classified here.
 * Invalid/missing bounds fail open. Keep the native per-mesh culling path
 * for selected tiles, but don't process invisible tiles' draw elements. */
/* Exact course/scene bounds, independent of eye position. Used only to
 * prevent the native local-model registration from rejecting the current
 * area. The resident-terrain cull uses a separate optical packet. */
int albw_neighbour_local_bounds(float box[6]){
    char *sm=GPTR_TO(char,*(uint32_t *)data_00709DF8);
    if(!sm||g_full_course<0||RF(sm,SM_COURSE,int8_t)!=g_full_course)return 0;
    int scene=RF(sm,SM_SCENE,int32_t);
    for(int a=0;a<NT_SLOTS;a++){
        const FieldArea *fa=field_areas+a;
        if(fa->course!=g_full_course||fa->scene!=scene)continue;
        box[0]=fa->x-fa->half_x-8;box[1]=-64;box[2]=fa->z-fa->half_z-8;
        box[3]=fa->x+fa->half_x+8;box[4]=64;box[5]=fa->z+fa->half_z+8;
        return 1;
    }
    return 0;
}
/* Distant models have a stable, registered world tile. Do not use an
 * authored camera-relative visibility byte to decide whether to submit
 * them. The clipped tile plus a conservative foliage/height margin is
 * tested only against the optical packet. A missing packet fails open. */
/* During full-course rendering, native models are submitted first. Only a
 * complete current-frame submission by the matching full-detail terrain may
 * claim a tile; two consecutive submissions by the same model are required.
 * A missing, partially culled, or just-replaced model cannot leave a hole. */
#include "neighbour_scenery.h"

void albw_neighbour_begin_submission(const void *packet,int count,int cap){
    if(g_full_course<0)return;
    g_nt_pair_receipt.model=0;
    char *sm=GPTR_TO(char,*(uint32_t *)data_00709DF8);
    int course=sm?RF(sm,SM_COURSE,int8_t):-1;
    int scene=sm?RF(sm,SM_SCENE,int32_t):-1;
    g_nt_submit_light=dvr_terrain_light_begin(course==g_full_course?course:-1,scene);
    memset(g_native_submit_owner,0,sizeof g_native_submit_owner);
    memset(g_resident_complete,0,sizeof g_resident_complete);
    g_nt_coverage_probe=dvr_detail_probe_frame(g_plat_frames,nt_periodic_detail(),
        getenv("ALBW_DVR_SWEEP_DRAW_AT"));
    if(dvr_visual_trace_frame(g_plat_frames)){
        const float *p=albw_debug_player_pos();
        fprintf(stderr,"DVR_WORLD_VISUAL_FRAME: f=%ld course=%d scene=%d pending=%d env=%d pos=%g,%g,%g count=%d cap=%d\n",
            g_plat_frames,g_full_course,sm?RF(sm,SM_SCENE,int32_t):-1,sm?(int)RF(sm,SM_PENDING,int8_t):-1,g_nt_light_id,
            p?(double)p[0]:0.,p?(double)p[1]:0.,p?(double)p[2]:0.,count,cap);
        nt_visual_player_frame();
    }
    sc_begin(packet,count,cap);
}

void albw_neighbour_note_native_submission_optical(uint32_t model,int added,int optical_rejected){
    if(g_full_course<0||!model)return;
    int complete=nt_consume_pair(model,0,added);
    sc_note(model,added,optical_rejected);
    if(dvr_visual_trace_frame(g_plat_frames)){
        char *m=GPTR_TO(char,model);
        const char *name=nt_model_name(m);
        if(name&&!strncmp(name,"fld_",4))nt_visual_model("native_submit",name,m,added,optical_rejected,-1);
    }
    if(added<=0)return;
    char *m=GPTR_TO(char,model);
    uint32_t flags=RF(m,M_FLAGS,uint32_t);
    if(!(flags&M_FLAG_LISTDRAW)||(flags&M_FLAG_HIDDEN)||!RF(m,0x168,uint8_t))return;
    int n0=RF(m,0x5c,int32_t),n1=RF(m,0x68,int32_t);
    /* Only the exact per-descriptor queue proof can establish complete
     * coverage for paired terrain; partial/masked/unknown stays incomplete. */
    const char *name=nt_model_name(m);
    if(!name||strncmp(name,"fld_",4))return;
    for(int a=nt_area_lookup(g_full_course,name,strlen(name));a>=0;a=-1){
        const FieldArea *fa=field_areas+a;
        int centre=nt_same_centre(m,fa);
        /* Native transition code can rebind all resident materials AFTER
         * the frame hook. At f3660 (Light11->10) all 37 became env12 even
         * though the actual incoming terrain submitted env15. Nominate
         * enabled native current-area submissions; never select a
         * low-detail, resident, outgoing or rejected model. Unlike
         * coverage, a partial visible mesh submission is sufficient
         * evidence of its actual native room light environment. */
        int accepted=dvr_terrain_light_observe(&g_nt_submit_light,fa->course,fa->scene,
            RF(m,0x15c,int32_t),centre,RF(m,0x30,uint8_t),
            (flags&M_FLAG_LISTDRAW)!=0,(flags&M_FLAG_HIDDEN)!=0,
            RF(m,0x168,uint8_t),added,optical_rejected);
        if(dvr_visual_trace_frame(g_plat_frames))
            fprintf(stderr,"DVR_WORLD_LIGHT_SOURCE: f=%ld area=%s model=%08x current=%d centre=%d pos=%g,%g expected_pos=%g,%g added=%d expected=%d complete=%d enabled=%u env=%d accepted=%d slots=%d pair_proof=%d\n",
                g_plat_frames,fa->archive,model,g_nt_submit_light.scene,centre,
                (double)RF(m,M_WORLD+0x0c,float),(double)RF(m,M_WORLD+0x2c,float),
                (double)fa->x,(double)fa->z,added,complete?added:-1,
                complete,(unsigned)RF(m,0x30,uint8_t),RF(m,0x15c,int32_t),accepted,
                n0>=0&&n0<=4096&&n1>=0&&n1<=4096?n0+n1:-1,complete);
        if(!centre)continue;
        /* Retain the full original coverage/opacity rule unchanged.
         * Light authority never suppresses a resident backing tile. */
        if(!complete)break;
        /* 00582014 applies the room's transition fade to model+0x154,
         * even when every native mesh is submitted. A translucent native
         * tile is not complete pixel coverage: hiding its resident
         * backing at that point exposes the blue clear colour. Retain
         * backing through the fade; the original native materials and
         * depth ordering still determine the foreground. */
        float alpha=RF(m,0x154,float);
        if(!dvr_terrain_pair_opaque(complete,alpha)){
            if(g_plat_frames%120==0||g_native_covered[a])
                fprintf(stderr,"DVR_WORLD_FADE_HOLD: f=%ld area=%s owner=%08x alpha=%g\n",
                        g_plat_frames,fa->archive,model,(double)alpha);
            break;
        }
        g_native_submit_owner[a]=model;
        break;
    }
}

/* Compatibility for callers which have no explicit optical decision. */
void albw_neighbour_note_native_submission(uint32_t model,int added){
    albw_neighbour_note_native_submission_optical(model,added,0);
}

void albw_neighbour_finish_native_submission(void){
    if(g_full_course<0)return;
    sc_finish();
    char *sm=GPTR_TO(char,*(uint32_t *)data_00709DF8);
    int late=sm?dvr_terrain_light_resolve(&g_nt_submit_light,RF(sm,SM_COURSE,int8_t),
                RF(sm,SM_SCENE,int32_t),RF(sm,SM_PENDING,int8_t)):-1;
    int late_rebound=0;
    if(dvr_visual_trace_frame(g_plat_frames))
        fprintf(stderr,"DVR_WORLD_LIGHT_DECISION: f=%ld course=%d scene=%d pending=%d source_course=%d source_scene=%d candidate=%d conflict=%d resolved=%d tracked=%d\n",
            g_plat_frames,sm?(int)RF(sm,SM_COURSE,int8_t):-1,sm?RF(sm,SM_SCENE,int32_t):-1,
            sm?(int)RF(sm,SM_PENDING,int8_t):-1,g_nt_submit_light.course,g_nt_submit_light.scene,
            g_nt_submit_light.environment,g_nt_submit_light.conflict,late,g_nt_light_id);
    if(late>=0&&g_nt_submit_light.course==g_full_course){
        if(late!=g_nt_light_id){
            fprintf(stderr,"DVR_WORLD_LIGHT_SUBMISSION: f=%ld course=%d scene=%d native_environment=%d previous=%d\n",
                    g_plat_frames,g_full_course,g_nt_submit_light.scene,late,g_nt_light_id);
            g_nt_light_id=late;g_nt_light_course=g_full_course;
        }
    }else late=-1;
    for(int a=0;a<NT_SLOTS;a++){
        uint32_t owner=g_native_submit_owner[a];
        if(!owner)g_native_ready_frames[a]=0;
        else if(owner!=g_native_previous_owner[a])g_native_ready_frames[a]=1;
        else if(g_native_ready_frames[a]<2)g_native_ready_frames[a]++;
        g_native_previous_owner[a]=owner;
        g_native_covered[a]=g_native_ready_frames[a]>=2;
    }
    NtLightBatch light={.profile=-1};
    for(int i=0;i<NT_SLOTS;i++){
        NtSlot *slot=&g_slot[i];
        if(slot->area<0||!slot->model)continue;
        nt_refresh_house_story(slot);
        /* The resident pass has not built any draw elements yet. Correct
         * only our own model's material binding, using the native routine
         * that preserves its authored per-material light offsets. */
        if(late>=0&&field_areas[slot->area].course==g_full_course)
            late_rebound+=nt_sync_light(slot,&light);
        int covered=g_native_covered[slot->area];
        if(covered!=slot->hidden)
            fprintf(stderr,"DVR_WORLD_HANDOFF: f=%ld area=%s owner=%08x native=%d\n",
                g_plat_frames,field_areas[slot->area].archive,
                g_native_submit_owner[slot->area],covered);
        slot->hidden=covered;
        if(dvr_visual_trace_frame(g_plat_frames))
            nt_visual_model("resident_select",field_areas[slot->area].archive,GPTR_TO(char,slot->model),-1,0,covered);
        /* Never set the native hidden flag from a previous frame's decision.
         * The render-task selector below omits the current covered copy. */
        RF(GPTR_TO(char,slot->model),M_FLAGS,uint32_t)&=~(uint32_t)M_FLAG_HIDDEN;
    }
    nt_light_batch_emit(&light,"late");
    if(late_rebound)
        fprintf(stderr,"DVR_WORLD_LIGHT_LATE: f=%ld course=%d scene=%d environment=%d rebound=%d\n",
                g_plat_frames,g_full_course,g_nt_submit_light.scene,late,late_rebound);
}

void albw_neighbour_note_resident_submission(uint32_t model,int added){
    int pair=nt_consume_pair(model,1,added);
    int proxy=sc_proxy_index(model);
    if(proxy>=0){
        sc_trace_wall(g_sc_record+proxy,"resident",added,model,1);
        if(g_sc_record[proxy].sign_key&&(g_nt_coverage_probe||dvr_visual_trace_frame(g_plat_frames)))
            sc_trace_sign(g_sc_record+proxy,"resident",added);
        if(g_sc_record[proxy].conditional_key)sc_trace_conditional(g_sc_record+proxy,"resident",added);
        if(added>0){
            unsigned mult=albw_dvr_scenery_batch(model,NULL);if(!mult)mult=1;
            g_sc_drawn+=mult;
            g_sc_elements+=(unsigned)added*mult;
        }
        return;
    }
    for(int i=0;i<NT_SLOTS;i++){
        const NtSlot *s=&g_slot[i];
        if(s->area<0||s->model!=model)continue;
        char *m=GPTR_TO(char,model);
        int n0=RF(m,0x5c,int32_t),n1=RF(m,0x68,int32_t);
        int complete=dvr_terrain_pair_opaque(pair,RF(m,0x154,float));
        g_resident_complete[s->area]=complete?model:0;
        if(dvr_visual_trace_frame(g_plat_frames))nt_visual_model("resident_submit",field_areas[s->area].archive,m,added,0,complete);
        if(g_nt_coverage_probe)
            fprintf(stderr,"DVR_WORLD_COVERAGE: f=%ld area=%s owner=%08x added=%d expected=%d passes=%02x flags=%08x complete=%d slots=%d pair_proof=%d\n",
                g_plat_frames,field_areas[s->area].archive,model,added,
                pair?added:-1,(unsigned)RF(m,0x168,uint8_t),RF(m,M_FLAGS,uint32_t),complete,
                n0>=0&&n0<=4096&&n1>=0&&n1<=4096?n0+n1:-1,pair);
        return;
    }
}
int albw_neighbour_draw_candidate(uint32_t model,const void *packet){
    if(g_full_course<0||!model)return -1;
    int scenery=sc_candidate(model,packet);
    if(scenery>=0)return scenery;
    int si=-1;
    for(int i=0;i<NT_SLOTS;i++)if(g_slot[i].area>=0&&g_slot[i].model==model){si=i;break;}
    if(si<0)return -1;
    if(g_slot[si].hidden)return 0;
    const DvrVisibility *v=packet;
    if(!v||!v->plane_count||v->plane_count>6)return 1;
    const FieldArea *a=field_areas+g_slot[si].area;
    /* Terrain clipping preserves complete crossing trees and steep
     * surfaces; keep a generous horizontal allowance. Use model bounds
     * for vertical range, but never rely on an uninitialized sphere. */
    float bounds[6]={a->x-a->half_x-12,-48,a->z-a->half_z-12,
                     a->x+a->half_x+12,64,a->z+a->half_z+12};
    char *m=GPTR_TO(char,model);
    const float *w=(const float *)(m+M_WORLD),*c=(const float *)(m+0x140);
    float radius=RF(m,0x14C,float);
    float cy=w[4]*c[0]+w[5]*c[1]+w[6]*c[2]+w[7];
    float scale=fmaxf(fabsf(RF(m,0x74,float)),fmaxf(fabsf(RF(m,0x78,float)),fabsf(RF(m,0x7c,float))));
    if(isfinite(radius)&&radius>0&&radius<512&&isfinite(cy)&&fabsf(cy)<512&&isfinite(scale)&&scale>0&&scale<16){
        float r=radius*scale+4;
        bounds[1]=fminf(bounds[1],cy-r);bounds[4]=fmaxf(bounds[4],cy+r);
    }
    return dvr_visibility_intersects(v,bounds);
}


static void slot_free(NtSlot *s, const char *why) {
    if(s->area>=0)g_resident_complete[s->area]=0;
    if(g_nt_pair_receipt.model==s->model)g_nt_pair_receipt.model=0;
    /* Revoke the borrowed range before destruction; a reused arena address
     * cannot qualify until slot_load installs a fresh owned allocation. */
    s->block_bytes=0;
    void *heap = GPTR_TO(void, s->heap);
    void *prev = func_0010983C(heap_mgr(), heap);
    if (s->model) {
        char *m = GPTR_TO(char, s->model);
        RVFN(vfn_self, m, 0)(m);                     /* ~Model (004D0A60) */
    }
    if (s->res) {
        char *r = GPTR_TO(char, s->res);
        RVFN(vfn_self, r, 0x0C)(r);                  /* BCH resource deleting destructor */
    }
    func_0010983C(heap_mgr(), prev);
    pmem_free(GPTR_TO(void, s->block));
    fprintf(stderr, "neighbours: f=%ld unload %s (%s)\n", g_plat_frames, field_areas[s->area].archive, why);
    memset(s, 0, sizeof *s);
    s->area = -1;
    nt_rebuild_ranges();
}

/* A clipped cache entry is specific to the geometry algorithm and its
 * controls, not merely to whether clipping was enabled. The old saved
 * cut=1 value intentionally cannot match a versioned policy.
 * Increment the revision when the resident geometry algorithm changes.
 * Uncut bytes are independent of the tree policy. */
static int nt_asset_policy(int cut){
    if(!cut)return 0;
    enum { NT_CLIP_POLICY_REV=0x400, NT_CLIP_ENABLED=1,
           NT_CLIP_TREE_LEGACY=2, NT_CLIP_ORPHAN_LEGACY=4, NT_CLIP_GAP_LEGACY=8,
           NT_CLIP_SOURCE_ONLY_LEGACY=16, NT_CLIP_CROWN_LEGACY=32 };
    const char *legacy=getenv("ALBW_DVR_TREE_LEGACY");
    int policy=NT_CLIP_POLICY_REV|NT_CLIP_ENABLED;
    if(legacy&&!strcmp(legacy,"1"))return policy|NT_CLIP_TREE_LEGACY;
    if(env_int("ALBW_DVR_TREE_ORPHAN_LEGACY",0))policy|=NT_CLIP_ORPHAN_LEGACY;
    if(env_int("ALBW_DVR_TREE_GAP_LEGACY",0))policy|=NT_CLIP_GAP_LEGACY;
    if(env_int("ALBW_DVR_TREE_SOURCE_ONLY_LEGACY",0))policy|=NT_CLIP_SOURCE_ONLY_LEGACY;
    if(env_int("ALBW_DVR_TREE_CROWN_LEGACY",0))policy|=NT_CLIP_CROWN_LEGACY;
    return policy;
}

/* create area `ai`'s terrain model in slot s; 0 = ok */
static int slot_load(NtSlot *s, int ai) {
    const FieldArea *a = &field_areas[ai];
    double t0 = now_ms();
    size_t n = 0;
    int cut=env_int("ALBW_NEIGHBOUR_CUT",1);
    int policy=nt_asset_policy(cut);
    NtAsset *asset=&g_asset[ai];
    int cached=0,cache_hit=0,kept=0,other=0,dropped=0;
    uint8_t *bch=NULL;
    if(g_full_course>=0&&asset->data&&asset->policy==policy){
        n=asset->size;bch=GPTR_TO(uint8_t,asset->data);cached=cache_hit=1;
        kept=asset->kept;other=asset->other;dropped=asset->dropped;
    }else bch=read_terrain(a,&n);
    if (!bch) {
        fprintf(stderr, "neighbours: %s: cannot read World/MapActor/%s.bch from the ROM\n", a->archive, a->model);
        return -1;
    }
    int house_story=0;
    if(a->course==0&&a->scene==26&&!strcmp(a->model,"fld_o_2C")&&
       !strcmp(a->archive,"FieldLight27"))
        house_story=cache_hit?asset->house_story:dvr_house_story_asset(bch,n);
    if(!cached){
        dropped=cut?clip_to_square(bch,n,a,&kept,&other):0;
        /* The cache owns unrelocated bytes; every live slot has a separate
         * heap copy. Replace only a stale cache entry after a successful
         * fresh read/cut. No live model or GL resource refers to this cache. */
        if(g_full_course>=0&&dropped>=0&&asset->data&&asset->policy!=policy&&
           asset->size<=g_asset_bytes){
            fprintf(stderr,"DVR_WORLD_ASSET_POLICY: f=%ld area=%s old=%d new=%d\n",
                    g_plat_frames,a->archive,asset->policy,policy);
            pmem_free(GPTR_TO(void,asset->data));
            g_asset_bytes-=asset->size;
            memset(asset,0,sizeof *asset);
        }
        if(g_full_course>=0&&dropped>=0&&!asset->data&&
           g_asset_bytes<=NT_ASSET_BUDGET&&n<=NT_ASSET_BUDGET-g_asset_bytes){
            void *raw=pmem_try_alloc(n,48u<<20);
            if(raw){
                memcpy(raw,bch,n);
                *asset=(NtAsset){GPTR_OF(raw),(uint32_t)n,policy,kept,dropped,other,house_story};
                g_asset_bytes+=n;free(bch);bch=raw;cached=1;
            }
        }
    }
    /* the heap: BCH bytes + their relocated tables, the resource and the model objects
     * (measured need about 1.3x the file; 2x + 1 MiB leaves room) */
    uint32_t size = (uint32_t)((n * 2 + 0x100000 + 0xFFFF) & ~0xFFFFu);
    void *block = g_full_course>=0 ? pmem_try_alloc(size,40u<<20) : pmem_alloc(size);
    route_safestr hn = route_safestr_make("NeighbourTerrain");
    void *heap = block ? func_0010CC7C(block, size, &hn, 0) : NULL;
    if (!heap) {
        fprintf(stderr, "neighbours: %s: no memory for a %u-byte heap\n", a->archive, size);
        if (block) pmem_free(block);
        if(!cached)free(bch);
        return -1;
    }
    s->area = ai;
    s->block = GPTR_OF(block);
    s->block_bytes = size;
    s->heap = GPTR_OF(heap);
    s->house_story = house_story;
    void *prev = func_0010983C(heap_mgr(), heap);

    uint8_t *data = func_0010CF28((uint32_t)n, heap, 0x80);
    char *res = data ? func_006893EC(NULL, heap, 4) : NULL;
    uint32_t model = 0;
    if (res) {
        memcpy(data, bch, n);
        s->res = GPTR_OF(res);
        RF(res, R_DATA, uint32_t) = GPTR_OF(data);
        RF(res, R_SIZE, uint32_t) = (uint32_t)n;
        RF(res, R_BUFSIZE, uint32_t) = (uint32_t)n;
        RF(res, R_FLAGS, uint32_t) &= ~1u;           /* the heap owns the buffer */
        RVFN(vfn_do_create, res, 0x18)(res, data, (uint32_t)n, heap);
        func_0023387C(res, heap);
        route_safestr mn = route_safestr_make(a->model);
        uint32_t mres = func_00533400(res, &mn);
        if (mres) {
            /* ModelCreateArg as MapField builds it (EU 004D1E74: sp+0x58 .. sp+0x94) */
            static const char empty[] = "";
            uint32_t arg[16];
            memset(arg, 0, sizeof arg);
            route_safestr e = route_safestr_make(empty);
            memcpy(&arg[0], &e, 8);                   /* +0x00 / +0x08 name strings (unused: */
            memcpy(&arg[2], &e, 8);                   /*   the resource is given)             */
            arg[4] = mres;                            /* +0x10 model resource */
            arg[6] = 1;                               /* +0x18 flags */
            arg[8] = arg[9] = arg[10] = arg[11] = GPTR_OF(heap); /* +0x20..+0x2C heaps */
            RF(arg, 0x38, uint8_t) = 1;
            RF(arg, 0x39, uint8_t) = 0xC4;
            model = func_002C2D00(arg);
        }
    }
    if (model) {
        char *m = GPTR_TO(char, model);
        s->model = model;
        RF(m, M_FLAGS, uint32_t) |= M_FLAG_MAPFIELD;
        float *l = (float *)(m + M_LOCAL);
        static const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        memcpy(l, id, sizeof id);
        l[3] = a->x;
        l[11] = a->z;
        RF(m, M_FLAGS, uint32_t) |= M_FLAG_DIRTY;
        func_004CEAF0((int)model);
        nt_refresh_house_story(s);
    }
    func_0010983C(heap_mgr(), prev);
    if(!cached)free(bch);
    if (!model) {
        fprintf(stderr, "neighbours: %s: %s failed\n", a->archive, res ? "model" : "resource");
        slot_free(s, "failed");
        return -1;
    }
    nt_rebuild_ranges();
    nt_sync_light(s,NULL);
    if(g_full_course>=0)
        fprintf(stderr,"DVR_WORLD_ASSET: f=%ld area=%s source=%s cached_mib=%.2f policy=%d\n",g_plat_frames,a->archive,cache_hit?"resident":"rom",g_asset_bytes/1048576.0,policy);
    fprintf(stderr, "neighbours: f=%ld load %s (%s, %zu bytes, heap %u KiB) at %.0f %.0f, %d of %d triangles outside "
            "its %.0fx%.0f square cut%s in %.1f ms\n", g_plat_frames, a->archive, a->model, n, size >> 10, a->x, a->z,
            dropped, dropped + kept, 2 * a->half_x, 2 * a->half_z, other ? " (+ strips / fans kept whole)" : "", now_ms() - t0);
    return 0;
}

static void free_all(const char *why) {
    sc_clear();
    g_ownership_ready=0;g_low_count=0;
    memset(g_native_ready_frames,0,sizeof g_native_ready_frames);
    memset(g_native_covered,0,sizeof g_native_covered);
    memset(g_native_submit_owner,0,sizeof g_native_submit_owner);
    memset(g_native_previous_owner,0,sizeof g_native_previous_owner);
    memset(g_resident_complete,0,sizeof g_resident_complete);
    g_nt_light_course=g_nt_light_id=-1;
    for (int i = 0; i < NT_SLOTS; i++)
        if (g_slot[i].area >= 0) slot_free(&g_slot[i], why);
}

/* ------------------------------------------------------------------ the frame hook */
typedef struct { int area; float d; } NtCand;
static int cand_cmp(const void *x, const void *y) {
    float a = ((const NtCand *)x)->d, b = ((const NtCand *)y)->d;
    return a < b ? -1 : a > b;
}

/* Snapshot actual slots after retirement, before the single load attempt.
 * No slot changes during the candidate scan; the attempt still ends it. */
static int nt_load_snapshot(unsigned char loaded[NT_SLOTS]){
    int first_free=-1;
    memset(loaded,0,NT_SLOTS);
    for(int i=0;i<NT_SLOTS;i++){
        int a=g_slot[i].area;
        if(a<0){if(first_free<0)first_free=i;}
        else if(a<NT_SLOTS)loaded[a]=1;
    }
    return first_free;
}

void albw_neighbour_terrain_frame(void) {
    char *sm = GPTR_TO(char, *(uint32_t *)data_00709DF8);
    float zoom = albw_view_zoom();
    int vr = env_int("ALBW_DVR_NEIGHBOUR", 0) == 1;
    const float *pp = albw_debug_player_pos();
    int course = sm ? RF(sm, SM_COURSE, int8_t) : -1;
    int full=vr&&env_int("ALBW_DVR_FULL_COURSE",1);
    int timed=full&&env_int("ALBW_DVR_TRANSITION_PROFILE",0)>0;
    double t0=timed?now_ms():0.0;
    /* Default VR maintenance budget. One monotonic wall budget includes
     * terrain construction, authored seeding and subsequent scenery work.
     * Zero remains the matched comparison control. */
    int residency_us=full?env_int("ALBW_DVR_RESIDENCY_BUDGET_US",4000):0;
    double residency_limit=residency_us>0&&residency_us<=16000?residency_us/1000.0:0.0;
    double residency_start=residency_limit>0.0?now_ms():0.0;
    int parked=pp&&(!isfinite(pp[0])||!isfinite(pp[2])||fabsf(pp[0])>512.f||fabsf(pp[2])>512.f);
    if (env_int("ALBW_NEIGHBOURS", 1) == 0 || (!vr && zoom <= 1.0f) || !sm || !pp ||
        (course != COURSE_FIELD_LIGHT && course != COURSE_FIELD_DARK) || RF(sm, SM_PENDING, int8_t) != -1) {
        free_all(!sm || RF(sm, SM_PENDING, int8_t) != -1 ? "scene change" : "off");
        g_full_course=g_full_reported=-1;
        return;
    }
    if(full&&parked)return; /* do not prefetch an entire world under title UI */
    int scene = RF(sm, SM_SCENE, int32_t);
    if(full&&g_full_course!=course){
        if(g_full_course>=0)free_all("course changed");
        g_full_course=course;g_full_reported=-1;
    }else if(!full)g_full_course=g_full_reported=-1;
    int max = full ? NT_SLOTS : env_int("ALBW_NEIGHBOUR_MAX", vr ? 12 : 8);
    if (max < 0) max = 0;
    if (max > NT_SLOTS) max = NT_SLOTS;
    float reach = vr ? (float)env_int("ALBW_DVR_NEIGHBOUR_REACH", 128) :
                        (float)env_int("ALBW_NEIGHBOUR_REACH", 16) * zoom;
    if (reach < 0) reach = 0;
    const char *only = getenv("ALBW_NEIGHBOUR_ONLY");   /* debug: this archive's area only */

    /* wanted: the other areas of this course whose square reaches into the view square around
     * Link (half size `reach`), nearest first, at most `max` */
    enum { N_AREAS = sizeof field_areas / sizeof *field_areas };
    NtCand c[N_AREAS];
    int nc = 0;
    for (int i = 0; i < N_AREAS; i++) {
        const FieldArea *a = &field_areas[i];
        if (a->course != course || (!full&&a->scene == scene)) continue;
        if (only && *only) {   /* a list: "FieldLight25,FieldLight32" */
            const char *h = strstr(only, a->archive);
            size_t l = strlen(a->archive);
            if (!h || (h[l] && h[l] != ',')) continue;
        }
        float dx = a->x - pp[0], dz = a->z - pp[2];
        if (!full&&(dx >= reach + a->half_x || -dx >= reach + a->half_x || dz >= reach + a->half_z || -dz >= reach + a->half_z))
            continue;
        c[nc].area = i;
        c[nc++].d = dx * dx + dz * dz;
    }
    qsort(c, nc, sizeof *c, cand_cmp);
    int want[NT_SLOTS], nw = nc < max ? nc : max;
    for (int k = 0; k < nw; k++) want[k] = c[k].area;
    double t_plan=timed?now_ms():0.0;

    /* drop what is no longer wanted (another course, or out of reach) */
    for (int i = 0; i < NT_SLOTS; i++) {
        if (g_slot[i].area < 0) continue;
        int keep = field_areas[g_slot[i].area].course == course && (full||field_areas[g_slot[i].area].scene != scene);
        if (keep&&!full) {
            keep = 0;
            for (int k = 0; k < nw; k++) keep |= want[k] == g_slot[i].area;
        }
        if (!keep) slot_free(&g_slot[i], "out of view");
    }
    double t_retire=timed?now_ms():0.0;

    /* Where the game draws an area itself. With the depth push (default, render/h3d.c), every
     * game model wins over the neighbours where both draw, so a neighbour is loaded and drawn
     * even where the game has a model at its centre: those are mostly the low-detail copies an
     * area carries of its neighbours (FieldLight12, the graveyard, has fld_o_13/15/1D_low at
     * FieldLight11 / 13 / 19), which reach only a few units into them - skipping those areas
     * left them blue past that (user, slot 2). Only with ALBW_NEIGHBOUR_DEPTH=0 (debug) is an
     * area the game draws skipped, and a loaded one hidden, to avoid two copies z-fighting. */
    if(full)nt_refresh_ownership();
    double t_ownership=timed?now_ms():0.0;
    const char *dv = getenv("ALBW_NEIGHBOUR_DEPTH");
    int depth_push = !dv || !*dv || atof(dv) > 0;
    NtLightBatch light={.profile=-1};
    for (int i = 0; i < NT_SLOTS; i++) {
        if (g_slot[i].area < 0) continue;
        char *m = GPTR_TO(char, g_slot[i].model);
        if(full){
            RF(m,M_FLAGS,uint32_t)&=~(uint32_t)M_FLAG_HIDDEN;
            nt_sync_light(&g_slot[i],&light);
        }else{
            int covered=!depth_push&&game_has_terrain_at(&field_areas[g_slot[i].area]);
            if(covered)RF(m,M_FLAGS,uint32_t)|=M_FLAG_HIDDEN;
            else RF(m,M_FLAGS,uint32_t)&=~(uint32_t)M_FLAG_HIDDEN;
            g_slot[i].hidden=covered;
        }
    }
    nt_light_batch_emit(&light,"frame");
    double t_light=timed?now_ms():0.0;

    /* load the nearest wanted area that is neither loaded nor drawn by the game (one per frame) */
    unsigned char loaded[NT_SLOTS];
    int free_i=nt_load_snapshot(loaded);
    for (int k = 0; k < nw; k++) {
        long wait = g_retry_at[want[k]] - g_plat_frames;   /* restored from a state, the frame */
        if (wait > 600) g_retry_at[want[k]] = 0, wait = 0;  /* counter is not: never > 10 s */
        if (loaded[want[k]] || free_i < 0 || wait > 0 || (!full&&!depth_push && game_has_terrain_at(&field_areas[want[k]])))
            continue;
        if (slot_load(&g_slot[free_i], want[k]) != 0)
            g_retry_at[want[k]] = g_plat_frames + 600;   /* failed: not again for 10 s */
        break;
    }

    if(full){
        double t_load=timed?now_ms():0.0;
        sc_frame(residency_start,residency_limit);
        if(timed){
            double t_sc=now_ms();
            if(t_sc-t0>=2.0||g_plat_frames%600==0)
                fprintf(stderr,"DVR_TRANSITION_TERRAIN_FRAME: f=%ld course=%d scene=%d total_ms=%.3f plan_ms=%.3f retire_ms=%.3f ownership_ms=%.3f light_ms=%.3f load_ms=%.3f scenery_ms=%.3f\n",
                    g_plat_frames,course,scene,t_sc-t0,t_plan-t0,t_retire-t_plan,t_ownership-t_retire,t_light-t_ownership,t_load-t_light,t_sc-t_load);
        }
        int resident=0,visible=0;
        for(int i=0;i<NT_SLOTS;i++)if(g_slot[i].area>=0&&field_areas[g_slot[i].area].course==course){
            resident++;visible+=!g_slot[i].hidden;
        }
        if(resident!=g_full_reported||g_plat_frames%600==0){
            fprintf(stderr,"DVR_WORLD_RESIDENCY: f=%ld course=%d scene=%d resident=%d wanted=%d visible_candidates=%d arena_mib=%.2f\n",
                g_plat_frames,course,scene,resident,nw,visible,pmem_arena_used()/1048576.0);
            g_full_reported=resident;
        }
    }
    if (env_int("ALBW_NEIGHBOUR_LOG", 0) >= 2 && g_plat_frames % 60 == 0) {
        /* every list-drawn (terrain) model of the scene with its world matrix (3x4 rows) */
        extern uint32_t data_0070B960[];
        char *scn = GPTR_TO(char, data_0070B960[0]);
        char *head = scn ? scn + SCENE_MODELS : NULL;
        for (char *nd = head ? RP(head, 4) : NULL; nd && nd != head; nd = RP(nd, 4)) {
            char *m = nd - 0x10;
            if (!(RF(m, M_FLAGS, uint32_t) & M_FLAG_LISTDRAW)) continue;
            const float *w = (const float *)(m + M_WORLD);
            int ours = -1;
            for (int i = 0; i < NT_SLOTS; i++)
                if (g_slot[i].area >= 0 && GPTR_TO(char, g_slot[i].model) == m) ours = g_slot[i].area;
            fprintf(stderr, "neighbours: f=%ld model %p flags %#x %s | %.2f %.2f %.2f %.2f | %.2f %.2f %.2f %.2f | %.2f %.2f %.2f %.2f\n",
                    g_plat_frames, (void *)m, RF(m, M_FLAGS, uint32_t), ours >= 0 ? field_areas[ours].archive : "game",
                    w[0], w[1], w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11]);
        }
    }
    if (env_int("ALBW_NEIGHBOUR_LOG", 0)) {
        char line[512];
        int o = snprintf(line, sizeof line, "neighbours: f=%ld zoom %.2f at %.1f %.1f scene %d want", g_plat_frames,
                         zoom, pp[0], pp[2], scene);
        for (int k = 0; k < nw && o < (int)sizeof line - 24; k++) o += snprintf(line + o, sizeof line - o, " %s", field_areas[want[k]].archive);
        o += snprintf(line + o, sizeof line - o, " | loaded");
        for (int i = 0; i < NT_SLOTS && o < (int)sizeof line - 24; i++)
            if (g_slot[i].area >= 0)
                o += snprintf(line + o, sizeof line - o, " %s%s", field_areas[g_slot[i].area].archive, g_slot[i].hidden ? "(hidden)" : "");
        fprintf(stderr, "%s\n", line);
    }
}
