/* Test the actual resident callsite and exact receipt serialization.
 * Link with section GC so unrelated game symbols are not needed. */
#include "../neighbour_terrain.c"
#include <assert.h>
#include <unistd.h>

long g_plat_frames=160601;
static unsigned setters;
static int reject;
void func_004CE804(int model,int environment,int direct,int force,float blend){
    assert(!direct&&!force&&blend==0.f);
    setters++;
    if(!reject)RF(GPTR_TO(char,model),0x15c,int32_t)=environment;
}

int main(void){
    char model[NT_SLOTS][0x170]={0};
    NtSlot slots[NT_SLOTS];
    g_full_course=0;g_nt_light_id=3;
    unsetenv("ALBW_DVR_WORLD_LIGHT");
    unsetenv("ALBW_DVR_TRANSITION_PROFILE");
    NtLightBatch batch={.profile=-1};
    for(int i=0;i<NT_SLOTS;i++){
        slots[i]=(NtSlot){.area=i,.model=GPTR_OF(model[i])};
        assert(nt_sync_light(&slots[i],&batch));
        assert(RF(model[i],0x15c,int32_t)==3);
        assert(!nt_sync_light(&slots[i],&batch));
    }
    assert(setters==NT_SLOTS&&batch.count==NT_SLOTS);
    FILE *out=tmpfile();assert(out);
    int saved=dup(STDERR_FILENO);assert(saved>=0);
    assert(dup2(fileno(out),STDERR_FILENO)>=0);
    nt_light_batch_emit(&batch,"late");
    fflush(stderr);rewind(out);
    char got[256],expected[256];
    for(int i=0;i<NT_SLOTS;i++){
        snprintf(expected,sizeof expected,"DVR_WORLD_LIGHT_BIND: f=160601 area=%s old=0 new=3\n",field_areas[i].archive);
        assert(fgets(got,sizeof got,out)&&!strcmp(got,expected));
    }
    assert(!fgets(got,sizeof got,out));
    assert(dup2(saved,STDERR_FILENO)>=0);close(saved);fclose(out);
    NtLightBatch second={.profile=-1};
    g_nt_light_id=4;
    setenv("ALBW_DVR_WORLD_LIGHT","0",1);
    assert(!nt_sync_light(&slots[0],&second)&&!second.count&&setters==NT_SLOTS);
    unsetenv("ALBW_DVR_WORLD_LIGHT");
    reject=1;
    assert(!nt_sync_light(&slots[0],&second));
    assert(second.count==1&&second.change[0].old==3&&second.change[0].actual==3);
    puts("terrain light batch: exact receipts, same-environment skip, disabled binding, failed setter PASS");
    return 0;
}
