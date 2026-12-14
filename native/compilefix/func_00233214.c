/* USA/EU 00233214: original singleton destructor. Destroy the separate
 * range-array allocation before the original inline entries and locks.
 * No change to the manager object's original allocation/free contract. */
#include "ghidra_types.h"
#include "roomvis_capacity.h"

extern int func_00100950(int param_1,undefined *param_2,int param_3,int param_4);
extern void *func_0049116C(undefined4 *param_1);
extern void *func_004A1520(void *param_1);
extern undefined4 DAT_0023327c;
extern int *DAT_00233280;
extern int DAT_00233284;
extern undefined *DAT_00233288;

undefined4 *func_00233214(undefined4 *param_1)
{
  int *piVar1 = DAT_00233280;
  *param_1 = DAT_0023327c;
  if (param_1 == (undefined4 *)(uintptr_t)(uint32_t)piVar1[1]) {
    piVar1[1] = 0;
    int iVar3 = *piVar1;
    rv_destroy_extension(GPTR_TO(char,iVar3));
    func_0049116C((undefined4 *)(iVar3 + 0xb8e8));
    func_0049116C((undefined4 *)(iVar3 + 0xb8cc));
    func_00100950(iVar3 + 0x10,DAT_00233288,DAT_00233284,2);
    *piVar1 = 0;
  }
  return func_004A1520(param_1);
}
