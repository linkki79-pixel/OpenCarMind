/* MIT. Native regression: fixed real model reference z, synthetic labels.
 * This verifies the actual R.E.V learner, not diesel prediction accuracy. */
#include "rev_crafter_shadow.h"
#include "ml_params_rev.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static const float reference_z[REV_NF-1]={0.0f, 0.0f, 0.0f, 7.52148438f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 8.3046875f, 0.0f, 48.1035156f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 9.42578125f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 13.8730469f, 17.7910156f, 0.0f, 24.1484375f, 0.0f, 0.0f, 0.0f, 0.0f, 9.17773438f, 21.4160156f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 8.1640625f, 28.6347656f, 0.0f, 9.53515625f, 0.0f, 0.0f, 24.8535156f, 0.0f, 0.0f, 0.0f, 0.0f};
static rcs_shadow_t model, other;
static unsigned checks,failures,calls;
#define CHECK(x) do { checks++;if(!(x)){failures++;printf("FAIL line %d: %s\n",__LINE__,#x);} }while(0)
static bool encoder(void *ctx,const float *in,float *z){
    (void)ctx;calls++;
    for(unsigned b=0;b<RCS_BINS;b++){
        const float *row=in+b*30;
        if(row[10]!=1||row[11]!=1||row[12]!=1||row[17]!=1)return false;
        for(unsigned c=0;c<10;c++)if((c==3||c==5||c==6||c==9)&&(row[c]||row[10+c]||row[20+c]))return false;
    }
    memcpy(z,reference_z,sizeof reference_z);return true;
}
static bool bad_encoder(void *ctx,const float *in,float *z){
    (void)ctx;(void)in;memset(z,0,sizeof(float)*(REV_NF-1));z[0]=NAN;return true;
}
int main(void){
    rcs_window_t w;rcs_prepared_t p;
    rcs_sim_window(&w,10000,7);
    CHECK(rcs_prepare(&w,&p)==RCS_OK);
    CHECK(fabsf(p.lo_lph-1.38f)<1e-6f&&fabsf(p.hi_lph-1.56f)<1e-6f&&fabsf(p.mean_lph-1.47f)<1e-6f);
    CHECK(fabsf(p.input[0]-(845-MLR_NORM_MEAN[0])/MLR_NORM_STD[0])<1e-6f);
    /* Exact integer inverse across all non-clipped codes, including zero. */
    for(unsigned code=0;code<256;code++){
        float lo=0,hi=0;w.labels[0].bytes[8]=(uint8_t)code;
        bool ok=rcs_group15_fuel(w.labels[0].bytes,&lo,&hi);
        CHECK(ok==(code!=255));
        if(ok){
            unsigned a=(unsigned)lroundf(lo*100),b=(unsigned)lroundf(hi*100);
            CHECK(a<=b&&a*510/10000==code&&b*510/10000==code);
            CHECK(!a||(a-1)*510/10000<code);
            CHECK((b+1)*510/10000>code);
        }
    }
    rcs_sim_window(&w,10000,7);w.accepted=false;CHECK(rcs_prepare(&w,&p)==RCS_BAD_SOURCE);
    rcs_sim_window(&w,10000,7);w.calid[0]='X';CHECK(rcs_prepare(&w,&p)==RCS_BAD_SOURCE);
    rcs_sim_window(&w,10000,7);w.labels_n=1;CHECK(rcs_prepare(&w,&p)==RCS_BAD_LABEL);
    rcs_sim_window(&w,10000,7);w.labels[1].bytes[8]=255;CHECK(rcs_prepare(&w,&p)==RCS_BAD_LABEL);
    rcs_sim_window(&w,10000,7);w.labels[0].bytes[7]=19;CHECK(rcs_prepare(&w,&p)==RCS_BAD_LABEL);
    rcs_sim_window(&w,10000,7);w.labels[0].bytes[14]=1;CHECK(rcs_prepare(&w,&p)==RCS_BAD_LABEL);
    rcs_sim_window(&w,10000,7);w.labels[0].bytes[2]=0;CHECK(rcs_prepare(&w,&p)==RCS_BAD_LABEL);
    rcs_sim_window(&w,10000,7);w.labels[0].bytes[2]=90;CHECK(rcs_prepare(&w,&p)==RCS_UNALIGNED);
    rcs_sim_window(&w,10000,7);w.labels[1].accepted_ms=10001;CHECK(rcs_prepare(&w,&p)==RCS_BAD_TIME);
    rcs_sim_window(&w,10000,7);w.labels[1].accepted_ms=7500;CHECK(rcs_prepare(&w,&p)==RCS_UNALIGNED);
    rcs_sim_window(&w,10000,7);w.bins[3].valid&=~(1u<<1);CHECK(rcs_prepare(&w,&p)==RCS_BAD_FEATURE);
    rcs_sim_window(&w,10000,7);w.bins[2].accepted_ms[0]=7999-1000;CHECK(rcs_prepare(&w,&p)==RCS_BAD_TIME);
    rcs_sim_window(&w,10000,7);w.bins[1].value[2]=NAN;CHECK(rcs_prepare(&w,&p)==RCS_BAD_FEATURE);
    rcs_sim_window(&w,10000,7);w.bins[1].accepted_ms[0]=6000;w.bins[1].value[0]=846;CHECK(rcs_prepare(&w,&p)==RCS_BAD_TIME);
    /* Trim/MAF/MAP never become invented model features even if present. */
    rcs_sim_window(&w,10000,7);w.bins[0].valid|=(1u<<3)|(1u<<5)|(1u<<6)|(1u<<9);
    w.bins[0].value[3]=16.8f;w.bins[0].value[5]=20;w.bins[0].value[6]=12;w.bins[0].value[9]=105;
    CHECK(rcs_prepare(&w,&p)==RCS_OK);
    CHECK(p.input[3]==0&&p.input[13]==0&&p.input[5]==0&&p.input[15]==0&&p.input[9]==0&&p.input[19]==0);
    CHECK(rcs_shadow_init(&model,1,1,RCS_SIMULATED));
    CHECK(rcs_shadow_init(&other,1,1,RCS_RECORDED_CANDIDATE));
    CHECK(rcs_shadow_train(&other,&w,encoder,NULL)==RCS_BAD_SOURCE);
    CHECK(!other.fuel.n&&!calls);
    CHECK(!rcs_shadow_freeze(&model));
    CHECK(rcs_shadow_train(&model,&w,bad_encoder,NULL)==RCS_ENCODER_ERROR&&!model.fuel.n);
    CHECK(rcs_shadow_train(&model,&w,encoder,NULL)==RCS_OK&&model.fuel.n==1);
    CHECK(rcs_shadow_train(&model,&w,encoder,NULL)==RCS_BAD_TIME&&model.fuel.n==1);
    rcs_sim_window(&w,12000,7);CHECK(rcs_shadow_train(&model,&w,encoder,NULL)==RCS_BAD_TIME);
    rcs_sim_window(&w,15000,7);w.epoch=2;CHECK(rcs_shadow_train(&model,&w,encoder,NULL)==RCS_BAD_SOURCE);
    for(unsigned i=1;i<330;i++){
        rcs_sim_window(&w,10000+(int64_t)i*5000,7);
        CHECK(rcs_shadow_train(&model,&w,encoder,NULL)==RCS_OK);
    }
    CHECK(model.trained==330&&model.fuel.n==330&&model.fuel.learned==180);
    CHECK(model.fuel.commits>0&&rev_fuel_drift(&model.fuel)<REV_DRIFT);
    CHECK(rcs_shadow_freeze(&model));
    rev_fuel_t before=model.fuel;
    CHECK(rcs_shadow_train(&model,&w,encoder,NULL)==RCS_BAD_STATE);
    CHECK(rcs_shadow_evaluate(&model,&w,encoder,NULL)==RCS_BAD_TIME);
    for(unsigned i=330;i<390;i++){
        rcs_sim_window(&w,10000+(int64_t)i*5000,7);
        CHECK(rcs_shadow_evaluate(&model,&w,encoder,NULL)==RCS_OK);
    }
    CHECK(model.evaluated==60&&memcmp(&before,&model.fuel,sizeof before)==0);
    CHECK(model.learned_abs_error<model.prior_abs_error&&model.learned_interval_error<model.prior_interval_error);
    CHECK(other.fuel.n==0&&other.fuel.commits==0);
    printf("RCS_SYNTHETIC_FIXED_Z train=%u eval=%u commits=%u prior_mae=%.6f learned_mae=%.6f no_vehicle_accuracy_claim=1\n",
       model.trained,model.evaluated,model.fuel.commits,model.prior_abs_error/model.evaluated,model.learned_abs_error/model.evaluated);
    printf("RCS_TEST checks=%u failures=%u\n",checks,failures);
    return failures?1:0;
}
