#include "rev_diesel.h"
#include "econ.h"
#include <math.h>
#include <string.h>

/* Narrow cells, bounded memory. Bins are engineering choices, not a
 * factory engine map. Do not extrapolate between cells or beyond the
 * observed feature range within a cell. */
static bool feature(const rev_diesel_input_t *in, uint32_t *key, float x[3])
{
    if(!in || !(in->rpm>=400 && in->rpm<=6000))return false;
    unsigned a,b;
    if(in->kind==REV_DIESEL_FEATURE_STANDARD){
        if(!(in->demand>=0 && in->demand<=100 && in->auxiliary>=0 && in->auxiliary<=100))return false;
        a=(unsigned)(in->demand/10);
        b=(unsigned)(in->auxiliary/5);
    }else if(in->kind==REV_DIESEL_FEATURE_INJECTION_REQUEST){
        if(!(in->demand>=0 && in->demand<=100) || in->auxiliary!=0)return false;
        a=(unsigned)(in->demand/2);
        b=0;
    }else return false;
    *key=((uint32_t)in->kind<<24)|((uint32_t)(in->rpm/250)<<16)|(a<<8)|b;
    x[0]=in->rpm;x[1]=in->demand;x[2]=in->auxiliary;
    return true;
}

void rev_diesel_identity_init(rev_diesel_identity_t *id,bool configured,bool supported)
{
    *id=(rev_diesel_identity_t){.configured=configured,.supported=supported};
}
void rev_diesel_identity_report(rev_diesel_identity_t *id,int fuel_type)
{
    if(fuel_type<=0 || fuel_type>255)return;
    id->reported=fuel_type;
    if(econ_is_diesel(fuel_type))id->seen_diesel=true;
    else id->seen_other=true;
}
bool rev_diesel_identity_suppressed(const rev_diesel_identity_t *id)
{
    return id->configured||id->seen_diesel||(id->supported&&!id->reported);
}
bool rev_diesel_identity_active(const rev_diesel_identity_t *id)
{
    return (id->configured||id->seen_diesel)&&!id->seen_other;
}

void rev_diesel_init(rev_diesel_t *m){memset(m,0,sizeof *m);}

static rev_diesel_cell_t *find_cell(rev_diesel_t *m,uint32_t key,uint32_t now,bool create)
{
    rev_diesel_cell_t *empty=NULL,*old=NULL;
    for(unsigned j=0;j<REV_DIESEL_CELLS;j++){
        rev_diesel_cell_t *c=&m->cells[j];
        if(c->key==key)return c;
        if(!c->key && !empty)empty=c;
        if(c->key && (!old || now-c->last_ms>now-old->last_ms))old=c;
    }
    if(!create)return NULL;
    rev_diesel_cell_t *c=empty?empty:old;
    memset(c,0,sizeof *c);c->key=key;
    return c;
}
static void restart(rev_diesel_cell_t *c,uint32_t key,const float x[3],float y,uint32_t now)
{
    memset(c,0,sizeof *c);
    c->key=key;c->last_ms=now;c->sum=y;c->train_n=1;
    memcpy(c->low,x,sizeof c->low);memcpy(c->high,x,sizeof c->high);
}
static bool in_support(const rev_diesel_cell_t *c,const float x[3])
{
    for(unsigned j=0;j<3;j++)if(x[j]<c->low[j]||x[j]>c->high[j])return false;
    return true;
}
/* Predeclared absolute + relative validation tolerances. No fitted
 * thresholds and no claim that these are physical measurement accuracy. */
static float mae_limit(float mean){return 0.25f+0.10f*mean;}
static float peak_limit(float mean){return 0.5f+0.20f*mean;}

bool rev_diesel_observe(rev_diesel_t *m,const rev_diesel_input_t *in,
                        rev_diesel_label_t source,float lph,uint32_t now_ms)
{
    uint32_t key;float x[3];
    if(!m || (source!=REV_DIESEL_LABEL_PID && source!=REV_DIESEL_LABEL_ECU_PROXY) ||
       !(lph>=0 && lph<=120) || !feature(in,&key,x))return false;
    /* Reject reversed timestamps before any state/provenance change. */
    if(m->seen_label && now_ms-m->last_label_ms>0x7fffffffu)return false;
    m->latest_label_positive=lph>0.1f;
    if(m->source!=source){
        /* Never fit or validate a cell using different label provenance. */
        if(m->source!=REV_DIESEL_LABEL_NONE)m->source_changes++;
        memset(m->cells,0,sizeof m->cells);
        m->source=source;m->seen_label=false;
    }
    if(m->seen_label && now_ms-m->last_label_ms<REV_DIESEL_LABEL_INTERVAL_MS){
        /* Correlated labels do not train. A fresh contradiction can still
           disqualify an already validated estimate immediately. */
        rev_diesel_cell_t *c=find_cell(m,key,now_ms,false);
        if(c && c->ready && in_support(c,x) && fabsf(lph-c->mean)>peak_limit(c->mean)){
            c->ready=false;c->train_n=0;m->invalidated++;
        }
        return false;
    }
    m->last_label_ms=now_ms;m->seen_label=true;m->labels++;
    rev_diesel_cell_t *c=find_cell(m,key,now_ms,true);
    if(!c->train_n || now_ms-c->last_ms>REV_DIESEL_SUPPORT_MS){
        restart(c,key,x,lph,now_ms);return true;
    }
    if(c->train_n<REV_DIESEL_TRAIN){
        for(unsigned j=0;j<3;j++){
            if(x[j]<c->low[j])c->low[j]=x[j];
            if(x[j]>c->high[j])c->high[j]=x[j];
        }
        c->sum+=lph;c->train_n++;c->last_ms=now_ms;
        if(c->train_n==REV_DIESEL_TRAIN)c->mean=c->sum/REV_DIESEL_TRAIN;
        return true;
    }
    /* A later point outside training support is not a validation sample.
       Restart candidate with it, rather than silently extending support. */
    if(!in_support(c,x)){
        if(c->ready)m->invalidated++;else m->rejected++;
        restart(c,key,x,lph,now_ms);return true;
    }
    float err=fabsf(lph-c->mean);
    c->last_ms=now_ms;
    if(c->ready){
        c->live_mae=0.875f*c->live_mae+0.125f*err;
        if(err>peak_limit(c->mean)||c->live_mae>mae_limit(c->mean)){
            m->invalidated++;restart(c,key,x,lph,now_ms);
        }
        return true;
    }
    c->check_abs+=err;c->check_max=fmaxf(c->check_max,err);c->check_n++;
    if(c->check_n==REV_DIESEL_CHECK){
        float mae=c->check_abs/REV_DIESEL_CHECK;
        if(c->mean>0.1f && mae<=mae_limit(c->mean) && c->check_max<=peak_limit(c->mean)){
            c->ready=true;c->live_mae=mae;m->accepted++;
        }else{
            m->rejected++;restart(c,key,x,lph,now_ms);
        }
    }
    return true;
}

bool rev_diesel_predict(rev_diesel_t *m,const rev_diesel_input_t *in,uint32_t now_ms,float *lph)
{
    uint32_t key;float x[3];
    if(!m||!lph||!feature(in,&key,x)||!m->seen_label||!m->latest_label_positive)return false;
    rev_diesel_cell_t *c=find_cell(m,key,now_ms,false);
    if(!c||!c->ready||now_ms-c->last_ms>REV_DIESEL_SUPPORT_MS||
       !in_support(c,x)||!(c->mean>0.1f && c->mean<=120))return false;
    *lph=c->mean;m->estimates++;return true;
}
unsigned rev_diesel_ready_cells(const rev_diesel_t *m)
{
    unsigned n=0;
    for(unsigned j=0;j<REV_DIESEL_CELLS;j++)n+=m->cells[j].ready;
    return n;
}
