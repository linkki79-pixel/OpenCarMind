/* MIT. Pipe integration uses the actual C replay and USB framing. */
#include "vlinker_collect_wire.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int ocm_collect_replay_host(unsigned,uint64_t,vcs_persist_fn,void *);
typedef struct {unsigned count;uint64_t token;} sink_t;
static bool send_line(void *ctx,const char *s){
    (void)ctx;return puts(s)>=0&&fflush(stdout)==0;
}
static bool persist(void *ctx,const uint8_t *p,size_t n){
    sink_t *s=ctx;uint64_t token=++s->token;
    s->count++;
    if(!vcu_emit(p,n,token,send_line,NULL))return false;
    char line[64];vcu_ack_t a=VCU_ACK_INVALID;
    /* Bounded count for malformed/stale ACKs; actual device uses deadline. */
    for(unsigned i=0;i<4;i++){
        if(!fgets(line,sizeof line,stdin))break;
        size_t k=strcspn(line,"\r\n");line[k]=0;
        if(!strcmp(line,"STOP"))break;
        a=vcu_parse_ack(line,token,vcu_record_crc(p,n));
        if(a!=VCU_ACK_INVALID)break;
    }
    printf("OCM_COLLECT_SINK token=%016llx committed=%u\n",(unsigned long long)token,(unsigned)(a==VCU_ACK_OK));
    fflush(stdout);return a==VCU_ACK_OK;
}
int main(int argc,char **argv){
    unsigned scenario=argc>1?(unsigned)strtoul(argv[1],NULL,10):0;
    uint64_t run=argc>2?strtoull(argv[2],NULL,10):1;
    sink_t sink={.token=run<<8};
    int rc=ocm_collect_replay_host(scenario,run,persist,&sink);
    printf("OCM_COLLECT_SIM_END rc=%d simulated_only=1\n",rc);
    return rc;
}
