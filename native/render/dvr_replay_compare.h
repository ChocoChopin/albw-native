/* Exact union of byte comparisons for captured interleaved vertex ranges.
 * This is not content hashing or a resource identity test. The caller has
 * already compared layouts, constants, index bytes and basevertex. */
#ifndef ALBW_DVR_REPLAY_COMPARE_H
#define ALBW_DVR_REPLAY_COMPARE_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { DVR_COMPARE_SPANS=12 };
typedef struct { uint32_t a,b; size_t length; } DvrReplayCompareSpan;
typedef struct { uint64_t requested,compared; unsigned intervals; } DvrReplayCompareStats;

static inline int64_t dvr_compare_displacement(DvrReplayCompareSpan s) {
    return (int64_t)s.b-s.a;
}
static inline int dvr_compare_span_before(DvrReplayCompareSpan a,DvrReplayCompareSpan b) {
    int64_t d=dvr_compare_displacement(a),e=dvr_compare_displacement(b);
    return d<e||(d==e&&a.a<b.a);
}

/* Equivalent to memcmp of every original span. Merge only contiguous or
 * overlapping intervals with the same mapping from a offset to b offset;
 * never compare an unrequested gap or alias different mappings. Input
 * order is irrelevant to the equality predicate. Invalid ranges reject
 * before pointer arithmetic; zero spans compare equal. */
static inline int dvr_replay_compare_ranges(const uint8_t *a,size_t alen,
        const uint8_t *b,size_t blen,const DvrReplayCompareSpan *in,unsigned n,
        DvrReplayCompareStats *stats) {
    if(stats)*stats=(DvrReplayCompareStats){0};
    if(n>DVR_COMPARE_SPANS||(n&&(!a||!b||!in)))return 0;
    DvrReplayCompareSpan sorted[DVR_COMPARE_SPANS];
    unsigned count=0;
    for(unsigned i=0;i<n;i++){
        DvrReplayCompareSpan s=in[i];
        if(s.a>alen||s.length>alen-s.a||s.b>blen||s.length>blen-s.b)return 0;
        if(!s.length)continue;
        if(stats)stats->requested+=s.length;
        unsigned j=count++;
        while(j&&dvr_compare_span_before(s,sorted[j-1])){sorted[j]=sorted[j-1];j--;}
        sorted[j]=s;
    }
    for(unsigned i=0;i<count;){
        DvrReplayCompareSpan s=sorted[i++];
        /* Bounds checks above guarantee end arithmetic fits size_t. */
        size_t end=(size_t)s.a+s.length;
        while(i<count&&dvr_compare_displacement(s)==dvr_compare_displacement(sorted[i])&&
              sorted[i].a<=end){
            size_t next_end=(size_t)sorted[i].a+sorted[i].length;
            if(next_end>end)end=next_end;
            i++;
        }
        size_t length=end-s.a;
        if(stats){stats->compared+=length;stats->intervals++;}
        if(memcmp(a+s.a,b+s.b,length))return 0;
    }
    return 1;
}
#endif
