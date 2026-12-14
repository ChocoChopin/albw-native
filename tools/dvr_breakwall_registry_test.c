/* Exact ROM placements/assets, production registry and flag/texture guards.
 * The native and owned relocated object graphs are controlled fixtures;
 * no game loader, renderer, actor constructor or save is invoked. */
#include "../native/runtime/neighbour_terrain.c"
#include <assert.h>

char data_00709DF8[4],data_0070C8E0[4],data_0070B728[4];
long g_plat_frames;
static const char *rom_path;
static struct {
    _Alignas(4) uint8_t scene[0x60],map[0x1b0],model[0x190],holder[12],res[0x98];
    char name[32];
} native;
static _Alignas(128) uint8_t owned[SC_HEAP_SIZE];
static size_t used;
const char *albw_rom_path(void){return rom_path;}
int dvr_visual_trace_frame(long f){(void)f;return 0;}
int albw_mem_ss_region(int i,uint8_t **base,uint32_t *size){
    if(i)return -1;*base=(uint8_t *)&native;*size=sizeof native;return 0;
}
static uint8_t *alloc(size_t n){
    size_t at=(used+127)&~(size_t)127;assert(n<=sizeof owned-at);
    used=at+n;return owned+at;
}
static uint8_t *str(const char *s){uint8_t *p=alloc(strlen(s)+1);memcpy(p,s,strlen(s)+1);return p;}
static int area(int scene){
    for(int i=0;i<NT_SLOTS;i++)if(field_areas[i].course==0&&field_areas[i].scene==scene)return i;
    assert(0);return -1;
}
static ScRecord *record(unsigned key){
    for(unsigned i=0;i<g_sc_count;i++)if(sc_wall_key(g_sc_record[i].kind)==key)return g_sc_record+i;
    assert(0);return NULL;
}
static void sample(void){sc_wall_sample_flags();sc_finish();}
static void bit(unsigned n,int yes){
    uint8_t *p=native.map+0x44+0x11c+n/8;
    if(yes)*p|=1u<<(n%8);else *p&=~(1u<<(n%8));
    sample();assert(g_sc_wall_flags_valid);
}
static void original_records(void){
    const int a=area(32);sc_course_origins();assert(g_sc_origin_valid[a]);
    size_t n=0;uint8_t *raw=sc_byaml_read("FieldLight33","stage",&n);DvrByaml b;
    assert(raw&&dby_open(&b,raw,n));DvrByValue list=dby_get(&b,b.root,"Objs");
    unsigned seen=0;
    for(unsigned i=0;i<dby_count(&b,list);i++){
        DvrByValue e=dby_at(&b,list,i);float w[12];
        unsigned key=dvr_breakwall_authored(&b,e,0,32,g_sc_origin[a],w);
        if(!key)continue;
        assert(!(seen&(1u<<key)));seen|=1u<<key;
        assert(!dvr_breakwall_authored(&b,e,1,32,g_sc_origin[a],w));
        assert(!dvr_breakwall_authored(&b,e,0,31,g_sc_origin[a],w));
        float wrong[]={0,0,95};assert(!dvr_breakwall_authored(&b,e,0,32,wrong,w));
        /* Change only the original ARG6 byte; restore the ROM buffer after
         * verifying that the exact placement no longer qualifies. */
        DvrByValue args=dby_get(&b,e.value,"ARG");
        unsigned off=args.value+4+((dby_count(&b,args)+3)&~3u)+6*4;
        assert(off+4<=n);uint8_t saved=raw[off];raw[off]^=1;
        assert(!dvr_breakwall_authored(&b,e,0,32,g_sc_origin[a],w));raw[off]=saved;
    }
    assert(seen==14);
    sc_seed_records(&b,list,a,0);unsigned before=g_sc_count;
    sc_seed_records(&b,list,a,0);assert(g_sc_count==before);
    for(unsigned key=1;key<=3;key++){
        ScRecord *s=record(key);assert(s->authored&&s->area==a&&s->enabled);
        assert(dvr_breakwall_match(key,0,s->world));
    }
    free(raw);
}
static void original_assets(void){
    for(unsigned key=1;key<=3;key++){
        const DvrBreakwall *w=dvr_breakwall(key);size_t n=0;
        uint8_t *p=sc_read_archive_checked("FieldLight33",w->name,0,key,&n);
        assert(p&&dvr_breakwall_asset(key,p,n));p[n-1]^=1;assert(!dvr_breakwall_asset(key,p,n));free(p);
        assert(!sc_read_archive_checked("FieldLight32",w->name,0,key,&n));
        assert(!sc_read_archive_checked("FieldLight33",w->name,0,key%3+1,&n));
    }
    size_t n=0;uint8_t *raw=romfs_read("World/Course/fld_o_Common.bch",&n);
    assert(dvr_breakwall_common_asset(raw,n));raw[n-1]^=1;assert(!dvr_breakwall_common_asset(raw,n));free(raw);
}
static uint8_t *textures(unsigned count,const char *const *names,unsigned named){
    uint8_t *r=alloc(0x120),*file=alloc(0x34),*c=alloc(0x30),*table=alloc(4*count);
    RSETP(r,0xc4,file);RSETP(file,0x30,c);RSETP(c,0x24,table);RF(c,0x28,uint16_t)=count;
    for(unsigned i=0;i<count;i++){
        uint8_t *t=alloc(0x20);RSETP(table,4*i,t);RSETP(t,0x1c,str(i<named?names[i]:"other"));
    }
    return r;
}
static void binding(void){
    const char *const names[]={"o_cliffA","o_cliffA_nrm","o_cliffAcave","o_cliffAcave_nrm","o_grassA","o_grassA_nrm","grassmask"};
    const char *const rock[]={"cave_br_rock","cave_br_rock_nrm"};
    const int texindex[4][3]={{0,1,-1},{2,3,-1},{4,5,-1},{5,4,6}};
    g_sc_wall_common=GPTR_OF(textures(40,names,7));
    for(unsigned key=1;key<=3;key++){
        const DvrBreakwall *w=dvr_breakwall(key);int cliff=w->nodes==2;
        uint8_t *r=cliff?alloc(0x120):textures(2,rock,2);
        const uint8_t *table=sc_wall_texture_table(cliff?g_sc_wall_common:GPTR_OF(r),cliff?40:2);assert(table);
        uint8_t *holder=alloc(12),*m=alloc(0x98),*mat=alloc(0x2c*w->materials);
        RSETP(holder,8,m);RSETP(m,0x34,mat);RF(m,0x38,uint32_t)=w->materials;RF(m,0x44,uint32_t)=w->meshes;RF(m,0x80,uint32_t)=w->nodes;
        for(int i=0;i<w->materials;i++)for(unsigned j=0;j<3;j++){
            int k=cliff?texindex[i][j]:j<2?(int)j:-1;
            if(k>=0){RSETP(mat+i*0x2c,0x1c+4*j,str(cliff?names[k]:rock[k]));RF(mat+i*0x2c,4+4*j,uint32_t)=RF(table,4*k,uint32_t);}
        }
        assert(sc_wall_bound_asset(key,GPTR_OF(r),GPTR_OF(holder)));
        uint32_t saved=RF(mat,4,uint32_t);RF(mat,4,uint32_t)=0;
        assert(!sc_wall_bound_asset(key,GPTR_OF(r),GPTR_OF(holder)));
        RF(mat,4,uint32_t)=RF(table,4,uint32_t);assert(!sc_wall_bound_asset(key,GPTR_OF(r),GPTR_OF(holder)));
        uint8_t *borrow=alloc(0x20);RSETP(borrow,0x1c,str(cliff?names[0]:rock[0]));RSETP(mat,4,borrow);
        assert(!sc_wall_bound_asset(key,GPTR_OF(r),GPTR_OF(holder)));
        RF(mat,4,uint32_t)=GPTR_OF(native.res);assert(!sc_wall_bound_asset(key,GPTR_OF(r),GPTR_OF(holder)));
        RF(mat,4,uint32_t)=saved;assert(sc_wall_bound_asset(key,GPTR_OF(r),GPTR_OF(holder)));
    }
}
#ifdef DVR_TEST_NATIVE_BINDER
/* Exercise the actual 003FC460 and original translated 00564ABC dictionary
 * lookup on relocated copies of the exact ROM data. The shader/LUT branch
 * is isolated here, and the sampler writer records its call rather than
 * sending GPU commands. This is not a real native loader or raster test. */
extern uint32_t func_003FC460(int,int,uint32_t,uint32_t);
uint32_t DAT_00564b60=0xffff;
int DAT_00564b64=0x2aaaaaab;
int func_00103CBC(char *s){return (int)strlen(s);}
int func_0010FBAC(uint32_t *a,uint32_t *b){return strcmp((char *)a,(char *)b);}
int func_003CD3DC(uint32_t *s){memset(s,0,0x84);return 0;}
static unsigned sampler_writes;
int func_003FC354(int model,uint32_t *cmd,uint32_t *state,uint32_t a3,uint32_t s0,uint32_t s1,uint32_t base,uint32_t built_for){
    (void)model;(void)cmd;(void)state;assert(s0==a3+0x10&&s1==a3+0x20&&!base&&!built_for);++sampler_writes;return 0;
}
int dvr_tree_texture_payload(uintptr_t a,uint32_t n,unsigned u,uint32_t out[3],int *kind){(void)a;(void)n;(void)u;(void)out;(void)kind;assert(0);return 0;}

static uint8_t *rom_graph(const uint8_t *raw,size_t n){
    BchFile b;assert(!bch_load(&b,raw,n)&&b.version==0x21);
    uint8_t *data=alloc(n);memcpy(data,b.data,n);
    uint32_t cont=RF(data,8,uint32_t),rel=RF(data,28,uint32_t),len=RF(data,52,uint32_t);
    assert(rel<=n&&len<=n-rel&&!(len&3));
    /* The host parser has already relocated offsets. Rebase content
     * pointers to the controlled i386 PMEM block, not GPU address words. */
    for(unsigned o=0;o<len;o+=4){
        uint32_t v=RF(raw,rel+o,uint32_t),src=v>>29,tgt=(v>>25)&15;
        if(src!=0||tgt>2)continue;
        uint32_t off=cont+((v&0x1ffffff)*(tgt==1?1:4));
        assert(off<=n-4);uint32_t p=RF(data,off,uint32_t);assert(p<n);
        RF(data,off,uint32_t)=GPTR_OF(data+p);
    }
    uint8_t *r=alloc(0x120),*f=alloc(0x34);
    RSETP(r,0xc4,f);RSETP(f,0x30,data+cont);RF(r,R_SIZE,uint32_t)=n;
    bch_free(&b);return r;
}
static void clear_textures(uint8_t *m){
    uint8_t *mat=RP(m,0x34);
    for(unsigned i=0;i<4;i++)for(unsigned j=0;j<3;j++)RF(mat+i*0x2c,4+4*j,uint32_t)=0;
}
static void binding_first_pass(void){
    size_t n=0;uint8_t *raw=romfs_read("World/Course/fld_o_Common.bch",&n);
    assert(dvr_breakwall_common_asset(raw,n));
    uint8_t *common=rom_graph(raw,n),*foreign=rom_graph(raw,n);free(raw);
    g_sc_wall_common=GPTR_OF(common);g_sc_wall_common_valid=1;
    uint32_t cf=RF(common,0xc4,uint32_t),ff=RF(foreign,0xc4,uint32_t);
    for(unsigned key=1;key<=2;key++){
        const DvrBreakwall *w=dvr_breakwall(key);
        raw=sc_read_archive_checked("FieldLight33",w->name,0,key,&n);assert(dvr_breakwall_asset(key,raw,n));
        uint8_t *r=rom_graph(raw,n);free(raw);
        uint32_t file=RF(r,0xc4,uint32_t);
        uint8_t *c=RP(GPTR_TO(char,file),0x30),*m=RP(RP(c,0),0),*mat=RP(m,0x34),*holder=alloc(12);
        RSETP(holder,8,m);
        for(unsigned i=0;i<4;i++)RF(mat+i*0x2c,0,uint32_t)=0; /* isolate texture branch */
        assert(!albw_dvr_wall_texture_file(GPTR_OF(m),file));
        /* Existing fallback with identical names but a different owned
         * file can fill all slots, yet must fail exact common ownership. */
        assert((int32_t)func_003FC460(GPTR_OF(m),file,0,0)<0);
        assert(!func_003FC460(GPTR_OF(m),ff,0,0));
        assert(!sc_wall_bound_asset(key,GPTR_OF(r),GPTR_OF(holder)));clear_textures(m);
        __atomic_store_n(&g_sc_wall_bind_res,GPTR_OF(r),__ATOMIC_RELEASE);
        assert(!albw_dvr_wall_texture_file(GPTR_OF(m),ff));
        assert(!albw_dvr_wall_texture_file(GPTR_OF(native.res),file));
        uint32_t saved=RF(mat,0x1c,uint32_t);RSETP(mat,0x1c,str("grassmask"));
        assert(!albw_dvr_wall_texture_file(GPTR_OF(m),file));RF(mat,0x1c,uint32_t)=saved;
        RF(mat,4,uint32_t)=1;assert(!albw_dvr_wall_texture_file(GPTR_OF(m),file));RF(mat,4,uint32_t)=0;
        const uint8_t *table=sc_wall_texture_table(GPTR_OF(common),40);assert(table);
        uint32_t last=RF(table,39*4,uint32_t);unsigned first=0;
        for(unsigned i=0;i<40;i++)if(sc_wall_texture_bound(table,40,RF(table,4*i,uint32_t),"o_cliffA"))first=i;
        assert(first!=39);RF(table,39*4,uint32_t)=RF(table,4*first,uint32_t);
        assert(!albw_dvr_wall_texture_file(GPTR_OF(m),file));RF(table,39*4,uint32_t)=last;
        assert(albw_dvr_wall_texture_file(GPTR_OF(m),file)==cf);
        sampler_writes=0;assert(!func_003FC460(GPTR_OF(m),file,0,0)&&sampler_writes==4);
        assert(sc_wall_bound_asset(key,GPTR_OF(r),GPTR_OF(holder)));
        assert(!func_003FC460(GPTR_OF(m),ff,0,0)&&sampler_writes==4);
        assert(sc_wall_bound_asset(key,GPTR_OF(r),GPTR_OF(holder)));
        __atomic_store_n(&g_sc_wall_bind_res,0,__ATOMIC_RELEASE);
        assert(!albw_dvr_wall_texture_file(GPTR_OF(m),file));
    }
    puts("PASS: production native binder, original common dictionary, exact first-pass ownership and four sampler calls per cliff");
}
#endif
static uint8_t *make_copy(unsigned key){
    ScRecord *s=record(key);const DvrBreakwall *w=dvr_breakwall(key);
    uint8_t *m=alloc(0x190),*mask=alloc(1),*holder=alloc(4),*mat=alloc(w->materials*0x154),*list=alloc(w->nodes*4);
    RSETP(m,0x28,mask);*mask=(1u<<w->nodes)-1;RSETP(m,0x20,holder);RSETP(holder,0,mat);
    RSETP(m,0x64,list);RF(m,0x5c,uint32_t)=w->nodes;
    for(int i=0;i<w->materials;i++)RF(mat+i*0x154,0,uint16_t)=1;
    for(int i=0;i<w->nodes;i++){
        uint8_t *instance=alloc(0x94),*mesh=alloc(0x38);RSETP(list,i*4,instance);RSETP(instance,0x90,mesh);
        RF(mesh,0,uint16_t)=i;RF(mesh,4,uint16_t)=i;
    }
    s->copy=GPTR_OF(m);s->detached=1;sc_index_copy((unsigned)(s-g_sc_record));++g_sc_copy_count;
    sc_wall_refresh(s);return mat;
}
static int mask(unsigned key){return *(uint8_t *)RP(GPTR_TO(char,record(key)->copy),0x28)&3;}
static int draw(unsigned key){return sc_candidate(record(key)->copy,NULL);}
int main(int argc,char **argv){
    assert(argc==2);rom_path=argv[1];g_sc_block=GPTR_OF(owned);
    g_full_course=0;g_sc_enabled=g_sc_authored=g_sc_wall_enabled=1;g_sc_epoch=1;g_sc_current=area(25);
    RSETP(data_00709DF8,0,native.scene);RSETP(data_0070C8E0,0,native.map);
    RF(native.scene,SM_PENDING,int8_t)=-1;RSETP(native.map,0x40,native.map+0x44);
    sample();assert(g_sc_wall_flags_valid);original_records();original_assets();binding();
#ifdef DVR_TEST_NATIVE_BINDER
    binding_first_pass();
#endif
    uint8_t *a=make_copy(1),*b=make_copy(2);make_copy(3);
    assert(mask(1)==2&&mask(2)==2&&mask(3)==1&&draw(1)&&draw(2)&&draw(3));
    bit(146,1);assert(mask(1)==1&&mask(2)==2&&draw(1)&&draw(3));
    assert(RF(a,0,uint16_t)==0x101&&RF(a,0x154,uint16_t)==1&&RF(b,0,uint16_t)==1);
    bit(147,1);bit(151,1);assert(mask(2)==1&&!draw(3));
    /* Unknown owner/pending/cross-course state must never draw a stale copy. */
    RSETP(native.map,0x40,native.map+0x48);sample();assert(!g_sc_wall_flags_valid&&!draw(1)&&!draw(2)&&!draw(3));
    RSETP(native.map,0x40,native.map+0x44);RF(native.scene,SM_PENDING,int8_t)=0;sample();assert(!draw(1));
    RF(native.scene,SM_PENDING,int8_t)=-1;RF(native.scene,SM_COURSE,int8_t)=1;sample();assert(!draw(1));
    RF(native.scene,SM_COURSE,int8_t)=0;bit(146,0);bit(147,0);bit(151,0);
    assert(mask(1)==2&&mask(2)==2&&draw(3)&&RF(a,0x154,uint16_t)==0x101);
    /* Native identity suppresses only its own resident copy this epoch. */
    strcpy(native.name,dvr_breakwall(1)->name);RSETP(native.model,0x50,native.holder);RSETP(native.holder,8,native.res);RSETP(native.res,0x84,native.name);
    memcpy(native.model+M_WORLD,record(1)->world,48);uint8_t saved[sizeof native.model];memcpy(saved,native.model,sizeof saved);
    g_sc_current=area(32);++g_sc_epoch;sc_note(GPTR_OF(native.model),1,0);sample();assert(!draw(1)&&draw(2)&&!memcmp(saved,native.model,sizeof saved));
    g_sc_current=area(25);assert(!draw(1));++g_sc_epoch;assert(draw(1));
    g_sc_wall_enabled=0;sample();assert(!draw(1)&&!draw(2)&&!draw(3));
    romfs_close();puts("PASS: exact ROM wall placements/assets, owned texture binding, native precedence, course ownership, before/after masks and rubble retirement");return 0;
}
