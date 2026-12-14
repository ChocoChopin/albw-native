/* Read-only tree topology/ownership diagnostic. The project material audit
 * supplies the ROM reader, triangle overlap and registered field geometry.
 * Quantized position welding is diagnostic only; never modifies game data.
 * Tree material encompasses foliage and trunk, not a semantic object label. */
#define main material_audit_main
#include "dvr_material_audit.c"
#undef main
#define NT_PIECE_MAX 8.0f
#include "dvr_tree_runtime_helper.inc"
static unsigned runtime_checks;
static unsigned orphan_checks,gap_checks,gap_faces,source_only_checks,source_only_faces,crown_checks,crown_faces;


typedef struct { long long x,y,z; unsigned i; } Key;
typedef struct { unsigned a,b; unsigned kept,forward,proposed; } Edge;
typedef struct { unsigned a,b,c,kept; } Tri;
static int keycmp(const void *ap,const void *bp){
    const Key *a=ap,*b=bp;
    if(a->x!=b->x)return a->x<b->x?-1:1;
    if(a->y!=b->y)return a->y<b->y?-1:1;
    if(a->z!=b->z)return a->z<b->z?-1:1;
    return 0;
}
static int edgecmp(const void *ap,const void *bp){
    const Edge *a=ap,*b=bp;
    if(a->a!=b->a)return a->a<b->a?-1:1;
    if(a->b!=b->b)return a->b<b->b?-1:1;
    return 0;
}
static void join(unsigned *p,unsigned a,unsigned b){p[root(p,b)]=root(p,a);}
static unsigned meshes_done,canonical_done,unsupported,decode_error;
static unsigned long long cuts_total,mixed_total,source_open_total,candidate_cuts,candidate_kept,candidate_dropped,candidate_restored,candidate_removed,candidate_large;
static int tree_name(const char *s){
    return strstr(nn(s),"TreeLight")||strstr(nn(s),"TreeDark")||
           strstr(nn(s),"TreeApple")||strstr(nn(s),"TreeStump");
}
static void topology(const char *path,unsigned hash,const BchModel *md,const BchMesh *m,
                     int mi,const FieldArea *area,const float (*bone)[12],const BchFile *bf,const uint8_t *raw,size_t raw_n){
    const BchMaterial *ma=&md->materials[m->material];
    const BchAttrib *pa=bch_mesh_attr(m,BCH_ATTR_POSITION);
    unsigned nv=m->vertex_count;
    if(!pa||!nv)return;
    size_t nt=0;
    for(int s=0;s<m->submesh_count;s++){
        if(m->submeshes[s].primitive!=0||m->submeshes[s].skinning==1){
            ++unsupported;fprintf(out,"unsupported\t%s\t%08x\t%s\t%d\t%s\n",path,hash,nn(md->name),mi,nn(ma->name));return;
        }
        nt+=m->submeshes[s].index_count/3;
    }
    if(!nt)return;
    V *v=calloc(nv,sizeof *v);
    unsigned *p=malloc(nv*sizeof *p),*w=malloc(nv*sizeof *w),*id=malloc(nv*sizeof *id);
    int *owner=malloc(nv*sizeof *owner);
    Key *keys=malloc(nv*sizeof *keys);
    Box *box=calloc(nv,sizeof *box),*wbox=calloc(nv,sizeof *wbox);
    unsigned char *used=calloc(nv,1),*state=calloc(nv,1);
    Tri *tr=malloc(nt*sizeof *tr);Edge *ed=malloc(3*nt*sizeof *ed);
    if(!v||!p||!w||!id||!owner||!keys||!box||!wbox||!used||!state||!tr||!ed)exit(2);
    int valid=1;
    for(unsigned i=0;i<nv;i++){
        float a[4];bch_vertex_attr(m,pa,i,a);
        v[i]=(V){a[0]+m->position_offset[0],a[1]+m->position_offset[1],a[2]+m->position_offset[2]};
        p[i]=w[i]=i;owner[i]=-2;
    }
    size_t n=0;
    for(int si=0;si<m->submesh_count&&valid;si++){
        const BchSubMesh *s=&m->submeshes[si];
        int bi=s->skinning==2&&s->bone_count&&s->bones[0]<md->bone_count?s->bones[0]:-1;
        if(s->skinning==2&&bi<0){valid=0;break;}
        for(unsigned k=0;k<s->index_count;k++){
            unsigned i=idx(s,k);if(i>=nv){valid=0;break;}
            if(owner[i]!=-2&&owner[i]!=bi){valid=0;break;}
            if(owner[i]==-2&&bi>=0){
                V a=v[i];const float *b=bone[bi];
                v[i]=(V){b[0]*a.x+b[1]*a.y+b[2]*a.z+b[3],
                         b[4]*a.x+b[5]*a.y+b[6]*a.z+b[7],
                         b[8]*a.x+b[9]*a.y+b[10]*a.z+b[11]};
            }
            owner[i]=bi;
        }
        if(!valid)break;
        for(unsigned k=0;k+2<s->index_count;k+=3){
            unsigned a=idx(s,k),b=idx(s,k+1),c=idx(s,k+2);
            tr[n++]=(Tri){a,b,c,0};used[a]=used[b]=used[c]=1;
            join(p,a,b);join(p,a,c);join(w,a,b);join(w,a,c);
        }
    }
    if(!valid){++unsupported;fprintf(out,"unsupported\t%s\t%08x\t%s\t%d\t%s\n",path,hash,nn(md->name),mi,nn(ma->name));goto done;}
    unsigned nk=0,rawgroups=0,weldgroups=0,flatgroups=0;
    for(unsigned i=0;i<nv;i++)if(used[i]){
        V a=v[i];if(!isfinite(a.x)||!isfinite(a.y)||!isfinite(a.z)||fabsf(a.x)>1e6f||fabsf(a.y)>1e6f||fabsf(a.z)>1e6f){valid=0;break;}
        extend(&box[root(p,i)],a);
        keys[nk++]=(Key){llround(a.x*10000.0),llround(a.y*10000.0),llround(a.z*10000.0),i};
    }
    if(!valid){++unsupported;goto done;}
    qsort(keys,nk,sizeof *keys,keycmp);
    unsigned rep=0;
    for(unsigned k=0;k<nk;k++){
        if(!k||keycmp(&keys[k-1],&keys[k]))rep=keys[k].i;
        id[keys[k].i]=rep;join(w,rep,keys[k].i);
    }
    for(unsigned i=0;i<nv;i++)if(used[i])extend(&wbox[root(w,i)],v[i]);
    for(unsigned i=0;i<nv;i++){
        rawgroups+=box[i].used!=0;
        if(wbox[i].used){
            ++weldgroups;
            flatgroups+=wbox[i].hi.y-wbox[i].lo.y<.02f;
        }
    }
    if(area){
        uint8_t *actual=malloc(raw_n),*expected=malloc(raw_n);
        if(!actual||!expected)exit(2);
        memcpy(actual,raw,raw_n);memcpy(expected,raw,raw_n);
        int expected_kept=0,expected_drop=0,actual_kept=0;
        for(int si=0;si<m->submesh_count;si++){
            const BchSubMesh *sm=&m->submeshes[si];
            uint8_t *ix=expected+(sm->indices-bf->data);
            for(unsigned k=0;k+2<sm->index_count;k+=3){
                unsigned v=idx(sm,k);Box W=wbox[root(w,v)];
                int retain=fabsf((W.lo.x+W.hi.x)*.5f)<=area->half_x&&fabsf((W.lo.z+W.hi.z)*.5f)<=area->half_z;
                if(retain){expected_kept++;continue;}
                for(unsigned j=k+1;j<=k+2;j++){
                    if(sm->index_16bit){ix[2*j]=(uint8_t)v;ix[2*j+1]=(uint8_t)(v>>8);}
                    else ix[j]=(uint8_t)v;
                }
                expected_drop++;
            }
        }
        int cut=nt_clip_tree(actual,raw_n,bf,md,m,pa,bone,area,&actual_kept);
        if(!nt_tree_material(md,m)||cut!=expected_drop||actual_kept!=expected_kept||memcmp(actual,expected,raw_n)){
            fprintf(stderr,"FAIL runtime bytes %s mesh %d expected %d/%d got %d/%d\n",path,mi,expected_kept,expected_drop,actual_kept,cut);
            exit(3);
        }
        runtime_checks++;
        const NtOrphanRule *orphan=nt_orphan_rule(raw,raw_n,area);
        const NtOrphanRule *gap=nt_gap_rule(raw,raw_n,area);
        const NtOrphanRule *source_only=nt_find_recovery_rule(raw,raw_n,area,nt_source_only_rules,sizeof nt_source_only_rules/sizeof *nt_source_only_rules);
        const NtOrphanRule *crown=nt_find_recovery_rule(raw,raw_n,area,nt_crown_rules,sizeof nt_crown_rules/sizeof *nt_crown_rules);
        if((orphan!=NULL)+(gap!=NULL)+(source_only!=NULL)>1)exit(3);
        const NtOrphanRule *rules[]={orphan,gap,source_only,crown};
        for(unsigned rule=0;rule<sizeof rules/sizeof *rules;rule++){
            orphan=rules[rule];
            if(!orphan||(unsigned)mi!=orphan->mesh||strcmp(md->name,orphan->model))continue;
            /* Base clipping was independently verified above. Verify the
             * production restoration changes only its specified triplets. */
            unsigned restored=0,ordinal=0;
            for(int si=0;si<m->submesh_count;si++){
                const BchSubMesh *sm=&m->submeshes[si];
                size_t width=sm->index_16bit?2:1;
                uint8_t *ix=expected+(sm->indices-bf->data);
                for(unsigned k=0;k<sm->index_count;k+=3,ordinal++){
                    for(unsigned j=0;j<orphan->count;j++){
                        if(ordinal<orphan->ranges[j].first||ordinal>=orphan->ranges[j].end)continue;
                        memcpy(ix+k*width,sm->indices+k*width,3*width);
                        restored++;
                    }
                }
            }
            /* A failed preflight must not touch even earlier triplets. */
            NtOrphanRule bad=*orphan;bad.faces++;
            uint8_t *before=malloc(raw_n);
            if(!before)exit(2);
            memcpy(before,actual,raw_n);
            if(nt_restore_orphan(actual,raw_n,bf,m,&bad)!=0||memcmp(actual,before,raw_n))exit(3);
            free(before);
            if(restored!=orphan->faces||
               nt_restore_orphan(actual,raw_n,bf,m,orphan)!=(int)orphan->faces||
               memcmp(actual,expected,raw_n)){
                fprintf(stderr,"FAIL orphan restore %s mesh %d\n",path,mi);
                exit(3);
            }
            if(rule==3){crown_checks++;crown_faces+=restored;}
            else if(rule==2){source_only_checks++;source_only_faces+=restored;}
            else if(rule==1){gap_checks++;gap_faces+=restored;}else orphan_checks++;
            fprintf(stderr,"EXACT_%s_BYTE_CHECK: %s mesh %d restored=%u\n",rule==3?"CROWN":rule==2?"SOURCE_ONLY":rule==1?"GAP":"ORPHAN",path,mi,restored);
        }
        free(actual);free(expected);
    }
    size_t ne=0;unsigned kept=0,dropped=0,deg=0,newkept=0,newdrop=0,restored=0,removed=0,large=0;
    float maxspan=0;
    for(unsigned i=0;i<nv;i++)if(wbox[i].used){
        Box b=wbox[i];float span=fmaxf(b.hi.x-b.lo.x,b.hi.z-b.lo.z);
        maxspan=fmaxf(maxspan,span);large+=span>8.f;
    }
    double up=0,down=0,side=0,total=0;
    for(size_t k=0;k<n;k++){
        Tri *t=&tr[k];V q[3]={v[t->a],v[t->b],v[t->c]};
        V a=q[0],b=q[1],c=q[2];
        float ar=area2(a,b,c);
        if(ar<1e-7f){++deg;continue;}
        double ny=((double)(b.z-a.z)*(c.x-a.x)-(double)(b.x-a.x)*(c.z-a.z))/ar;
        total+=ar;
        if(ny>.6)up+=ar;else if(ny<-.6)down+=ar;else side+=ar;
        Box B=box[root(p,t->a)];int keep=1;
        if(area){
            if(B.hi.x-B.lo.x<=8&&B.hi.z-B.lo.z<=8){
                keep=fabsf((B.lo.x+B.hi.x)*.5f)<=area->half_x&&fabsf((B.lo.z+B.hi.z)*.5f)<=area->half_z;
            }else keep=overlaps(q,area->half_x,area->half_z);
        }
        t->kept=keep;kept+=keep;dropped+=!keep;
        Box W=wbox[root(w,t->a)];
        int proposed=!area||(fabsf((W.lo.x+W.hi.x)*.5f)<=area->half_x&&fabsf((W.lo.z+W.hi.z)*.5f)<=area->half_z);
        newkept+=proposed;newdrop+=!proposed;restored+=proposed&&!keep;removed+=keep&&!proposed;
        state[root(w,t->a)]|=keep?1:2;
        unsigned z[3]={id[t->a],id[t->b],id[t->c]};
        for(int e=0;e<3;e++){
            unsigned x=z[e],y=z[(e+1)%3];if(x==y)continue;
            ed[ne++]=(Edge){x<y?x:y,x<y?y:x,keep,x<y,proposed};
        }
    }
    unsigned mixed=0;
    for(unsigned i=0;i<nv;i++)if(state[i]==3){
        ++mixed;Box B=wbox[i];
        fprintf(out,"mixed\t%s\t%08x\t%s\t%d\t%s\t%u\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\n",
            path,hash,nn(md->name),mi,nn(ma->name),i,B.lo.x,B.lo.y,B.lo.z,B.hi.x,B.hi.y,B.hi.z);
    }
    qsort(ed,ne,sizeof *ed,edgecmp);
    unsigned open=0,newopen=0,nonmanifold=0,samewind=0,retainedopen=0,proposedopen=0;
    for(size_t i=0,j;i<ne;i=j){
        unsigned k=ed[i].kept,f=ed[i].forward,pk=ed[i].proposed;
        for(j=i+1;j<ne&&!edgecmp(&ed[i],&ed[j]);j++){k+=ed[j].kept;f+=ed[j].forward;pk+=ed[j].proposed;}
        unsigned count=(unsigned)(j-i);
        open+=count==1;nonmanifold+=count>2;retainedopen+=k==1;
        samewind+=count==2&&(f==0||f==2);
        /* Only unambiguous two-face source edges with one surviving face. */
        newopen+=count==2&&k==1;proposedopen+=count==2&&pk==1;
    }
    fprintf(out,"mesh\t%s\t%08x\t%s\t%d\t%s\t%d\t%u\t%u\t%zu\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%.6f\t%.6f\t%.6f\t%u\t%u\t%u\n",
        path,hash,nn(md->name),mi,nn(ma->name),area!=NULL,nv,nk,n,deg,rawgroups,weldgroups,flatgroups,mixed,
        kept,dropped,open,retainedopen,newopen,nonmanifold,total?up/total:0,total?down/total:0,total?side/total:0,ma->cull,ma->depth_test,ma->depth_write);
    ++meshes_done;
    if(area){
        ++canonical_done;cuts_total+=newopen;mixed_total+=mixed;source_open_total+=open;
        candidate_cuts+=proposedopen;candidate_kept+=newkept;candidate_dropped+=newdrop;
        candidate_restored+=restored;candidate_removed+=removed;candidate_large+=large;
        fprintf(out,"candidate\t%s\t%s\t%d\t%s\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%.4f\n",
           path,nn(md->name),mi,nn(ma->name),newopen,proposedopen,newkept,newdrop,restored,removed,large,maxspan);
    }
done:
    free(v);free(p);free(w);free(id);free(owner);free(keys);free(box);free(wbox);free(used);free(state);free(tr);free(ed);
}
static void inspect(const char *path,unsigned hash,const uint8_t *buf,size_t n){
    if(!bch_is(buf,n))return;
    BchFile f={0};if(bch_load(&f,buf,n)){++decode_error;bch_free(&f);return;}
    for(int i=0;i<f.model_count;i++){
        BchModel *m=&f.models[i];const FieldArea *a=find_area(path,m->name);
        float (*bone)[12]=calloc((size_t)m->bone_count+1,sizeof *bone);if(!bone)exit(2);
        bch_bone_world(m,bone);
        for(int j=0;j<m->mesh_count;j++){
            BchMesh *me=&m->meshes[j];
            if(me->material<m->material_count&&tree_name(m->materials[me->material].name))topology(path,hash,m,me,j,a,bone,&f,buf,n);
        }
        free(bone);
    }
    bch_free(&f);
}
int main(int argc,char **argv){
    int focused=argc==4&&!strcmp(argv[3],"--fieldlight9-only");
    if(argc!=3&&!focused)return 2;
    if(romfs_open(argv[1]))return 1;
    out=fopen(argv[2],"wb");if(!out)return 1;
    fputs("# mesh: archive hash model mesh material canonical vertices used_vertices triangles degenerate raw_components welded_components flat_y_components mixed_ownership_groups kept dropped source_open_edges retained_open_edges new_open_edges nonmanifold_edges up_area_fraction down_area_fraction side_area_fraction cull depth_test depth_write\n# mixed: archive hash model mesh material group local_min_xyz local_max_xyz\n# weld grid 0.0001 world units; source open edges include authored intentional seams; no raster proof.\n",out);
    for(size_t i=0;i<romfs_count();i++){
        const RomfsFile *f=romfs_file(i);
        if(focused&&strcmp(f->path,"Archive/FieldLight9.szs"))continue;
        if(!suffix(f->path,".bch")&&!(strstr(f->path,"Archive/")==f->path&&suffix(f->path,".szs")))continue;
        size_t n=0;uint8_t *b=romfs_read(f->path,&n);if(!b)continue;
        if(suffix(f->path,".bch"))inspect(f->path,0,b,n);
        else {
            size_t dn=0;uint8_t *d=yaz0_decompress_alloc(b,n,&dn);
            Sarc s={0};if(!sarc_open(&s,d?d:b,d?dn:n)){
                for(size_t j=0;j<s.count;j++)inspect(f->path,s.files[j].hash,s.files[j].data,s.files[j].size);
                sarc_close(&s);
            }
            free(d);
        }
        free(b);
    }
    fclose(out);romfs_close();
    printf("tree_meshes=%u canonical=%u unsupported=%u decode_errors=%u mixed_ownership_groups=%llu new_open_edges=%llu original_open_edges=%llu\n",
        meshes_done,canonical_done,unsupported,decode_error,mixed_total,cuts_total,source_open_total);
    printf("candidate_new_open=%llu kept=%llu dropped=%llu restored=%llu removed=%llu components_over_8_units=%llu\n",candidate_cuts,candidate_kept,candidate_dropped,candidate_restored,candidate_removed,candidate_large);
    printf("EXACT_RUNTIME_BYTE_CHECKS=%u\n",runtime_checks);
    printf("EXACT_ORPHAN_BYTE_CHECKS=%u\n",orphan_checks);
    printf("EXACT_GAP_BYTE_CHECKS=%u faces=%u\n",gap_checks,gap_faces);
    printf("EXACT_SOURCE_ONLY_BYTE_CHECKS=%u faces=%u\n",source_only_checks,source_only_faces);
    printf("EXACT_CROWN_BYTE_CHECKS=%u faces=%u\n",crown_checks,crown_faces);
    if(focused)return !(runtime_checks==1&&candidate_cuts==0&&orphan_checks==0&&gap_checks==0&&source_only_checks==1&&source_only_faces==48&&crown_checks==1&&crown_faces==224);
    if(runtime_checks!=41||candidate_cuts!=0||orphan_checks!=2||gap_checks!=6||gap_faces!=2201||source_only_checks!=3||source_only_faces!=805||crown_checks!=1||crown_faces!=224)return 3;
    return 0;
}
