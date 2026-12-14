#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "../native/render/dvr_replay_compare.h"

static int direct(const uint8_t *a,size_t alen,const uint8_t *b,size_t blen,
                  const DvrReplayCompareSpan *s,unsigned n) {
    for(unsigned i=0;i<n;i++){
        if(s[i].a>alen||s[i].length>alen-s[i].a||s[i].b>blen||s[i].length>blen-s[i].b)return 0;
        if(s[i].length&&memcmp(a+s[i].a,b+s[i].b,s[i].length))return 0;
    }
    return 1;
}
static uint32_t rng=0x12345678;
static uint32_t next(void){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng;}

int main(void) {
    uint8_t a[1024],b[2048];
    for(unsigned i=0;i<sizeof a;i++)a[i]=(uint8_t)(13*i+7);
    memset(b,0,sizeof b);memcpy(b+64,a,sizeof a);
    DvrReplayCompareSpan s[]={{24,88,400},{0,64,400},{12,76,400},{600,664,8}};
    DvrReplayCompareStats st;
    assert(dvr_replay_compare_ranges(a,sizeof a,b,sizeof b,s,4,&st));
    assert(st.requested==1208&&st.compared==432&&st.intervals==2);
    b[64+500]^=1; /* gap must never become part of a comparison */
    assert(dvr_replay_compare_ranges(a,sizeof a,b,sizeof b,s,4,&st));
    b[64+423]^=1;
    assert(!dvr_replay_compare_ranges(a,sizeof a,b,sizeof b,s,4,&st));
    b[64+423]^=1;b[64+600]^=1;
    assert(!dvr_replay_compare_ranges(a,sizeof a,b,sizeof b,s,4,&st));
    b[64+600]^=1;
    /* Same source interval with different destination displacement: two
     * comparisons, even though their source bytes overlap completely. */
    memset(a,0,sizeof a);memset(b,0,sizeof b);
    DvrReplayCompareSpan diff[]={{0,0,128},{0,16,128}};
    assert(dvr_replay_compare_ranges(a,sizeof a,b,sizeof b,diff,2,&st));
    assert(st.requested==256&&st.compared==256&&st.intervals==2);
    b[143]=1;
    assert(!dvr_replay_compare_ranges(a,sizeof a,b,sizeof b,diff,2,&st));
    DvrReplayCompareSpan bad={UINT32_MAX,0,1};
    assert(!dvr_replay_compare_ranges(a,sizeof a,b,sizeof b,&bad,1,NULL));
    bad=(DvrReplayCompareSpan){1,0,SIZE_MAX};
    assert(!dvr_replay_compare_ranges(a,sizeof a,b,sizeof b,&bad,1,NULL));
    assert(!dvr_replay_compare_ranges(a,sizeof a,b,sizeof b,s,DVR_COMPARE_SPANS+1,NULL));
    assert(dvr_replay_compare_ranges(NULL,0,NULL,0,NULL,0,&st));

    unsigned equal=0,different=0;
    for(unsigned rep=0;rep<5000;rep++){
        memset(a,0,sizeof a);memset(b,0,sizeof b);
        if(rep%2)b[next()%sizeof b]=1;
        DvrReplayCompareSpan spans[DVR_COMPARE_SPANS];
        unsigned n=next()%(DVR_COMPARE_SPANS+1);
        for(unsigned i=0;i<n;i++){
            uint32_t off=next()%sizeof a;
            uint32_t dest=off+((next()%3)*32);
            size_t len=next()%(sizeof a-off+1);
            spans[i]=(DvrReplayCompareSpan){off,dest,len};
        }
        int l=direct(a,sizeof a,b,sizeof b,spans,n);
        int r=dvr_replay_compare_ranges(a,sizeof a,b,sizeof b,spans,n,&st);
        assert(l==r&&st.compared<=st.requested);
        if(r)equal++;else different++;
    }
    assert(equal&&different);
    printf("range_compare PASS: 5000 exact linear A/B cases (%u equal, %u different), gaps, displacement, bounds, mismatch; 1208 -> 432 bytes in overlapping fixture\n",equal,different);
    return 0;
}
