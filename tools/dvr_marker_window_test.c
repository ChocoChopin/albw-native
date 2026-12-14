#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../native/render/dvr_marker_window.h"

static DvrTemporalTag tag(uint32_t owner,long frame) {
    return (DvrTemporalTag){.owner=owner,.mesh=2,.material=3,.kind=1,.frame=frame,.xyz={1,2,3}};
}

int main(void) {
    DvrMarkerWindow *w=calloc(1,sizeof *w);assert(w);
    DvrMarkerProof p,q;
    DvrTemporalTag a=tag(1,100),b=tag(9,101);
    assert(dvr_marker_window_begin(w,1));
    uint64_t epoch=w->epoch;
    assert(dvr_marker_record(w,0x1000,17,55,DVR_MARKER_CALL,&a)==1);
    assert(dvr_marker_resolve(w,0x1000,17,55,DVR_MARKER_CALL,100,&p)==1);
    assert(dvr_temporal_same(&p.tag,&a));
    assert(dvr_marker_decoded_child(w,&p,100,1,&q)==1&&q.tag.owner==a.owner);
    assert(dvr_marker_decoded_child(w,&p,100,0,&q)==0&&!q.tag.owner);
    assert(dvr_marker_resolve(w,0x2000,17,55,DVR_MARKER_CALL,100,&q)==0&&!q.tag.owner);
    assert(dvr_marker_resolve(w,0x1000,18,55,DVR_MARKER_CALL,100,&q)==0);
    assert(dvr_marker_resolve(w,0x1000,17,56,DVR_MARKER_CALL,100,&q)==0);
    assert(dvr_marker_resolve(w,0x1000,17,55,DVR_MARKER_H3D_DRAW,100,&q)==0);
    assert(dvr_marker_resolve(w,0x1000,17,55,DVR_MARKER_CALL,101,&q)==0);
    /* Do not clear an active recording window while its command words
     * can still be consumed. Same address, token, new frame/generation
     * overwrites old proof rather than letting the old frame recover it. */
    assert(!dvr_marker_window_begin(w,0)&&w->epoch==epoch);
    assert(dvr_marker_record(w,0x1000,17,56,DVR_MARKER_CALL,&b)==1);
    assert(dvr_marker_resolve(w,0x1000,17,55,DVR_MARKER_CALL,100,&q)==0);
    assert(dvr_marker_resolve(w,0x1000,17,56,DVR_MARKER_CALL,101,&q)==1&&q.tag.owner==b.owner);
    assert(w->used==1);
    /* Same-address untagged overwrite must clear old tag even if words
     * coincide; state-only operations need no scope lookup. */
    assert(dvr_marker_record(w,0x1000,17,56,DVR_MARKER_NONE,NULL)==0);
    assert(dvr_marker_resolve(w,0x1000,17,56,DVR_MARKER_CALL,101,&q)==0);
    assert(dvr_marker_record(w,0x1000,17,56,DVR_MARKER_CALL,&b)==1);
    assert(dvr_marker_record(w,0x1000,17,56,DVR_MARKER_CALL,NULL)==0);
    assert(dvr_marker_resolve(w,0x1000,17,56,DVR_MARKER_CALL,101,&q)==0);
    /* Missing command ownership, opaque copies and stale decoded parent
     * scopes cannot silently become new temporal identities. */
    assert(dvr_marker_record(w,0x1000,17,0,DVR_MARKER_CALL,&b)==-1);
    assert(dvr_marker_resolve(w,0x1000,17,56,DVR_MARKER_CALL,101,&q)==-1);
    assert(dvr_marker_window_begin(w,1)&&w->epoch==epoch+1&&w->used==0);
    assert(dvr_marker_decoded_child(w,&p,100,1,&q)==0);
    assert(dvr_marker_record(w,0x1000,17,57,DVR_MARKER_CALL,&b)==1);
    dvr_marker_window_invalidate(w);
    assert(dvr_marker_resolve(w,0x1000,17,57,DVR_MARKER_CALL,101,&q)==-1);
    assert(dvr_marker_window_begin(w,1));
    assert(dvr_marker_resolve(w,0x1000,17,57,DVR_MARKER_CALL,101,&q)==0);

    /* Force an actual probe collision chain. No candidate may be hidden
     * by bounded failure or a noncarrier overwrite in the chain. */
    uintptr_t addr=0x1000;
    unsigned bucket=dvr_marker_bucket(addr);
    uintptr_t first=addr;
    for(unsigned i=0;i<DVR_MARKER_PROBES;i++){
        while(dvr_marker_bucket(addr)!=bucket)addr+=4;
        assert(dvr_marker_record(w,addr,i+1,3,DVR_MARKER_H3D_DRAW,&a)==1);
        addr+=4;
    }
    assert(dvr_marker_record(w,first,1,3,DVR_MARKER_NONE,NULL)==0);
    assert(dvr_marker_resolve(w,first,1,3,DVR_MARKER_H3D_DRAW,100,&q)==0);
    while(dvr_marker_bucket(addr)!=bucket)addr+=4;
    assert(dvr_marker_record(w,addr,1,3,DVR_MARKER_H3D_DRAW,&a)==-1&&w->failed);
    assert(dvr_marker_resolve(w,first,1,3,DVR_MARKER_H3D_DRAW,100,&q)==-1);

    /* Synthetic mixed operation stream. Compare the exact tag seen by
     * each draw-bearing op to full tagging; state-only operations cannot
     * produce a draw and must not need a producer scope lookup. */
    assert(dvr_marker_window_begin(w,1));
    unsigned full_scopes=0,selective_scopes=0,draws=0;
    for(unsigned i=0;i<10000;i++){
        ROp op={0};
        switch(i%10){
        case 0:op.type=ROP_CALL;break;
        case 1:op.type=ROP_DRAW;break;
        case 2:op.type=ROP_EXT;op.u.ext.kind=H3D_DRAW;break;
        case 3:op.type=ROP_EXT;op.u.ext.kind=H3D_VTX;break;
        case 4:op.type=ROP_VS_FLOAT;break;
        case 5:op.type=ROP_VS_BOOL;break;
        case 6:op.type=ROP_TEXUNIT;break;
        case 7:op.type=ROP_FRAG;break;
        case 8:op.type=ROP_FL;break;
        default:op.type=ROP_FOG;break;
        }
        unsigned carrier=dvr_marker_carrier(&op);
        uintptr_t loc=0x20000+(uintptr_t)i*8;
        DvrTemporalTag t=tag(i+1,102);
        full_scopes++;
        if(carrier)selective_scopes++;
        int recorded=dvr_marker_record(w,loc,i+1,5,carrier,carrier?&t:NULL);
        assert(recorded==(carrier?1:0));
        if(carrier){
            assert(dvr_marker_resolve(w,loc,i+1,5,carrier,102,&q)==1);
            assert(!memcmp(&q.tag,&t,sizeof t));draws++;
        }
    }
    assert(full_scopes==10000&&selective_scopes==3000&&draws==3000&&w->used==3000);
    printf("marker_window PASS: selective scope lookups %u -> %u (%u draw carriers), table=%zu B; epoch/overwrite/token/generation/copy/inheritance and collision tests pass\n",
           full_scopes,selective_scopes,draws,sizeof *w);
    w->epoch=UINT64_MAX;
    assert(!dvr_marker_window_begin(w,1)&&w->failed);
    free(w);return 0;
}
