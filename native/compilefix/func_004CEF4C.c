/* USA 004CEF4C / EU 004CEF24. Original generated model eligibility and
 * draw-pass logic, with only the sphere-cache read changed to authenticate
 * the registered model under the visibility manager lifetime lock. */
#include "ghidra_types.h"
#include "roomvis_sphere.h"

extern int func_004ECF14(int param_1,int *param_2);
extern int func_0052FBA0(int param_1,uint param_2);
extern int func_00584150(int param_1,int *param_2);
extern int *DAT_004cf0dc;
extern float DAT_004cf0e0;
extern int *DAT_004cf0e4;

byte func_004CEF4C(int *param_1,int param_2)
{
  int *piVar1;
  int iVar2;
  uint uVar3;
  byte bVar4;
  byte bVar5;
  byte bVar6;
  int iVar7;
  byte bVar8;
  bool bVar9;

  piVar1 = DAT_004cf0dc;
  bVar8 = 0;
  if (param_1[0x16] + 1 == param_2) {
    *(char *)((int)param_1 + 0x169) = (char)param_1[0x5a];
    piVar1 = DAT_004cf0dc;
  }
  else {
    *(undefined1 *)((int)param_1 + 0x169) = 0;
  }
  param_1[0x16] = param_2;
  iVar7 = *piVar1;
  *(undefined1 *)(param_1 + 0x5a) = 0;
  if (((char)param_1[0xc] != '\0') &&
     ((iVar7 == 0 || (iVar2 = func_00584150(iVar7,(int *)param_1[0x15]), iVar2 != 0)))) {
    uVar3 = param_1[0x59];
    bVar6 = 1;
    bVar9 = (uVar3 & 0x20000000) != 0;
    if (bVar9) {
      uVar3 = param_1[0x15];
    }
    if (((bVar9 && uVar3 != 0) && iVar7 != 0) &&
       (iVar7 = func_0052FBA0(iVar7 + 0x3dbbc,*(uint *)(uVar3 + 4)), iVar7 != 0)) {
      func_004ECF14(iVar7,param_1);
    }
    if (DAT_004cf0e0 < ALBW_AS_F32(param_1[0x55])) {
      bVar4 = 1;
      if ((param_1[0x59] & 0x4000000U) != 0) {
        bVar8 = rv_sphere_hidden(GPTR_TO(char,*DAT_004cf0e4),GPTR_OF(param_1),(uint32_t)param_1[0x4f]);
        bVar4 = bVar8 ^ 1;
      }
      goto LAB_004cf060;
    }
  }
  bVar6 = 0;
  bVar4 = 1;
LAB_004cf060:
  uVar3 = 0;
  do {
    if (((bVar6 & bVar4) == 0) || ((param_1[0x59] & 1 << (uVar3 & 0xff)) != 0)) {
      bVar9 = false;
    }
    else {
      bVar9 = true;
    }
    bVar8 = *(byte *)(param_1 + 0x5a);
    bVar5 = (byte)(1 << (uVar3 & 0xff));
    uVar3 = uVar3 + 1;
    if (bVar9) {
      bVar5 = bVar5 | bVar8;
    }
    else {
      bVar5 = bVar8 & ~bVar5;
    }
    *(byte *)(param_1 + 0x5a) = bVar5;
  } while ((int)uVar3 < 7);
  if (bVar4 == 1) {
    uVar3 = param_1[0x59] & 0xfffdffff;
  }
  else {
    uVar3 = param_1[0x59] | 0x20000;
  }
  param_1[0x59] = uVar3;
  return bVar6;
}
