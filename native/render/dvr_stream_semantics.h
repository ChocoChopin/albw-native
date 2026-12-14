/* Consumer-owned draw correspondence evidence. No native draw-state recorder,
 * no addresses/ordinals as cross-tick object identity. Only retained source
 * versions and explicit authoritative semantic scope may admit a match. */
#ifndef DVR_STREAM_SEMANTICS_H
#define DVR_STREAM_SEMANTICS_H
#include "dvr_stream_gl.h"
#include "dvr_stream_state.h"
#include "dvr_command_payloads.h"

typedef struct {
    DvrRigidId id;
    uint64_t palette_layout; /* authoritative bone-to-slot identity, 0 unknown */
    unsigned world_eligible;
} DvrStreamSemanticScope;
typedef int (*DvrStreamScopeLookup)(void *,const DvrCmdLocation *,DvrStreamSemanticScope *);

typedef struct {
    DvrCmdResourceBinding binding;
    uint64_t generation;
    const void *data; /* borrowed while collecting, never retained by the record */
} DvrStreamSourceView;
typedef struct {
    DvrStreamSourceView layout,index,vertex[H3D_MAX_VBUF];
    unsigned used_vertices;
} DvrStreamGeometryView;
/* Exact shader palette read set for retained geometry. Non-matrix-aligned
 * indices are deliberately not proved by this helper. */
int dvr_stream_palette_mask(const DvrStreamState *,const DvrStreamGeometryView *,unsigned *);
/* Exactly the unnormalized attribute conversion used by the private VAO. */
int dvr_stream_geometry_attribute(const DvrStreamGeometryView *,unsigned reg,unsigned vertex,float out[4]);
typedef struct {
    uint64_t generation,source,bytes;
    uint32_t flags,w,h,encoding;
} DvrStreamTexLevelProof;
typedef struct {
    RTexUnit unit;
    DvrStreamTexLevelProof level[16];
    unsigned levels,force_linear,tex2_tc1,flipv;
    float extra_lod_bias;
} DvrStreamUVProof;

DvrStreamSemanticSet *dvr_stream_semantic_create(unsigned capacity,DvrStreamScopeLookup,void *);
void dvr_stream_semantic_destroy(DvrStreamSemanticSet *);
/* The set must not outlive the source journal. */
void dvr_stream_semantic_begin(DvrStreamSemanticSet *,const DvrCmdJournal *,const DvrCmdTick *);
void dvr_stream_semantic_end(DvrStreamSemanticSet *,int success);
/* Collector overflow or unknown geometry suppresses fractional admission;
 * neither changes the exact endpoint rendering result. */
void dvr_stream_semantic_draw(DvrStreamSemanticSet *,const DvrCmdLocation *,
    const DvrStreamState *,const ROp *,const DvrStreamGeometryView *,
    const DvrStreamUVProof uv[DVR_STREAM_UV]);

typedef struct {
    DvrStreamGlMatches view;
    DvrStreamTransformEndpoint *previous,*current;
    DvrCmdLocation *current_locations;
} DvrStreamSemanticMatches;
/* Both complete sets must remain alive during the sample. Exact resource
 * generation identity is conservative: changed generations are not treated
 * as equivalent merely because their pointers/hash/byte count agree. */
int dvr_stream_semantic_matches(const DvrStreamSemanticSet *,const DvrStreamSemanticSet *,
    const DvrCmdJournal *,const DvrCmdLease *,float max_turn_rad,float max_translation,DvrStreamSemanticMatches *);
void dvr_stream_semantic_matches_release(DvrStreamSemanticMatches *);
#endif
