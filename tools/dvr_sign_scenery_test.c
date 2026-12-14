/* Host controls on the actual generated inventory and exact source BCHs.
 * The same policy is called by the native detached scenery registry. */
#include "../native/runtime/dvr_sign_scenery_policy.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static void set_bit(uint8_t *b,int bit,int value){
    if(bit<0)return;
    if(value)b[bit/8]|=(uint8_t)(1u<<(bit%8));
    else b[bit/8]&=(uint8_t)~(1u<<(bit%8));
}

static void source_assets(const char *path){
    FILE *f=fopen(path,"rb");assert(f);
    uint8_t *ordinary=malloc(22564),*rental=malloc(24960);assert(ordinary&&rental);
    assert(fread(ordinary,1,22564,f)==22564&&fread(rental,1,24960,f)==24960&&fgetc(f)==EOF);
    fclose(f);
    assert(dvr_sign_asset_guard(277,ordinary,22564)&&dvr_sign_asset_guard(278,rental,24960));
    assert(!dvr_sign_asset_guard(277,rental,24960)&&!dvr_sign_asset_guard(278,ordinary,22564));
    assert(!dvr_sign_asset_guard(0,ordinary,22564)&&!dvr_sign_asset_guard(277,ordinary,22563));
    ordinary[112]^=1;rental[112]^=1;
    assert(!dvr_sign_asset_guard(277,ordinary,22564)&&!dvr_sign_asset_guard(278,rental,24960));
    free(ordinary);free(rental);
}

int main(int argc,char **argv){
    assert(argc==2);source_assets(argv[1]);
    assert(!strcmp(dvr_sign_asset_path(277),"World/Actor/Signboard.bch"));
    assert(!strcmp(dvr_sign_asset_path(278),"World/Actor/SignboardRental.bch"));
    assert(!dvr_sign_asset_path(0));
    assert(dvr_sign_texture_profile("Signboard",sizeof "Signboard")==277);
    assert(dvr_sign_texture_profile("SignboardRental",sizeof "SignboardRental")==278);
    assert(!dvr_sign_texture_profile("SignboardRental",sizeof "Signboard"));
    assert(!dvr_sign_texture_profile("SignboardRentalX",sizeof "SignboardRentalX"));
    assert(!dvr_sign_texture_profile("SignboardX",sizeof "SignboardX"));
    assert(!dvr_sign_texture_profile(NULL,0));
    unsigned count[2]={0},course=0,house=0;
    for(unsigned key=1;key<=DVR_SIGN_PLACEMENT_COUNT;key++){
        const DvrSignPlacement *p=dvr_sign_placement(key);assert(p);
        float w[12]={1,0,0,p->pos[0],0,1,0,p->pos[1],0,0,1,p->pos[2]};
        assert(dvr_sign_match(p->course,p->profile,w)==key);
        assert(!dvr_sign_match(p->course,p->profile==277?278:277,w));
        assert(!dvr_sign_match(2,p->profile,w));
        w[7]+=1;assert(!dvr_sign_match(p->course,p->profile,w));
        count[p->profile-277]++;
        if(p->course==0&&p->scene==26){
            assert(p->unq==54&&p->profile==277&&p->positive_bit==-1&&p->negative_bit==-1);
            assert(dvr_sign_allowed(key,NULL,NULL));house++;
        }
        if(dvr_sign_course_negative(p)){
            uint8_t events[DVR_SIGN_EVENT_BYTES]={0},flags[32]={0};
            assert(p->course==0&&p->scene==34&&p->unq==235&&p->profile==277);
            assert(!dvr_sign_allowed(key,events,NULL)&&!dvr_sign_allowed(key,NULL,NULL));
            assert(dvr_sign_allowed(key,NULL,flags));
            set_bit(events,171,1);set_bit(flags,170,1);set_bit(flags,172,1);
            assert(dvr_sign_allowed(key,events,flags));
            set_bit(flags,171,1);assert(!dvr_sign_allowed(key,NULL,flags));
            course++;continue;
        }
        assert(p->positive_bit>=-1&&p->negative_bit>=-1&&p->negative_bit<DVR_SIGN_COURSE_BIT_BASE);
        assert(dvr_sign_allowed(key,NULL,NULL)==(p->positive_bit<0&&p->negative_bit<0));
        for(int a=0;a<2;a++)for(int b=0;b<2;b++){
            uint8_t events[DVR_SIGN_EVENT_BYTES]={0},flags[32];memset(flags,0xff,sizeof flags);
            set_bit(events,p->positive_bit,a);set_bit(events,p->negative_bit,b);
            int expected=(p->positive_bit<0||a)&&(p->negative_bit<0||!b);
            assert(dvr_sign_allowed(key,events,NULL)==expected);
            assert(dvr_sign_allowed(key,events,flags)==expected);
        }
    }
    assert(count[0]==30&&count[1]==7&&course==1&&house==1);
    assert(!dvr_sign_placement(0)&&!dvr_sign_placement(DVR_SIGN_PLACEMENT_COUNT+1));
    assert(!dvr_sign_allowed(0,NULL,NULL));
    puts("PASS: exact original BCH guard, 37 sign placements, both source profiles, all predicate branches, wrong/moved identity and Link House exclusivity");
    return 0;
}
