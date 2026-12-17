#include "vlinker_raw_test.h"
#include "crafter_autostart.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef struct {uint64_t t;unsigned tx,rx,fc,requests;bool moving,bad_sender,fail_restore,wrong_identity,deny,bad_esp,move_after_esp;unsigned resets,claims;} sim_t;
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
    else if(!strcmp(c,"0904"))v=s->wrong_identity?"NO DATA":"7E81013490401303734\n7E82139303630333242\n7E82241203531373600";
    else if(!strcmp(c,"010C"))v="7E804410C0C80";
    else if(!strcmp(c,"010D"))v=s->moving?"7E803410D01":"7E803410D00";
    else if(sscanf(c,"ATSH%x",&s->tx)==1){}
    else if(sscanf(c,"ATCRA%x",&s->rx)==1){}
    else if(sscanf(c,"ATFCSH%x",&s->fc)==1){}
    else if(!strcmp(c,"ATCRA"))s->rx=0;
    else if(!strcmp(c,"1A87")){
        assert(s->tx==s->fc);s->requests++;
        if(s->tx==0x784&&s->bad_esp){v="785035B8701";if(s->move_after_esp)s->moving=true;}
        else if(s->tx==0x796||s->tx==0x791||s->tx==0x733||s->tx==0x7e1||s->tx==0x792){
            snprintf(buf,sizeof buf,"%03X035A8701",s->bad_sender?0x798:s->rx);v=buf;
        }else v="NO DATA";
    }else if(!strncmp(c,"21",2)){
        assert(s->tx==s->fc);s->requests++;
        if(s->tx==0x796&&!strcmp(c,"217D"))v="79705617D002A38";
        else if(s->tx==0x791&&!strcmp(c,"2149"))v="4F1056149286420";
        else if(s->tx==0x733&&!strcmp(c,"2102"))v="4F3100C61020A141E28\n4F321323C46505A64";
        else if(s->tx==0x7e1&&!strcmp(c,"2102"))v="7E90461020102";
        else if(s->tx==0x792&&!strcmp(c,"2103"))v="7930461030001";
        else {assert(s->tx==0x791||s->tx==0x733||s->tx==0x7e1||s->tx==0x792);v="NO DATA";}
    }else assert(!strncmp(c,"AT",2));
    snprintf(o,cap,"%s",v);return true;
}
static bool claim(void *p){sim_t *s=p;assert(!s->requests);s->claims++;return !s->deny;}
static void test_auto(void){
    crafter_auto_t a;
    crafter_auto_init(&a,1000);
    for(unsigned t=1000;t<9000;t+=1000)assert(!crafter_auto_step(&a,t,true,0,true,800,true));
    assert(crafter_auto_step(&a,9000,true,0,true,800,true));
    assert(!crafter_auto_step(&a,10000,true,0,true,800,true));
    crafter_auto_init(&a,1000);
    assert(!crafter_auto_step(&a,1000,true,0,true,800,true));
    assert(!crafter_auto_step(&a,2000,true,1,true,800,true)&&a.closed);
    for(unsigned t=3000;t<17000;t+=1000)assert(!crafter_auto_step(&a,t,true,0,true,800,true));
    crafter_auto_init(&a,1000);
    for(unsigned t=1000;t<10000;t+=1000)assert(!crafter_auto_step(&a,t,false,0,true,800,true));
    assert(!a.closed);
    assert(!crafter_auto_step(&a,62000,true,0,true,800,true)&&a.closed);
    crafter_auto_init(&a,1000);
    for(unsigned t=1000;t<10000;t+=1000)assert(!crafter_auto_step(&a,t,true,0,true,0,true));
    for(unsigned t=10000;t<18000;t+=1000)assert(!crafter_auto_step(&a,t,true,0,true,800,false));
    assert(!crafter_auto_step(&a,18000,true,0,true,800,true));
    assert(!crafter_auto_step(&a,25000,true,0,true,800,true));
    assert(!crafter_auto_step(&a,26000,true,0,true,800,true));
    for(unsigned t=27000;t<33000;t+=1000)assert(!crafter_auto_step(&a,t,true,0,true,800,true));
    assert(crafter_auto_step(&a,33000,true,0,true,800,true));
}
static void test_r05(void){
    crafter_auto_t a;
    crafter_auto_init(&a,1000);
    /* Short initial session, reconnect within original window; interleaved
       speed and RPM queries model ordinary polling without same-row updates. */
    assert(!crafter_auto_observe(&a,1000,true,0,1000,true,850,1000,true));
    crafter_auto_link_reset(&a);
    unsigned queued=0;
    for(uint32_t t=5000;t<20000;t+=400){
        uint32_t speed=t-(t%800),rpm=t-((t+400)%800);
        queued+=crafter_auto_observe(&a,t,true,0,speed,true,850,rpm,true);
    }
    assert(queued==1&&a.reason==CA_QUEUED);
    crafter_auto_init(&a,1000);
    for(uint32_t t=1000;t<20000;t+=400)
        assert(!crafter_auto_observe(&a,t,true,0,1000,true,850,1000,true));
    assert(!a.closed);
    assert(!crafter_auto_observe(&a,20000,true,2,20000,false,0,0,true)&&a.reason==CA_MOTION&&a.closed);
    crafter_auto_link_reset(&a);
    assert(!crafter_auto_observe(&a,21000,true,0,21000,true,850,21000,true));
}
int main(void){
    test_r05();
    test_auto();
    unsigned raw=vlinker_raw_selftest(),follow=vlinker_follow_selftest();
    printf("Existing raw selftest=%u follow selftest=%u\n",raw,follow);
    assert(!raw&&!follow);
    sim_t s={0};vlinker_raw_io_t io={.ctx=&s,.now_ms=now,.active=active,.command=command};
    vlinker_lt3_result_t r;vlinker_lt3_collect_run(&io,&r);
    printf("Body normal: restored=%d status=%d rows=%u positive=%u\n",r.restored,r.status,r.count,r.positives);
    assert(r.baseline&&r.restored&&r.status==VR_OK&&r.positives==10&&r.count==34);
    assert(r.rows[1].len==5&&r.rows[1].data[3]==42);
    s=(sim_t){.moving=true};vlinker_lt3_collect_run(&io,&r);assert(!r.baseline&&r.restored&&!s.requests);
    s=(sim_t){.bad_sender=true};vlinker_lt3_collect_run(&io,&r);assert(r.status==VR_INVALID&&r.restored&&s.requests==1);
    s=(sim_t){.fail_restore=true};vlinker_lt3_collect_run(&io,&r);assert(!r.restored&&r.status==VR_STOP);
    s=(sim_t){.deny=true};vlinker_lt3_collect_guarded_run(&io,&r,claim);
    assert(r.baseline&&r.restored&&s.claims==1&&!s.requests&&r.status==VR_STOP);
    s=(sim_t){.wrong_identity=true};vlinker_lt3_collect_guarded_run(&io,&r,claim);
    assert(!r.baseline&&r.restored&&!s.claims&&!s.requests);
    s=(sim_t){.moving=true};vlinker_lt3_collect_guarded_run(&io,&r,claim);
    assert(!r.baseline&&r.restored&&!s.claims&&!s.requests);
    s=(sim_t){0};vlinker_lt3_collect_guarded_run(&io,&r,claim);
    assert(r.baseline&&r.restored&&s.claims==1&&s.requests==34&&r.status==VR_OK);
    s=(sim_t){.bad_esp=true};vlinker_lt3_collect_run(&io,&r);
    assert(r.restored&&r.status==VR_INVALID&&r.count==34&&r.positives==10&&s.resets==3);
    s=(sim_t){.bad_esp=true,.move_after_esp=true};vlinker_lt3_collect_run(&io,&r);
    assert(r.restored&&r.parked_lost&&r.count<34);
    puts("CRAFTER R07 host tests PASS");return 0;
}
