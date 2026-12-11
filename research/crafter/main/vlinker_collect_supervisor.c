/* MIT. Recovery and journal boundary for the read-only collector. */
#include "vlinker_collect_supervisor.h"
#include <string.h>

static const uint8_t group_ids[VLINKER_GROUP_COUNT]={15,1,4,8,11,22,24,67,68,69,70,73,75};
static void put(uint8_t **p,uint64_t v,unsigned n){
    for(unsigned i=0;i<n;i++){*(*p)++=(uint8_t)v;v>>=8;}
}
static uint32_t crc32(const uint8_t *p,size_t n){
    uint32_t crc=UINT32_MAX;
    for(size_t i=0;i<n;i++){
        crc^=p[i];
        for(unsigned b=0;b<8;b++)crc=(crc>>1)^(0xedb88320u&(0u-(crc&1u)));
    }
    return ~crc;
}
size_t vcs_encode(uint8_t *buf,size_t cap,uint64_t run,uint32_t batch,uint32_t epoch,
                  uint64_t completed,bool sim,const vlinker_collect_round_t *r,unsigned n){
    if(!buf||!r||!run||!batch||!epoch||!n||n>VLINKER_COLLECT_MAX_ROUNDS)return 0;
    size_t size=VCS_RECORD_HEADER+VCS_RECORD_ROUND*n+4u;
    if(cap<size)return 0;
    for(unsigned k=0;k<n;k++){
        if(r[k].finished_ms<r[k].started_ms||r[k].finished_ms>completed||
           r[k].finished_ms-r[k].started_ms>=10000u||
           (k&&r[k].started_ms<r[k-1].finished_ms))return 0;
        for(unsigned i=0;i<VLINKER_GROUP_COUNT;i++)
            if(r[k].groups[i].id!=group_ids[i]||
               r[k].accepted_ms[i]<r[k].started_ms||r[k].accepted_ms[i]>r[k].finished_ms||
               (i&&r[k].accepted_ms[i]<=r[k].accepted_ms[i-1]))return 0;
    }
    uint8_t *p=buf;
    memcpy(p,"OCG2",4);p+=4;
    put(&p,sim?1:0,1);put(&p,n,1);put(&p,0,2);
    put(&p,run,8);put(&p,batch,4);put(&p,epoch,4);put(&p,completed,8);
    for(unsigned k=0;k<n;k++){
        put(&p,r[k].started_ms,8);put(&p,r[k].finished_ms,8);
        for(unsigned i=0;i<VLINKER_GROUP_COUNT;i++){
            put(&p,r[k].groups[i].id,1);put(&p,r[k].accepted_ms[i],8);
            memcpy(p,r[k].groups[i].data,24);p+=24;
        }
    }
    put(&p,crc32(buf,(size_t)(p-buf)),4);
    return (size_t)(p-buf)==size?size:0;
}
static bool terminal(vcs_state_t s){return s==VCS_IDLE||s>=VCS_DONE;}
static vcs_state_t halt(vcs_t *s,vcs_state_t st){
    s->state=st;s->latest_valid=false;memset(&s->latest,0,sizeof s->latest);return st;
}
bool vcs_start(vcs_t *s,uint64_t permit,uint64_t now,uint64_t until,unsigned rounds,
               unsigned batches,bool sim){
    if(!s||!permit||until<=now||until-now>3600000u||!rounds||
       rounds>VLINKER_COLLECT_MAX_ROUNDS||!batches||batches>VCS_MAX_BATCHES)return false;
    /* A fenced supervisor must be discarded only by a separately authorized
       recovery owner. START on the same state object cannot clear a fence. */
    if(s->state!=VCS_IDLE)return false;
    *s=(vcs_t){.state=VCS_READY,.permit_id=permit,.lease_until_ms=until,.last_clock_ms=now,
               .next_due_ms=now,.rounds=rounds,.max_batches=batches,.simulated=sim};
    return true;
}
void vcs_stop(vcs_t *s){if(s&&!terminal(s->state))halt(s,VCS_STOPPED);}
static bool read_gate(vcs_t *s,const vcs_ops_t *ops,vcs_gate_t *g){
    if(!ops||!ops->gate||!ops->gate(ops->ctx,g)||g->now_ms<s->last_clock_ms)return false;
    s->last_clock_ms=g->now_ms;
    return true;
}
static bool permitted(const vcs_t *s,const vcs_gate_t *g){
    return g->authorized&&g->stationary&&g->safe&&g->permit_id==s->permit_id&&
           g->now_ms<s->lease_until_ms&&g->stationary_checked_ms<=g->now_ms&&
           g->now_ms-g->stationary_checked_ms<=VCS_STATIONARY_FRESH_MS;
}
static bool link_ok(const vcs_gate_t *g){
    return g->connected&&g->epoch&&g->verified_adapter&&g->exclusive;
}
static bool can_begin(const vcs_t *s,const vcs_gate_t *g){
    return link_ok(g)&&g->ordinary_ready&&(!s->epoch||g->epoch>=s->epoch)&&
           (!s->need_new_epoch||g->epoch>s->epoch);
}
static vcs_state_t wait_link(vcs_t *s,uint64_t now,bool lost){
    if(lost&&s->epoch)s->need_new_epoch=true;
    s->latest_valid=false;
    memset(&s->latest,0,sizeof s->latest);
    if(s->state!=VCS_WAIT_LINK){s->state=VCS_WAIT_LINK;s->wait_step=0;s->next_due_ms=now;}
    if(now<s->next_due_ms)return s->state;
    /* Existing known-adapter BLE reconnect is responsible for connection
       establishment. No scans, pairing or ECU traffic from this wait. */
    static const unsigned backoff[]={2000,4000,8000};
    if(s->wait_step>=sizeof backoff/sizeof *backoff)return halt(s,VCS_STOPPED);
    uint64_t delay=backoff[s->wait_step++];
    if(s->lease_until_ms-now<=delay)return halt(s,VCS_STOPPED);
    s->next_due_ms=now+delay;
    return s->state;
}
typedef struct {
    vcs_t *s;
    const vcs_ops_t *ops;
    const vlinker_raw_io_t *raw;
    uint32_t epoch;
    bool denied,lost;
} guard_t;
static bool guard_active(void *ctx){
    guard_t *a=ctx;vcs_gate_t g={0};
    if(a->denied||a->lost)return false;
    if(!read_gate(a->s,a->ops,&g)||!permitted(a->s,&g)||
       a->raw->now_ms(a->raw->ctx)>=a->s->lease_until_ms){a->denied=true;return false;}
    if(!g.connected||g.epoch!=a->epoch){a->lost=true;return false;}
    if(!link_ok(&g)){a->denied=true;return false;}
    return a->raw->active(a->raw->ctx);
}
static uint64_t guard_now(void *ctx){guard_t *a=ctx;return a->raw->now_ms(a->raw->ctx);}
static bool guard_command(void *ctx,const char *cmd,char *out,size_t cap,uint64_t end){
    guard_t *a=ctx;
    if(!guard_active(a))return false;
    if(end>a->s->lease_until_ms)end=a->s->lease_until_ms;
    if(a->raw->now_ms(a->raw->ctx)>=end){a->denied=true;return false;}
    bool ok=a->raw->command(a->raw->ctx,cmd,out,cap,end);
    return guard_active(a)&&ok;
}
static void guard_event(void *ctx,const char *e,int x,bool b,int y){
    guard_t *a=ctx;
    if(a->raw->event&&guard_active(a))a->raw->event(a->raw->ctx,e,x,b,y);
}
static bool guard_quiet(void *ctx,uint64_t until){
    guard_t *a=ctx;
    if(!guard_active(a))return false;
    if(until>=a->s->lease_until_ms){a->denied=true;return false;}
    bool ok=a->raw->quiet_until(a->raw->ctx,until);
    return guard_active(a)&&ok;
}
static bool guard_times(void *ctx,uint64_t *first,uint64_t *last,uint64_t *data){
    guard_t *a=ctx;
    return guard_active(a)&&a->raw->reply_times(a->raw->ctx,first,last,data);
}
vcs_state_t vcs_step(vcs_t *s,const vcs_ops_t *ops,const vlinker_raw_io_t *raw,
                     vlinker_collect_round_t *scratch,size_t cap,uint8_t *buf,size_t bufcap){
    if(!s)return VCS_STOPPED;
    if(terminal(s->state))return s->state;
    if(!scratch||cap<s->rounds||!buf||bufcap<VCS_RECORD_HEADER+VCS_RECORD_ROUND*s->rounds+4u||
       !ops||!ops->persist||!raw||!raw->active||!raw->now_ms||!raw->command||
       !raw->quiet_until||!raw->reply_times)return halt(s,VCS_STOPPED);
    vcs_gate_t g={0};
    if(!read_gate(s,ops,&g)||!permitted(s,&g))return halt(s,VCS_STOPPED);
    if(g.connected&&g.ordinary_ready&&!g.verified_adapter)return halt(s,VCS_FENCED);
    if(!can_begin(s,&g))return wait_link(s,g.now_ms,!g.connected||(s->epoch&&g.epoch!=s->epoch));
    if(g.now_ms<s->next_due_ms)return s->state;
    if(s->attempts>=s->max_batches+3u)return halt(s,VCS_STOPPED);
    s->state=VCS_READY;s->need_new_epoch=false;s->wait_step=0;
    s->epoch=g.epoch;s->attempts++;s->latest_valid=false;
    memset(&s->latest,0,sizeof s->latest);
    guard_t a={.s=s,.ops=ops,.raw=raw,.epoch=g.epoch};
    const vlinker_raw_io_t io={&a,guard_now,guard_active,guard_command,guard_event,guard_quiet,guard_times};
    vlinker_follow_result_t r=vlinker_follow_collect_idle_run(&io,s->rounds,scratch,cap);
    vcs_gate_t after={0};
    bool gate_read=read_gate(s,ops,&after);
    bool safe=gate_read&&permitted(s,&after)&&!a.denied;
    bool same=gate_read&&link_ok(&after)&&after.epoch==a.epoch&&!a.lost;
    if(r.setup_attempted&&(!r.channel_closed||!r.restored)){
        memset(scratch,0,sizeof *scratch*s->rounds);
        return halt(s,VCS_FENCED); /* unknown ECU state: no automatic recovery */
    }
    if(!safe){memset(scratch,0,sizeof *scratch*s->rounds);return halt(s,VCS_STOPPED);}
    if(!same){
        memset(scratch,0,sizeof *scratch*s->rounds);
        /* Lost before channel setup, or after verified restoration. Require
           a fresh epoch; never repeat on the half-open old channel. */
        if(a.lost||!after.connected||after.epoch!=a.epoch)return wait_link(s,after.now_ms,true);
        return halt(s,VCS_FENCED);
    }
    if(r.status!=VR_OK||!r.channel_closed||!r.restored||r.rounds_completed!=s->rounds||
       !r.identity_ok||r.groups_ok!=VLINKER_GROUP_COUNT||r.failed_round||r.failed_group){
        memset(scratch,0,sizeof *scratch*s->rounds);
        return halt(s,r.restored?VCS_STOPPED:VCS_FENCED);
    }
    size_t n=vcs_encode(buf,bufcap,s->permit_id,s->batches+1,s->epoch,after.now_ms,
                        s->simulated,scratch,s->rounds);
    if(!n||!ops->persist(ops->ctx,buf,n)){
        memset(scratch,0,sizeof *scratch*s->rounds);
        return halt(s,VCS_STORAGE_ERROR);
    }
    s->latest=scratch[s->rounds-1];s->batches++;
    memset(scratch,0,sizeof *scratch*s->rounds);
    if(s->batches>=s->max_batches)return halt(s,VCS_DONE);
    s->latest_valid=true;
    /* Even during the durable write the owner must not issue vehicle I/O.
       Re-check permission and link on the next step and on latest(). */
    s->next_due_ms=s->lease_until_ms-after.now_ms<=1000u?s->lease_until_ms:after.now_ms+1000u;
    return s->state;
}
bool vcs_latest(const vcs_t *s,const vcs_gate_t *g,vlinker_collect_round_t *out){
    if(!out)return false;
    memset(out,0,sizeof *out);
    if(!s||!g||s->state!=VCS_READY||!s->latest_valid||!permitted(s,g)||
       !link_ok(g)||g->epoch!=s->epoch||g->now_ms<s->last_clock_ms)return false;
    for(unsigned i=0;i<VLINKER_GROUP_COUNT;i++)
        if(g->now_ms<s->latest.accepted_ms[i]||
           g->now_ms-s->latest.accepted_ms[i]>VCS_FRESH_MS)return false;
    *out=s->latest;return true;
}
