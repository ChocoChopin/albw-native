#include "ghidra_types.h"
#include <stdint.h>
#include "roomvis_slot.h"
#include "dvr_indoor_world_ranges.h"
#include <stdio.h>
extern int albw_dvr_actor_mesh_optical(uint32_t);

extern int *DAT_001712a8;

// USA 001710CC <- EU 001710CC (Ghidra, non-matching)
// GLOBAL DAT_001712a8 int *
// GLOBAL DAT_001712ac int
// GLOBAL DAT_001712b0 int

undefined4 func_001710CC(int *param_1,int param_2)

{
  ushort uVar1;
  bool bVar2;
  int iVar3;
  uint uVar4;
  ushort *puVar6;
  int iVar7;
  int iVar8;
  
  iVar3 = param_1[0x27];
  *(undefined1 *)(param_1 + 0x27) = 0;
  iVar7 = param_1[0x23];
  /* The native mesh occlusion cache belongs to the original view. For an
   * actor selected by the VR draw pass, retain the authored node mask
   * below but do not reject it against that stale per-mesh cache. */
  if (!albw_dvr_actor_mesh_optical((uint32_t)iVar7) &&
      (*(uint *)(iVar7 + 0x164) & 0x2000000) != 0) {
    iVar8 = *DAT_001712a8;
    uVar4 = *(uint *)(iVar7 + 0x13c);
    char *buf=rv_read_buffer(GPTR_TO(char,iVar8));
    DvrWorldRangeTicket ticket=albw_dvr_indoor_world_mesh_ticket((uint32_t)iVar7);
    if(ticket.view){
      DvrWorldRangeStats stats={0};
      int result=dvr_world_refresh_ranges(buf,(uint32_t)iVar7,uVar4,ticket.view,ticket.synchronous,ticket.trace?&stats:NULL);
      if(ticket.trace){
        extern long g_plat_frames;
        fprintf(stderr,"DVR_INDOOR_WORLD_RANGE: f=%ld model=%08x idx=%u result=%d meshes=%u hidden_before=%u hidden_after=%u\n",
                g_plat_frames,(uint32_t)iVar7,uVar4,result,stats.meshes,stats.before,stats.after);
        if(result)dvr_world_trace_ranges(buf,(uint32_t)iVar7,uVar4,g_plat_frames);
      }
    }
    if (rv_cached_hidden(buf, (uint32_t)iVar7,
                         uVar4, (uint32_t)param_1[0x28])) {
      bVar2 = false;
      goto LAB_00171198;
    }
  }
  bVar2 = true;
LAB_00171198:
  puVar6 = (ushort *)(**(int **)(iVar7 + 0x20) + (uint)*(ushort *)param_1[0x24] * 0x154);
  if ((bVar2) &&
     (uVar1 = ((ushort *)param_1[0x24])[2],
     ((uint)*(byte *)(*(int *)(iVar7 + 0x28) + (uint)(uVar1 >> 3)) & 1 << (uVar1 & 7)) != 0)) {
    *(undefined1 *)(param_1 + 0x27) = 1;
    uVar1 = puVar6[0x10];
    if ((int)(char)param_1[0x21] != (int)(short)uVar1) {
      *(char *)(param_1 + 0x21) = (char)uVar1;
      param_1[0x1f] =
           (int)(short)uVar1 & 0x1fU | (uint)*(byte *)((int)param_1 + 0x85) << 5 |
           (uint)*(byte *)((int)param_1 + 0x86) << 0xd |
           (uint)*(byte *)((int)param_1 + 0x87) << 0x13 |
           (uint)((char)param_1[0x22] != '\0') << 0x1b |
           (*(byte *)((int)param_1 + 0x89) & 3) << 0x1c;
      param_1[0x1e] = param_1[0x20];
    }
  }
  if ((*puVar6 & 0x80) != 0) {
    iVar7 = *(int *)(puVar6 + 0xe);
    *(uint *)(puVar6 + 0xe) = iVar7 + 1U;
    if (1 < iVar7 + 1U) {
      puVar6[0xe] = 0;
      puVar6[0xf] = 0;
    }
    *puVar6 = *puVar6 & 0xff7f;
  }
  if (((param_2 != 0) || (((char)iVar3 == '\0' && ((char)param_1[0x27] != '\0')))) &&
     ((*puVar6 & 1) != 0)) {
    *puVar6 = *puVar6 | 0x100;
  }
                    /* WARNING: Could not recover jumptable at 0x001712a4. Too many branches */
                    /* WARNING: Treating indirect jump as call */
  return (**(code **)(*param_1 + 0x14))(param_1);
}

