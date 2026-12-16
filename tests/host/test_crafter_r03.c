#include "vlinker_raw_test.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct {uint64_t t;unsigned tx,rx,fc,requests;bool moving,bad_sender,fail_restore;unsigned resets;} sim_t;
static uint64_t now(void *p){return ((sim_t*)p)->t;}
static bool active(void *p){(void)p;return true;}
static bool command(void *p,const char *c,char *o,size_t cap,uint64_t end){
    sim_t *s=p; s->t++;
    if(s->t>=end)return false;
    const char *v="OK";char buf[80];
    if(!strcmp(c,"VTI"))v="vLinker FS v2.3.24";
    else if(!strcmp(c,"ATZ")){s->tx=s->rx=s->fc=0;s->resets++;v=s->fail_restore&&s->resets>1?"?":"ELM327 v2.3";}
    else if(!strcmp(c,"ATCS"))v="T:00 R:00 F:0";
    else if(!strcmp(c,"0100"))v="7E8064100983B8019";
    else if(!strcmp(c,"0904"))v="7E81013490401303734\n7E82139303630333242\n7E82241203531373600";
    else if(!strcmp(c,"010C"))v="7E804410C0C80";
    else if(!strcmp(c,"010D"))v=s->moving?"7E803410D01":"7E803410D00";
    else if(sscanf(c,"ATSH%x",&s->tx)==1){}
    else if(sscanf(c,"ATCRA%x",&s->rx)==1){}
    else if(sscanf(c,"ATFCSH%x",&s->fc)==1){}
    else if(!strcmp(c,"ATCRA"))s->rx=0;
    else if(!strcmp(c,"1A87")){
        assert(s->tx==s->fc);s->requests++;
        if(s->tx==0x796||s->tx==0x791||s->tx==0x733){
            snprintf(buf,sizeof buf,"%03X035A8701",s->bad_sender?0x798:s->rx);v=buf;
        }else v="NO DATA";
    }else if(!strncmp(c,"21",2)){
        assert(s->tx==s->fc);s->requests++;
        if(s->tx==0x796&&!strcmp(c,"217D"))v="79705617D002A38";
        else if(s->tx==0x791&&!strcmp(c,"2149"))v="4F1056149286420";
        else if(s->tx==0x733&&!strcmp(c,"2102"))v="4F3100C61020A141E28\n4F321323C46505A64";
        else {assert(s->tx==0x791||s->tx==0x733);v="NO DATA";}
    }else assert(!strncmp(c,"AT",2));
    snprintf(o,cap,"%s",v);return true;
}
int main(void){
    unsigned raw=vlinker_raw_selftest(),follow=vlinker_follow_selftest();
    printf("Existing raw selftest=%u follow selftest=%u\n",raw,follow);
    assert(!raw&&!follow);
    sim_t s={0};vlinker_raw_io_t io={.ctx=&s,.now_ms=now,.active=active,.command=command};
    vlinker_lt3_result_t r;vlinker_lt3_collect_run(&io,&r);
    printf("Body normal: restored=%d status=%d rows=%u positive=%u\n",r.restored,r.status,r.count,r.positives);
    assert(r.baseline&&r.restored&&r.status==VR_OK&&r.positives==6&&r.count==21);
    assert(r.rows[1].len==5&&r.rows[1].data[3]==42);
    s=(sim_t){.moving=true};vlinker_lt3_collect_run(&io,&r);assert(!r.baseline&&r.restored&&!s.requests);
    s=(sim_t){.bad_sender=true};vlinker_lt3_collect_run(&io,&r);assert(r.status==VR_INVALID&&r.restored&&s.requests==1);
    s=(sim_t){.fail_restore=true};vlinker_lt3_collect_run(&io,&r);assert(!r.restored&&r.status==VR_STOP);
    puts("CRAFT ER R03 host tests PASS");return 0;
}
