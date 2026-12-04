#include "rev_diesel_cycle.h"
#include "elm_reply.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

bool rev_diesel_read_fresh(const diesel_read_t *r,uint32_t now,uint32_t limit)
{
    if(!r||r->state!=DIESEL_VALID||!isfinite(r->value))return false;
    uint32_t span=r->end_ms-r->start_ms,age=now-r->end_ms;
    return span<=limit&&age<=limit&&now-r->start_ms<=limit;
}
bool rev_diesel_tail_pid(uint8_t pid,bool active)
{
    return active&&(pid==0x04||pid==0x05||pid==0x0C||pid==0x0D||pid==0x49||pid==0x5E);
}

diesel_read_state_t rev_diesel_decode_pid(uint8_t pid,int rc,const char *reply,float *out)
{
    if(!reply||!out||!rev_diesel_tail_pid(pid,true))return DIESEL_INVALID;
    /* A timeout, disconnect or truncated response is not NO DATA. */
    if(rc>0&&!strcmp(reply,"NO DATA"))return DIESEL_NO_DATA;
    if(rc<=0)return DIESEL_INVALID;
    char prefix[5];snprintf(prefix,sizeof prefix,"41%02X",pid);
    uint8_t data[2];bool wide=pid==0x0C||pid==0x5E;
    int n=elm_reply_data(reply,prefix,wide?4:3,data,sizeof data);
    if(n!=(wide?2:1))return DIESEL_INVALID;
    unsigned raw=wide?(unsigned)data[0]*256+data[1]:data[0];
    if(pid==0x5E){
        if(raw==65535)return DIESEL_INVALID;
        *out=raw*0.05f;
    }else if(pid==0x0C){
        if(raw==65535)return DIESEL_INVALID;
        *out=raw*0.25f;
    }else if(pid==0x05)*out=(float)raw-40;
    else if(pid==0x0D)*out=(float)raw;
    else *out=raw*0.39215686f;
    return DIESEL_VALID;
}

static bool rate_valid(const diesel_read_t *r,uint32_t now,float ceiling)
{
    return rev_diesel_read_fresh(r,now,2000)&&r->value>=0&&r->value<=ceiling;
}
static bool barrier(const diesel_read_t *r,bool valid,uint32_t now)
{
    if(r->state==DIESEL_UNREAD)return false;
    if(r->state==DIESEL_NO_DATA)return now-r->start_ms>2000||now-r->end_ms>2000||r->end_ms-r->start_ms>2000;
    return !valid;
}

void rev_diesel_cycle(rev_diesel_t *m,const diesel_cycle_t *c,econ_in_t *in)
{
    if(!m||!c||!in)return;
    in->fuel_type=4;
    in->rate_ok=in->diesel_ecu_ok=in->diesel_learned_ok=false;
    in->injection_ok=false;
    if(!c->same_link){m->latest_label_positive=false;return;}
    uint32_t now=c->now_ms;
    /* Direct reporting remains available while identity is unresolved.
       No manufacturer proxy or learned estimate without active identity. */
    bool direct=rate_valid(&c->rate,now,3212.999f);
    in->rate_ok=direct;
    if(direct)in->rate_lph=c->rate.value;
    if(!c->active||!c->learning){
        m->latest_label_positive=false;
        if(!c->active)return;
    }
    bool proxy=rate_valid(&c->proxy,now,120);
    in->diesel_ecu_ok=proxy;
    if(proxy)in->diesel_ecu_lph=c->proxy.value;
    if(!c->learning)return;
    rev_diesel_label_t expected=c->pid_supported?REV_DIESEL_LABEL_PID:REV_DIESEL_LABEL_ECU_PROXY;
    if(m->source!=expected)m->latest_label_positive=false;
    bool primary_ok=c->pid_supported?direct:proxy;
    const diesel_read_t *primary=c->pid_supported?&c->rate:&c->proxy;
    bool bad=barrier(primary,primary_ok,now) || (primary_ok&&primary->value>120);
    if(bad || (primary_ok&&primary->value<=0.1f))m->latest_label_positive=false;
    if(!rev_diesel_read_fresh(&c->rpm,now,2000)||
       !rev_diesel_read_fresh(&c->coolant,now,10000)||
       !(c->coolant.value>=60&&c->coolant.value<=120))return;
    rev_diesel_input_t f;
    /* Train on features available between the slower manufacturer queries,
       not only on the request read alongside the label. Use the same
       preference for prediction, and never count one label twice.
       Request-only cells remain a distinct feature family. */
    if(rev_diesel_read_fresh(&c->load,now,2000)&&rev_diesel_read_fresh(&c->pedal,now,2000)){
        f=(rev_diesel_input_t){REV_DIESEL_FEATURE_STANDARD,c->rpm.value,c->load.value,c->pedal.value};
    }else if(rev_diesel_read_fresh(&c->request,now,2000)){
        f=(rev_diesel_input_t){REV_DIESEL_FEATURE_INJECTION_REQUEST,c->rpm.value,c->request.value,0};
    }else return;
    if(primary_ok){
        if(!bad)rev_diesel_observe(m,&f,expected,primary->value,now);
    }else if(!bad&&!direct&&!proxy&&m->source==expected){
        /* Missing (not attempted or explicit NO DATA) permits a validated
           fit. A malformed/stale secondary proxy must not be hidden either. */
        if(!barrier(&c->proxy,proxy,now))
            in->diesel_learned_ok=rev_diesel_predict(m,&f,now,&in->diesel_learned_lph);
    }
}

void rev_diesel_trip_step(diesel_trip_sample_t *p,econ_trip_t *trip,
                          uint32_t now,bool speed_ok,float speed,float lph)
{
    bool valid=speed_ok&&isfinite(speed)&&speed>=0&&speed<=255&&isfinite(lph)&&lph>=0;
    uint32_t dt=now-p->time_ms;
    if(valid&&p->valid&&dt&&dt<=10000)
        econ_step(trip,(p->speed+speed)*0.5f,(p->lph+lph)*0.5f,dt/1000.0f);
    *p=(diesel_trip_sample_t){valid,speed,lph,now};
}
