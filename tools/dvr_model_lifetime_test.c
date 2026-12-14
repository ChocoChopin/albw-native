#include "dvr_model_lifetime.h"
#include <assert.h>
#include <stdio.h>
static DvrModelLifetime s;
int main(void) {
    assert(!dvr_model_lifetime_lookup(&s,0x1000,0x2000));
    uint64_t a=dvr_model_lifetime_register(&s,0x1000,0x2000);
    assert(a && dvr_model_lifetime_lookup(&s,0x1000,0x2000)==a);
    assert(!dvr_model_lifetime_lookup(&s,0x1000,0x2004));
    dvr_model_lifetime_retire(&s,0x1000);assert(!dvr_model_lifetime_lookup(&s,0x1000,0x2000));
    uint64_t b=dvr_model_lifetime_register(&s,0x1000,0x2000);assert(b>a);
    uint64_t c=dvr_model_lifetime_register(&s,0x1000,0x2004);assert(c>b&&!dvr_model_lifetime_lookup(&s,0x1000,0x2000));
    dvr_model_lifetime_reset(&s);assert(!dvr_model_lifetime_lookup(&s,0x1000,0x2004));
    uint64_t d=dvr_model_lifetime_register(&s,0x1000,0x2004);assert(d>c);
    unsigned n=0;
    for(unsigned k=1;k<=100000;k++) {
        uint32_t node=k*4+0x10000, owner=k*8+0x20000;
        uint64_t gen=dvr_model_lifetime_register(&s,node,owner);
        if(gen){n++;assert(dvr_model_lifetime_lookup(&s,node,owner)==gen);}
        dvr_model_lifetime_retire(&s,node);assert(!dvr_model_lifetime_lookup(&s,node,owner));
    }
    assert(n==100000);
    s.serial=UINT64_MAX;assert(!dvr_model_lifetime_register(&s,0x1004,0x2004));
    printf("native lifetime proof: %u registrations, retire/reuse/reset/owner mismatch and wrap rejection PASS\n",n);
    return 0;
}
