/* MIT. Sanitizer-friendly native runner for the host-only R02 fixture. */
#include "vlinker_collect_supervisor.h"
#include <stdio.h>
#include <string.h>

int ocm_collect_replay_host(unsigned,uint64_t,vcs_persist_fn,void *);
typedef struct {unsigned calls;bool fail;} sink_t;
static bool sink(void *ctx,const uint8_t *p,size_t n){
    sink_t *s=ctx;s->calls++;
    if(n!=VCS_RECORD_HEADER+3*VCS_RECORD_ROUND+4||memcmp(p,"OCG2",4)||p[4]!=1||p[5]!=3)return false;
    return !s->fail;
}
int main(void){
    static const unsigned expected[]={2,0,0,1,1,1,1,0,0,2,0,2,0,0,1,2,0,0,0};
    unsigned fails=0;
    for(unsigned i=0;i<sizeof expected/sizeof *expected;i++){
        sink_t s={.fail=i==5};
        int rc=ocm_collect_replay_host(i,1000u+i,sink,&s);
        if(rc||s.calls!=expected[i]){printf("R02_FAIL scenario=%u rc=%d persists=%u\n",i,rc,s.calls);fails++;}
    }
    printf("R02_SUPERVISOR cases=%zu failures=%u simulated_only=1\n",sizeof expected/sizeof *expected,fails);
    return fails?1:0;
}
