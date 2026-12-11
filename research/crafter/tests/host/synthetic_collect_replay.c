/* MIT. Public synthetic supervisor fixture; never talks to a vehicle. */
#include "vlinker_collect_supervisor.h"
#include <stdio.h>
#include <string.h>
typedef struct {uint64_t t;bool alive;unsigned setup;} sim_inner_t;
typedef struct {sim_inner_t base;unsigned scenario;bool idle;} sim_outer_t;
typedef struct {sim_outer_t base;unsigned fault,rounds,request_count,ack_count;} collect_fake_t;
static uint64_t ft(void *p){return ((collect_fake_t*)p)->base.base.t;}
static bool fa(void *p){return ((collect_fake_t*)p)->base.base.alive;}
static bool fq(void *p,uint64_t end){((collect_fake_t*)p)->base.base.t=end;return true;}
static bool frt(void *p,uint64_t *a,uint64_t *b,uint64_t *c){*a=*b=*c=ft(p);return true;}
static bool collect_fc(collect_fake_t *f,const char *c,char *out,size_t cap,uint64_t end){
    if(f->base.base.t>=end||!f->base.base.alive)return false;
    f->base.base.t+=100;
    if(strcmp(c,"VTI")==0){if(f->fault==18){f->base.base.t+=4000;return false;}snprintf(out,cap,"OK");return true;}
    f->base.base.setup=1;f->request_count++;
    if(f->fault==3){f->base.base.alive=false;return false;}
    if(f->fault==1)return false;
    f->ack_count++;snprintf(out,cap,"OK");return true;
}
static const unsigned ids[]={15,1,4,8,11,22,24,67,68,69,70,73,75};
static const unsigned char layouts[13][16]={
 {1,105,52,122,35,20,52,122,37,0,37,0,37,0,37,0},
 {1,105,39,70,100,69,5,9,49,200,18,255,18,255,33,255},
 {1,105,27,31,22,10,100,69,8,10,39,70,37,0,5,9},
 {1,105,52,122,52,122,52,122,37,0,37,0,37,0,37,0},
 {1,105,18,255,18,255,23,101,37,0,37,0,37,0,37,0},
 {1,105,100,69,100,69,23,101,37,0,37,0,37,0,37,0},
 {1,105,18,255,18,255,18,255,16,2,16,31,37,0,37,0},
 {5,60,5,60,113,255,113,255,1,105,39,70,7,100,5,9},
 {23,101,8,10,23,101,37,0,37,0,37,0,37,0,37,0},
 {16,255,16,255,16,255,16,255,37,0,37,0,37,0,37,0},
 {16,255,62,195,48,0,48,0,37,0,37,0,37,0,37,0},
 {19,27,92,10,8,120,23,101,37,0,37,0,37,0,37,0},
 {5,60,5,60,23,101,5,60,37,0,37,0,37,0,37,0}};
/* Substitute for the acquisition driver at the supervisor boundary.
 * Only fictitious values and simulated time; never links the real driver. */
vlinker_follow_result_t vlinker_follow_collect_idle_run(const vlinker_raw_io_t *io,unsigned rounds,vlinker_collect_round_t *out,size_t cap){
    vlinker_follow_result_t r={.status=VR_STOP};char reply[16];
    if(!io||!out||rounds>cap)return r;
    if(!io->command(io->ctx,"VTI",reply,sizeof reply,io->now_ms(io->ctx)+2000))return r;
    r.setup_attempted=true;
    for(unsigned k=0;k<rounds;k++){
        out[k].started_ms=io->now_ms(io->ctx);
        for(unsigned i=0;i<13;i++){
            if(!io->command(io->ctx,"SIM",reply,sizeof reply,io->now_ms(io->ctx)+2000)){
                if(io->active(io->ctx)){r.channel_closed=true;r.restored=true;r.status=VR_INVALID;}
                return r;
            }
            out[k].accepted_ms[i]=io->now_ms(io->ctx);
            out[k].groups[i].id=(uint8_t)ids[i];
            for(unsigned j=0;j<8;j++){
                unsigned f=layouts[i][2*j],a=layouts[i][2*j+1];
                out[k].groups[i].data[j*3]=(uint8_t)f;
                out[k].groups[i].data[j*3+1]=(uint8_t)a;
                out[k].groups[i].data[j*3+2]=(uint8_t)(f==37?0:f==1?48:42);
            }
            if(i==0)out[k].groups[i].data[8]=9;
        }
        out[k].finished_ms=io->now_ms(io->ctx);
    }
    r.status=VR_OK;r.channel_closed=true;r.restored=true;r.identity_ok=true;r.rounds_completed=rounds;r.groups_ok=13;
    return r;
}
typedef struct {
    collect_fake_t f;
    uint64_t permit;
    uint32_t epoch;
    bool connected,authorized,stationary,safe,verified,exclusive,ordinary_ready;
    bool fail_before_setup;
    vcs_persist_fn sink;
    void *sink_ctx;
    unsigned persists,scenario;
} replay_t;
static bool replay_gate(void *ctx,vcs_gate_t *g){
    replay_t *r=ctx;
    uint64_t now=r->f.base.base.t;
    *g=(vcs_gate_t){.now_ms=now,.permit_id=r->permit,.epoch=r->epoch,
        .stationary_checked_ms=r->scenario==17?now-1001u:now,
        .authorized=r->authorized,.stationary=r->stationary&&!(r->scenario==16&&r->f.request_count>=3),
        .safe=r->safe,
        .connected=r->connected&&r->f.base.base.alive,.verified_adapter=r->verified,
        .exclusive=r->exclusive,.ordinary_ready=r->ordinary_ready};
    return true;
}
static bool replay_sink(void *ctx,const uint8_t *buf,size_t n){
    replay_t *r=ctx;
    r->persists++;
    return r->sink(r->sink_ctx,buf,n);
}
static bool replay_command(void *ctx,const char *c,char *out,size_t cap,uint64_t end){
    replay_t *r=ctx;
    if(r->fail_before_setup&&!strcmp(c,"VTI")){
        r->fail_before_setup=false;r->f.base.base.alive=false;
        return false;
    }
    return collect_fc(&r->f,c,out,cap,end);
}
static uint64_t replay_now(void *ctx){return ft(&((replay_t*)ctx)->f);}
static bool replay_active(void *ctx){return fa(&((replay_t*)ctx)->f);}
static bool replay_quiet(void *ctx,uint64_t end){return fq(&((replay_t*)ctx)->f,end);}
static bool replay_times(void *ctx,uint64_t *a,uint64_t *b,uint64_t *c){return frt(&((replay_t*)ctx)->f,a,b,c);}
static void replay_fresh(replay_t *r,uint32_t epoch,uint64_t advance,unsigned fault){
    uint64_t now=r->f.base.base.t+advance;
    r->f=(collect_fake_t){.base={.base={.t=now,.alive=true},.scenario=49,.idle=true},
                         .fault=fault,.rounds=3};
    r->epoch=epoch;r->connected=true;
}
/* Returns 0 only for the expected supervisor behaviour. Sink receives a
 * real OCG2 record from synthetic host-only test data. */
int ocm_collect_replay_host(unsigned scenario,uint64_t run,vcs_persist_fn sink,void *sink_ctx){
    if(!sink||!run||scenario>18)return 1;
    replay_t r={.permit=run,.authorized=true,.stationary=true,.safe=true,.verified=true,
        .exclusive=true,.ordinary_ready=true,.sink=sink,.sink_ctx=sink_ctx,.scenario=scenario};
    replay_fresh(&r,1,1000,scenario==1?3u:scenario==2?1u:scenario==18?18u:0u);
    r.fail_before_setup=scenario==9;
    if(scenario==7)r.stationary=false;
    if(scenario==8)r.authorized=false;
    if(scenario==11)r.exclusive=false;
    vcs_ops_t ops={&r,replay_gate,replay_sink};
    vlinker_raw_io_t raw={&r,replay_now,replay_active,replay_command,NULL,replay_quiet,replay_times};
    vcs_t s={0};
    vlinker_collect_round_t scratch[3],latest;
    uint8_t buf[VCS_RECORD_HEADER+VCS_RECORD_ROUND*3+4];
    if(!vcs_start(&s,run,1000,scenario==12?1001:scenario==18?5000:300000,3,2,true))return 2;
    if(scenario==17)r.f.base.base.t=2000;
    if(scenario==12)r.f.base.base.t=1001;
    if(scenario==10)r.f.base.base.t=999;
    vcs_state_t st=vcs_step(&s,&ops,&raw,scratch,scenario==13?2:3,buf,sizeof buf);
    if(scenario==1||scenario==2||scenario==5||scenario==7||scenario==8||
       scenario==10||scenario==12||scenario==13||scenario>=16){
        vcs_state_t expected=(scenario==1||scenario==16)?VCS_FENCED:scenario==5?VCS_STORAGE_ERROR:VCS_STOPPED;
        unsigned persists=scenario==5?1u:0u;
        if(st!=expected||s.batches||r.persists!=persists||s.latest_valid)return 3;
        if(scenario==1||scenario==2||scenario==16){
            unsigned reads=r.f.request_count;
            replay_fresh(&r,2,2000,0);
            if(vcs_step(&s,&ops,&raw,scratch,3,buf,sizeof buf)!=expected||r.f.request_count||!reads)return 4;
        }
        if(vcs_start(&s,run+1,1000,300000,3,2,true))return 5;
        return 0;
    }
    if(scenario==11){
        if(st!=VCS_WAIT_LINK||r.f.request_count)return 6;
        r.f.base.base.t+=2000;r.exclusive=true;
        st=vcs_step(&s,&ops,&raw,scratch,3,buf,sizeof buf);
    }
    if(scenario==9){
        if(st!=VCS_WAIT_LINK||r.persists||r.f.base.base.setup)return 7;
        replay_fresh(&r,2,2000,0);
        st=vcs_step(&s,&ops,&raw,scratch,3,buf,sizeof buf);
        if(st!=VCS_READY||s.batches!=1||r.persists!=1)return 8;
        replay_fresh(&r,2,1000,0);
        st=vcs_step(&s,&ops,&raw,scratch,3,buf,sizeof buf);
        return st==VCS_DONE&&s.batches==2&&r.persists==2?0:9;
    }
    if(st!=VCS_READY||s.batches!=1||r.persists!=1||r.f.ack_count!=39)return 10;
    vcs_gate_t g;replay_gate(&r,&g);
    if(!vcs_latest(&s,&g,&latest)||latest.groups[0].id!=15)return 11;
    if(scenario==14){
        g.now_ms+=VCS_FRESH_MS+1;g.stationary_checked_ms=g.now_ms;
        if(vcs_latest(&s,&g,&latest))return 12;
        vcs_stop(&s);
        return s.state==VCS_STOPPED&&!s.latest_valid?0:13;
    }
    if(scenario==15){
        /* Back-to-back batches while the same clean link stays ready. */
        replay_fresh(&r,1,1000,0);
        st=vcs_step(&s,&ops,&raw,scratch,3,buf,sizeof buf);
        return st==VCS_DONE&&s.batches==2&&r.persists==2?0:14;
    }
    r.connected=false;r.f.base.base.t+=1000;
    st=vcs_step(&s,&ops,&raw,scratch,3,buf,sizeof buf);
    replay_gate(&r,&g);
    if(st!=VCS_WAIT_LINK||vcs_latest(&s,&g,&latest)||s.latest_valid)return 15;
    if(scenario==4){
        r.authorized=false;
        return vcs_step(&s,&ops,&raw,scratch,3,buf,sizeof buf)==VCS_STOPPED&&r.persists==1?0:16;
    }
    if(scenario==3){
        replay_fresh(&r,1,2000,0); /* old epoch must never be reused after a disconnect */
        for(unsigned k=0;k<3;k++){
            st=vcs_step(&s,&ops,&raw,scratch,3,buf,sizeof buf);
            r.f.base.base.t+=8000;
        }
        return st==VCS_STOPPED&&r.persists==1&&!r.f.request_count?0:17;
    }
    replay_fresh(&r,2,2000,0);
    if(scenario==6)r.verified=false;
    st=vcs_step(&s,&ops,&raw,scratch,3,buf,sizeof buf);
    if(scenario==6)return st==VCS_FENCED&&r.persists==1&&!r.f.request_count?0:18;
    return st==VCS_DONE&&s.batches==2&&s.attempts==2&&r.persists==2&&r.f.ack_count==39?0:19;
}
