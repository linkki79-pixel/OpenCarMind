/* MIT. Reuse R.E.V normalization, label ring and robust ridge learner. */
#include "rev_crafter_shadow.h"
#include "harden.h"
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif
#include <math.h>
#include <string.h>
#if defined(CONFIG_IDF_TARGET_ESP32S31) && CONFIG_IDF_TARGET_ESP32S31
#include "ml_params_rev_s31.h"
#else
#include "ml_params_rev.h"
#endif
_Static_assert(MLR_WINDOW==RCS_BINS&&MLR_BIN_S==1&&MLR_CHANNELS==RCS_CHANNELS&&
    MLR_IN_CHANNELS==3*RCS_CHANNELS&&MLR_DELTAS&&MLR_Z_DIM+1==REV_NF,
    "R.E.V feature contract changed; re-audit diesel adapter");
enum { RPM=0,SPEED=1,LOAD=2,THROTTLE=4,COOLANT=7,IAT=8 };
#define REQUIRED ((1u<<RPM)|(1u<<SPEED)|(1u<<LOAD)|(1u<<COOLANT))
#define SUPPORTED (REQUIRED|(1u<<THROTTLE)|(1u<<IAT))
static bool source_ok(rcs_origin_t x){return x==RCS_SIMULATED||x==RCS_RECORDED_CANDIDATE;}
static bool fuel_cell(const uint8_t *p){
    static const uint8_t sig[4][2]={{1,105},{52,122},{35,20},{52,122}};
    if(!p)return false;
    for(unsigned i=0;i<4;i++)if(memcmp(p+3*i,sig[i],2))return false;
    for(unsigned i=4;i<8;i++)if(p[3*i]!=37||p[3*i+1]||p[3*i+2])return false;
    return p[8]!=255;
}
static unsigned ceildiv(unsigned n,unsigned d){return (n+d-1u)/d;}
bool rcs_group15_fuel(const uint8_t p[24],float *lo,float *hi){
    if(!lo||!hi||!fuel_cell(p))return false;
    unsigned c=p[8];
    *lo=(float)ceildiv(c*10000u,510u)/100.0f;
    *hi=(float)(ceildiv((c+1u)*10000u,510u)-1u)/100.0f;
    return true;
}
static bool bounded(unsigned c,float x){
    if(!isfinite(x))return false;
    switch(c){
    case RPM:return x>=500&&x<=5000;
    case SPEED:return x>=0&&x<=255;
    case LOAD:case THROTTLE:return x>=0&&x<=100;
    case COOLANT:return x>=-40&&x<=150;
    case IAT:return x>=-40&&x<=120;
    default:return false;
    }
}
rcs_result_t rcs_prepare(const rcs_window_t *w,rcs_prepared_t *out){
    if(!out)return RCS_BAD_STATE;
    memset(out,0,sizeof *out);
    if(!w||!w->accepted||!w->run||!w->epoch||!source_ok(w->origin)||
       memcmp(w->calid,RCS_PROFILE,sizeof RCS_PROFILE))return RCS_BAD_SOURCE;
    if(w->end_ms<5000)return RCS_BAD_TIME;
    if(w->labels_n<2||w->labels_n>RCS_MAX_LABELS)return RCS_BAD_LABEL;
    rcs_prepared_t tmp={0};
    int64_t start=w->end_ms-5000;
    for(unsigned j=0;j<RCS_BINS;j++){
        int64_t end=w->end_ms-(int64_t)(RCS_BINS-1-j)*1000;
        const rcs_bin_t *b=&w->bins[j];
        if((b->valid&REQUIRED)!=REQUIRED||b->valid>>RCS_CHANNELS)return RCS_BAD_FEATURE;
        float *row=tmp.input+j*3*RCS_CHANNELS;
        for(unsigned c=0;c<RCS_CHANNELS;c++){
            /* MAF-hidden z, no diesel trim substitution; untrained MAP
             * remains masked exactly as in the shipped model. */
            if(!(SUPPORTED&(1u<<c))||!MLR_TRAINED[c]||!(b->valid&(1u<<c)))continue;
            int64_t t=b->accepted_ms[c];
            if(t<=start||t>end||end-t>1000)return RCS_BAD_TIME;
            if(j&&(w->bins[j-1].valid&(1u<<c))&&
               (t<w->bins[j-1].accepted_ms[c]||
                (t==w->bins[j-1].accepted_ms[c]&&b->value[c]!=w->bins[j-1].value[c])))
                return RCS_BAD_TIME;
            if(!bounded(c,b->value[c]))return RCS_BAD_FEATURE;
            float x=(b->value[c]-MLR_NORM_MEAN[c])/MLR_NORM_STD[c];
            if(!harden_model_input(&x))return RCS_BAD_FEATURE;
            row[c]=x;row[RCS_CHANNELS+c]=1.0f;
            row[2*RCS_CHANNELS+c]=j?x-tmp.input[(j-1)*3*RCS_CHANNELS+c]:0;
        }
    }
    rev_label_t low={0},high={0};
    int64_t prev=start;
    for(unsigned i=0;i<w->labels_n;i++){
        const rcs_label_t *s=&w->labels[i];
        if(s->accepted_ms<=prev||s->accepted_ms>w->end_ms)return RCS_BAD_TIME;
        prev=s->accepted_ms;
        float lo,hi;
        if(!rcs_group15_fuel(s->bytes,&lo,&hi)||hi>100.0f)return RCS_BAD_LABEL;
        unsigned r=s->bytes[2];
        if(!r||r==255)return RCS_BAD_LABEL;
        float rpm_lo=(float)ceildiv(r*10000u,480u);
        float rpm_hi=(float)(ceildiv((r+1u)*10000u,480u)-1u);
        if(rpm_lo<500||rpm_hi>5000)return RCS_BAD_LABEL;
        /* Require contemporaneous independent ordinary rpm; never align
         * a future sample or reuse a preflight row across the TP2 batch. */
        int64_t best=-1;float rpm=0;
        for(unsigned j=0;j<RCS_BINS;j++){
            const rcs_bin_t *b=&w->bins[j];int64_t t=b->accepted_ms[RPM];
            if(t<=s->accepted_ms&&t>best){best=t;rpm=b->value[RPM];}
        }
        if(best<0||s->accepted_ms-best>1000||rpm<rpm_lo-100.0f||rpm>rpm_hi+100.0f)
            return RCS_UNALIGNED;
        rev_label_push(&low,s->accepted_ms,lo);rev_label_push(&high,s->accepted_ms,hi);
    }
    if(w->end_ms-prev>1000||!rev_label_mean(&low,w->end_ms,&tmp.lo_lph)||
       !rev_label_mean(&high,w->end_ms,&tmp.hi_lph))return RCS_UNALIGNED;
    tmp.mean_lph=(tmp.lo_lph+tmp.hi_lph)*0.5f;
    *out=tmp;return RCS_OK;
}
bool rcs_shadow_init(rcs_shadow_t *s,uint64_t run,uint32_t epoch,rcs_origin_t origin){
    if(!s||!run||!epoch||!source_ok(origin))return false;
    memset(s,0,sizeof *s);rev_fuel_init(&s->fuel,MLR_W0);
    s->run=run;s->epoch=epoch;s->origin=origin;s->initialized=true;return true;
}
static rcs_result_t ready(rcs_shadow_t *s,const rcs_window_t *w,rcs_encode_fn enc,void *ctx,
                         rcs_prepared_t *p,float phi[REV_NF],bool eval){
    if(!s||!s->initialized||s->frozen!=eval||!w||!enc)return RCS_BAD_STATE;
    if(w->run!=s->run||w->epoch!=s->epoch||w->origin!=s->origin)return RCS_BAD_SOURCE;
    if(w->end_ms<5000||(s->last_end_ms&&
       (w->end_ms<=s->last_end_ms||w->end_ms-s->last_end_ms<5000)))return RCS_BAD_TIME;
    rcs_result_t result=rcs_prepare(w,p);
    if(result!=RCS_OK)return result;
    memset(phi,0,sizeof(float)*REV_NF);
    if(!enc(ctx,p->input,phi))return RCS_ENCODER_ERROR;
    for(unsigned i=0;i<REV_NF-1;i++)
        if(!isfinite(phi[i])||fabsf(phi[i])>4096.0f)return RCS_ENCODER_ERROR;
    phi[REV_NF-1]=1;
    return RCS_OK;
}
rcs_result_t rcs_shadow_train(rcs_shadow_t *s,const rcs_window_t *w,rcs_encode_fn enc,void *ctx){
    rcs_prepared_t p;float phi[REV_NF];
    rcs_result_t result=ready(s,w,enc,ctx,&p,phi,false);
    if(result!=RCS_OK)return result;
    s->last_end_ms=w->end_ms;
    unsigned before=s->fuel.n;
    float y=(p.mean_lph-MLR_EST_MEAN[MLR_FUEL_INDEX])/MLR_EST_STD[MLR_FUEL_INDEX];
    bool due=rev_fuel_add(&s->fuel,phi,y);
    if(s->fuel.n==before)return RCS_OUTLIER;
    s->trained++;
    if(due)(void)rev_fuel_commit(&s->fuel,NULL,0);
    return RCS_OK;
}
bool rcs_shadow_freeze(rcs_shadow_t *s){
    if(!s||!s->initialized||s->frozen||s->trained<REV_HOLDOUT+REV_EVERY)return false;
    s->frozen=true;return true;
}
static double interval_error(float y,const rcs_prepared_t *p){
    return y<p->lo_lph?p->lo_lph-y:y>p->hi_lph?y-p->hi_lph:0.0;
}
rcs_result_t rcs_shadow_evaluate(rcs_shadow_t *s,const rcs_window_t *w,rcs_encode_fn enc,void *ctx){
    rcs_prepared_t p;float phi[REV_NF];
    rcs_result_t result=ready(s,w,enc,ctx,&p,phi,true);
    if(result!=RCS_OK)return result;
    float prior=rev_fuel_predict_prior(&s->fuel,phi)*MLR_EST_STD[MLR_FUEL_INDEX]+MLR_EST_MEAN[MLR_FUEL_INDEX];
    float learned=rev_fuel_predict(&s->fuel,phi)*MLR_EST_STD[MLR_FUEL_INDEX]+MLR_EST_MEAN[MLR_FUEL_INDEX];
    if(!isfinite(prior)||!isfinite(learned))return RCS_ENCODER_ERROR;
    /* No clipping: compare raw read-outs, including implausible predictions.
     * This is ECU-imitation error, not independent physical fuel accuracy. */
    s->prior_abs_error+=fabsf(prior-p.mean_lph);s->learned_abs_error+=fabsf(learned-p.mean_lph);
    s->prior_interval_error+=interval_error(prior,&p);s->learned_interval_error+=interval_error(learned,&p);
    s->evaluated++;s->last_end_ms=w->end_ms;return RCS_OK;
}
void rcs_sim_window(rcs_window_t *w,int64_t end,uint8_t fuel){
    memset(w,0,sizeof *w);memcpy(w->calid,RCS_PROFILE,sizeof RCS_PROFILE);
    w->run=1;w->epoch=1;w->origin=RCS_SIMULATED;w->accepted=true;w->end_ms=end;
    for(unsigned i=0;i<RCS_BINS;i++){
        rcs_bin_t *b=&w->bins[i];b->valid=SUPPORTED;
        b->value[RPM]=845;b->value[SPEED]=0;b->value[LOAD]=38;b->value[THROTTLE]=0;
        b->value[COOLANT]=16;b->value[IAT]=12;
        for(unsigned c=0;c<RCS_CHANNELS;c++)b->accepted_ms[c]=end-(int64_t)(RCS_BINS-1-i)*1000;
    }
    static const uint8_t captured[]={1,105,40,52,122,79,35,20,7,52,122,50,
        37,0,0,37,0,0,37,0,0,37,0,0};
    w->labels_n=2;
    for(unsigned i=0;i<2;i++){
        w->labels[i].accepted_ms=end-(i?0:3000);
        memcpy(w->labels[i].bytes,captured,24);w->labels[i].bytes[8]=fuel;
    }
}
