/* Production translation unit, original course/stage BYAML and independent
 * pre-index first-match reference. No model allocation, GPU, or saves. */
#define main sign_registry_main
#include "dvr_sign_registry_test.c"
#undef main

static ScRecord old_record[SC_MAX_RECORDS];
static unsigned old_count,old_flagged,old_unsupported;
static uint32_t rng=0x927c231du;
static uint32_t rnd(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}

static unsigned linear_native(uint32_t model,int kind,int *area,unsigned sign_key,int tree,const float *w,unsigned *reuses){
    for(unsigned i=0;i<g_sc_count;i++){
        const ScRecord *s=g_sc_record+i;
        if(sign_key){if(s->sign_key==sign_key&&s->kind==kind)return i;continue;}
        if(s->sign_key)continue;
        if(s->source==model&&s->kind==kind&&s->seen+1==g_sc_epoch&&s->area==*area)return i;
        if(tree&&s->source==model&&s->kind==kind&&s->area>=0&&s->area<NT_SLOTS){
            const FieldArea *old=field_areas+s->area;
            int inside=old->course==g_full_course&&fabsf(w[3]-old->x)<=old->half_x+.25f&&fabsf(w[11]-old->z)<=old->half_z+.25f;
            if(dvr_tree_scenery_keep_area(s->source,s->seen,g_sc_epoch,model,s->kind==kind,inside,s->home,w)){
                *reuses+=*area!=s->area;*area=s->area;return i;
            }
        }
    }
    return g_sc_count;
}
static unsigned linear_home(const ScRecord *records,unsigned count,int area,int kind,const float *w,int seed){
    for(unsigned i=0;i<count;i++){
        const ScRecord *s=records+i;
        if(s->area!=area||s->kind!=kind)continue;
        if(seed){if(fabsf(s->home[0]-w[3])<.08f&&fabsf(s->home[2]-w[11])<.08f)return i;}
        else if(s->seen!=g_sc_epoch&&fabsf(s->home[0]-w[3])<.12f&&(s->authored||fabsf(s->home[1]-w[7])<.2f)&&fabsf(s->home[2]-w[11])<.12f)return i;
    }
    return count;
}
/* Reproduce the old authored duplicate scan over original stage records.
 * Wall predicates/resources are separately covered by the existing fixture. */
static void linear_seed(const DvrByaml *b,DvrByValue list,int a,int system){
    for(unsigned i=0;i<dby_count(b,list);i++){
        DvrByValue e=dby_at(b,list,i);
        if(e.type!=0xc1)continue;
        int type=dby_int(dby_get(b,e.value,"TYP"),-1),id=dby_int(dby_get(b,e.value,"ID"),-1);
        if((type==9)!=system)continue;
        int kind=sc_kind(sc_authored_name(g_full_course,type,id));if(kind<0)continue;
        DvrByValue flags=dby_get(b,e.value,"FLG");int conditional=dby_count(b,flags)!=4;
        for(unsigned k=0;k<dby_count(b,flags);k++)if(dby_int(dby_at(b,flags,k),-1))conditional=1;
        if(conditional){old_flagged++;continue;}
        float srt[9],world[12];
        if(!dby_floats(b,dby_get(b,e.value,"SRT"),srt,9)||!dvr_authored_matrix(srt,g_sc_origin[a],world)){old_unsupported++;continue;}
        unsigned j=linear_home(old_record,old_count,a,kind,world,1);
        if(j==old_count){assert(old_count<SC_MAX_RECORDS);ScRecord *s=old_record+old_count++;
            *s=(ScRecord){.area=a,.kind=kind,.enabled=1,.dirty=1};
            s->home[0]=world[3];s->home[1]=world[7];s->home[2]=world[11];memcpy(s->world,world,sizeof s->world);
        }
        old_record[j].authored=1;
    }
}
static void clear_records(void){
    g_sc_count=g_sc_authored_count=g_sc_flagged=g_sc_unsupported_srt=0;
    g_sc_tree_boundary_reuses=0;g_sc_course_read=-1;g_sc_wall_enabled=0;
    memset(g_sc_origin_valid,0,sizeof g_sc_origin_valid);sc_identity_clear();
    old_count=old_flagged=old_unsupported=0;
}
static unsigned original(int course){
    clear_records();g_full_course=course;sc_course_origins();unsigned areas=0;
    for(int a=0;a<NT_SLOTS;a++)if(field_areas[a].course==course){
        size_t n=0;DvrByaml b;uint8_t *bytes=sc_byaml_read(field_areas[a].archive,"stage",&n);
        assert(bytes&&g_sc_origin_valid[a]&&dby_open(&b,bytes,n));areas++;
        for(int system=1;system>=0;system--){DvrByValue l=dby_get(&b,b.root,system?"System":"Objs");
            sc_seed_records(&b,l,a,system);linear_seed(&b,l,a,system);
            assert(g_sc_count==old_count&&g_sc_authored_count==old_count);
            assert(!memcmp(g_sc_record,old_record,old_count*sizeof *old_record));
            unsigned n0=g_sc_count;sc_seed_records(&b,l,a,system);linear_seed(&b,l,a,system);assert(g_sc_count==n0&&old_count==n0);
        }
        free(bytes);
    }
    assert(g_sc_flagged==old_flagged&&g_sc_unsupported_srt==old_unsupported);
    assert(g_sc_count>0);sc_identity_sync();
    printf("Original course %d: %u areas, %u exact records, %u flagged, %u unsupported\n",course,areas,g_sc_count,g_sc_flagged,g_sc_unsupported_srt);
    return g_sc_count;
}
typedef struct {uint32_t source;int kind,area,tree,seed;unsigned sign;float w[12];} Query;
enum { QUERIES=25000 };
static Query queries[QUERIES];
static void prepare_queries(void){
    for(unsigned i=0;i<QUERIES;i++){
        ScRecord *s=g_sc_record+rnd()%g_sc_count;Query *q=queries+i;
        q->source=s->source;q->kind=s->kind;q->area=s->area;q->sign=s->sign_key;
        q->tree=!strncmp(sc_names[s->kind],"Tree",4);q->seed=(int)(rnd()&1);
        memcpy(q->w,s->world,sizeof q->w);
        switch(rnd()%8){
            case 0:q->source^=0x456789u;break;
            case 1:q->area=(q->area+1)%NT_SLOTS;break;
            case 2:q->w[3]+=.08f;q->w[11]-=.12f;break;
            case 3:q->w[7]+=.3f;break;
            case 4:q->kind=(q->kind+1)%SC_KINDS;break;
            default:break;
        }
    }
}
static volatile unsigned sink;
static void parity(void){
    prepare_queries();unsigned long long full=0,narrow=0;
    for(unsigned i=0;i<QUERIES;i++){
        const Query *q=queries+i;int a=q->area,b=a;unsigned r=g_sc_tree_boundary_reuses,rr=r;
        unsigned old=linear_native(q->source,q->kind,&a,q->sign,q->tree,q->w,&rr);
        unsigned actual=sc_find_native(q->source,q->kind,&b,q->sign,q->tree,q->w);
        assert(old==actual&&a==b&&rr==g_sc_tree_boundary_reuses);
        assert(linear_home(g_sc_record,g_sc_count,a,q->kind,q->w,q->seed)==sc_find_home(a,q->kind,q->w,q->seed));
        full+=g_sc_count;int across=q->sign||q->tree;
        const uint16_t *next=across?g_sc_kind_next:g_sc_area_kind_next;
        for(unsigned p=across?g_sc_kind_list[q->kind].first:g_sc_area_kind_list[q->area][q->kind].first;p;p=next[p-1])narrow++;
    }
    clock_t t0=clock();unsigned total=0;
    for(unsigned i=0;i<QUERIES;i++){const Query *q=queries+i;int a=q->area;unsigned r=0;total+=linear_native(q->source,q->kind,&a,q->sign,q->tree,q->w,&r);total+=linear_home(g_sc_record,g_sc_count,a,q->kind,q->w,q->seed);}
    sink=total;clock_t t1=clock();total=0;
    for(unsigned i=0;i<QUERIES;i++){const Query *q=queries+i;int a=q->area;total+=sc_find_native(q->source,q->kind,&a,q->sign,q->tree,q->w);total+=sc_find_home(a,q->kind,q->w,q->seed);}
    assert(total==sink);clock_t t2=clock();
    printf("Parity %d queries, %u records, eligible scan upper bounds %llu -> %llu; combined CPU ms %.3f -> %.3f\n",QUERIES,g_sc_count,full,narrow,1000.0*(t1-t0)/CLOCKS_PER_SEC,1000.0*(t2-t1)/CLOCKS_PER_SEC);
}
static void lifetimes(void){
    clear_records();g_full_course=0;g_sc_epoch=1;
    /* Interleaved duplicates, exact epoch wrap, cross-area boundary and sign
     * source reuse. A later exact match must not overtake an earlier one. */
    for(unsigned i=0;i<SC_MAX_RECORDS;i++){
        int area=(int)(rnd()%NT_SLOTS),kind=(int)(rnd()%SC_KINDS);
        const FieldArea *a=field_areas+area;
        ScRecord *s=g_sc_record+g_sc_count++;
        *s=(ScRecord){.area=area,.kind=kind,.source=1+rnd()%47,.seen=(rnd()&1)?UINT32_MAX:1,.authored=rnd()&1};
        s->sign_key=sc_sign_profile(kind)?1+rnd()%13:0;
        s->home[0]=a->x+(float)(rnd()%8)*.05f;s->home[1]=0;s->home[2]=a->z;
        s->world[3]=s->home[0];s->world[7]=s->home[1];s->world[11]=s->home[2];
        if(i%41==0)assert(sc_find_home(area,kind,s->world,1)==linear_home(g_sc_record,g_sc_count,area,kind,s->world,1));
    }
    parity();
    /* Course reset and slot reuse, including a restored/truncated count. */
    g_sc_count=1;g_sc_record[0]=(ScRecord){.area=0,.kind=9,.authored=1,.source=77};
    assert(sc_find_kind(9,1)==0&&sc_find_kind(0,0)==1);
    sc_identity_clear();g_sc_count=0;assert(sc_find_kind(9,0)==0);
    g_sc_record[0]=(ScRecord){.area=1,.kind=10,.authored=1};g_sc_count=1;
    assert(sc_find_kind(9,0)==1&&sc_find_kind(10,1)==0);
}
static void restore_boundary(void){
    clear_records();g_full_course=0;g_sc_epoch=1;
    /* Adjacent original FieldLight10/11 bounds share x=-32,z=-48.
     * The old area's continuously observed tree was appended first. */
    int left=find_area(0,9),right=find_area(0,10);
    float w[12]={1,0,0,-32,0,1,0,0,0,0,1,-48};
    g_sc_record[0]=(ScRecord){.area=left,.kind=9,.source=77,.seen=UINT32_MAX,.home={-32,0,-48},.authored=1};
    g_sc_record[1]=(ScRecord){.area=right,.kind=9,.source=77,.seen=0,.home={-32,0,-48},.authored=1};
    g_sc_count=2;int area=right;
    assert(sc_find_native(77,9,&area,0,1,w)==0&&area==left&&g_sc_tree_boundary_reuses==1);
    area=right;assert(sc_find_native(77,9,&area,0,0,w)==1&&area==right);
    g_full_course=1;area=right;assert(sc_find_native(77,9,&area,0,1,w)==1&&area==right);
    g_full_course=0;
    /* Save the append-only registry with a pending, as-yet-unindexed row.
     * gen_ssmap saves these native runtime .bss statics alongside records. */
    g_sc_record[2]=(ScRecord){.area=left,.kind=SC_SIGN_UPPER,.sign_key=1,.source=88};g_sc_count=3;
    static ScIdentityList saved_kind[SC_KINDS],saved_area[NT_SLOTS][SC_KINDS];
    static uint16_t saved_kn[SC_MAX_RECORDS],saved_an[SC_MAX_RECORDS];
    memcpy(old_record,g_sc_record,3*sizeof *old_record);
    memcpy(saved_kind,g_sc_kind_list,sizeof saved_kind);memcpy(saved_area,g_sc_area_kind_list,sizeof saved_area);
    memcpy(saved_kn,g_sc_kind_next,sizeof saved_kn);memcpy(saved_an,g_sc_area_kind_next,sizeof saved_an);
    unsigned indexed=g_sc_identity_count;assert(indexed==2);
    g_sc_count=0;sc_identity_clear();g_sc_record[0]=(ScRecord){.area=right,.kind=SC_RENTAL_UPPER,.sign_key=1};g_sc_count=1;
    assert(sc_find_kind(SC_SIGN_UPPER,0)==1&&sc_find_kind(SC_RENTAL_UPPER,0)==0);
    memcpy(g_sc_record,old_record,3*sizeof *old_record);g_sc_count=3;g_sc_identity_count=indexed;
    memcpy(g_sc_kind_list,saved_kind,sizeof saved_kind);memcpy(g_sc_area_kind_list,saved_area,sizeof saved_area);
    memcpy(g_sc_kind_next,saved_kn,sizeof saved_kn);memcpy(g_sc_area_kind_next,saved_an,sizeof saved_an);
    area=right;assert(sc_find_native(88,SC_SIGN_UPPER,&area,1,0,w)==2&&g_sc_identity_count==3);
    assert(sc_find_kind(SC_RENTAL_UPPER,0)==3&&sc_find_home(left,9,w,1)==0);
    area=right;assert(sc_find_native(77,9,&area,0,1,w)==0&&area==left);
}
int main(int argc,char **argv){
    assert(sign_registry_main(argc,argv)==0);
    unsigned light=original(0);g_sc_epoch=10;
    for(unsigned i=0;i<light;i++){g_sc_record[i].source=i+1;g_sc_record[i].seen=(i&1)?9:10;}parity();
    unsigned dark=original(1);g_sc_epoch=20;
    for(unsigned i=0;i<dark;i++){g_sc_record[i].source=i+1;g_sc_record[i].seen=(i&1)?19:20;}parity();
    lifetimes();restore_boundary();romfs_close();puts("PASS: original authored identities, append order, native/position parity, boundary, restore, reset and capacity");return 0;
}
