#include "../dvr_command_payloads.h"
#include <assert.h>
#include <stdio.h>

static void tokens(void) {
    unsigned compact=0, full=0;
    for (unsigned t=0;t<ROP_COUNT;t++) {
        ROp op={0},out;
        op.type=(uint16_t)t; op.unit=t==ROP_VS_FLOAT?3:0;
        if (t==ROP_VS_FLOAT) { op.u.vsf.reg=12; op.u.vsf.v[11]=3.25f; }
        size_t n=dvr_cmd_token_size(&op); assert(n && n<=sizeof op);
        DvrCmdVersion v={.kind=DVR_CMD_V_TOKEN,.data=&op,.size=n};
        memset(&out,0xff,sizeof out);
        assert(dvr_cmd_token_decode(&v,&out) && !memcmp(&op,&out,sizeof op));
        v.size=n-1; assert(!dvr_cmd_token_decode(&v,&out));
        v.size=sizeof op; assert(dvr_cmd_token_decode(&v,&out));
        compact+=(unsigned)n; full+=sizeof op;
    }
    ROp bad={.type=ROP_VS_FLOAT,.unit=17}; assert(!dvr_cmd_token_size(&bad));
    bad.type=ROP_COUNT; assert(!dvr_cmd_token_size(&bad));
    printf("native token payloads: %u op kinds, compact %u vs full %u bytes PASS\n",ROP_COUNT,compact,full);
}
static void resources(void) {
    uint8_t bytes[512]={0};
    DvrCmdResourceBinding b={.kind=DVR_CMD_RES_TEXTURE_LEVEL,.source=0x20001000,.bytes=32};
    b.u.texture.base=b.source; b.u.texture.w=b.u.texture.h=16;
    b.u.texture.level_w=b.u.texture.level_h=8;
    b.u.texture.level=1; b.u.texture.levels=2; b.u.texture.fmt=TEXFMT_ETC1;
    b.u.texture.encoding=DVR_CMD_TEX_TILED;
    DvrCmdVersion v={.kind=DVR_CMD_V_RESOURCE,.data=bytes,.size=32};
    assert(dvr_cmd_resource_size_valid(&b,&v));
    b.u.texture.level_w=16; assert(!dvr_cmd_resource_size_valid(&b,&v));
    b.u.texture.level_w=8; b.u.texture.face=1; assert(!dvr_cmd_resource_size_valid(&b,&v));
    b.u.texture.face=0; b.bytes=v.size=256; b.u.texture.encoding=DVR_CMD_TEX_RGBA8;
    assert(dvr_cmd_resource_size_valid(&b,&v));
    b.bytes=255; assert(!dvr_cmd_resource_size_valid(&b,&v));
    b=(DvrCmdResourceBinding){.kind=DVR_CMD_RES_INDEX,.source=0x20002000,.bytes=12};
    b.u.buffer.element_count=6; b.u.buffer.stride=2; b.u.buffer.index_u16=1;
    v.size=12; assert(dvr_cmd_resource_size_valid(&b,&v));
    b.u.buffer.index_u16=0; assert(!dvr_cmd_resource_size_valid(&b,&v));
    DvrCmdH3dLayout layout={0};
    b=(DvrCmdResourceBinding){.kind=DVR_CMD_RES_H3D_LAYOUT,.bytes=sizeof layout};
    v.data=&layout; v.size=sizeof layout; assert(dvr_cmd_resource_size_valid(&b,&v));
    printf("resource sizes: exact original texture levels, index widths, immutable layout PASS (binding=%zu request=%zu)\n",
           sizeof(DvrCmdResourceBinding),sizeof(DvrCmdGraphicsRequest));
}
static void draw_domain(void) {
    ROp op={.type=ROP_DRAW,.flags=R_DRAW_RECT_LAYOUT,.u.draw={.count=12,.prim=RPRIM_TRIANGLES}};
    DvrCmdDrawIssued d=dvr_cmd_draw_shape(&op);
    assert(d.domain==DVR_CMD_DRAW_RECT_LAYOUT&&dvr_cmd_draw_matches(d,d));
    DvrCmdDrawIssued forged=d;forged.domain=0;assert(!dvr_cmd_draw_matches(d,forged));
    op.flags=0;assert(!dvr_cmd_draw_matches(dvr_cmd_draw_shape(&op),d));
    op.flags=R_DRAW_RECT_LAYOUT;op.u.draw.first=1;assert(!dvr_cmd_draw_shape(&op).domain);
    op.u.draw.first=0;op.u.draw.count=7;assert(!dvr_cmd_draw_shape(&op).domain);
    op.u.draw.count=12;op.u.draw.indexed=1;assert(!dvr_cmd_draw_shape(&op).domain);
    puts("original RectDrawer command provenance PASS");
}
int main(void) { tokens(); resources(); draw_domain(); return 0; }
