/* MIT. One pending transfer with exact token+CRC matching. */
#include "vlinker_collect_usb.h"
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "sched_mon.h"

static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static struct {uint64_t token;uint32_t crc;bool busy,awaiting,cancel;vcu_ack_t ack;} pending;
typedef struct {vcusb_active_fn active;void *ctx;} emit_ctx_t;
static bool still_active(const emit_ctx_t *e){
    portENTER_CRITICAL(&mux);bool live=pending.busy&&!pending.cancel;portEXIT_CRITICAL(&mux);
    return live&&e->active&&e->active(e->ctx);
}
static bool line(void *ctx,const char *s){
    emit_ctx_t *e=ctx;
    if(!still_active(e))return false;
    /* ACK can be received only after the final line is published. */
    bool end=__builtin_strncmp(s,"OCM_COLLECT_END ",16)==0;
    if(end){portENTER_CRITICAL(&mux);pending.awaiting=true;portEXIT_CRITICAL(&mux);}
    int rc=printf("%s\n",s);
    if(rc<0||fflush(stdout)!=0)return false;
    sched_kick();
    return still_active(e);
}
bool vcusb_ack_command(const char *s){
    bool match=false;
    portENTER_CRITICAL(&mux);
    if(pending.busy&&pending.awaiting&&!pending.cancel&&pending.ack==VCU_ACK_INVALID){
        vcu_ack_t a=vcu_parse_ack(s,pending.token,pending.crc);
        if(a!=VCU_ACK_INVALID){pending.ack=a;match=true;}
    }
    portEXIT_CRITICAL(&mux);
    return match;
}
void vcusb_cancel(void){
    portENTER_CRITICAL(&mux);if(pending.busy)pending.cancel=true;portEXIT_CRITICAL(&mux);
}
bool vcusb_publish(const uint8_t *data,size_t n,vcusb_active_fn active,void *ctx){
    if(!active||!active(ctx)||!data||n>VCS_RECORD_MAX)return false;
    uint64_t token=((uint64_t)esp_random()<<32)|esp_random();
    if(!token)return false;
    portENTER_CRITICAL(&mux);
    if(pending.busy){portEXIT_CRITICAL(&mux);return false;}
    pending.busy=true;pending.awaiting=false;pending.cancel=false;
    pending.token=token;pending.crc=vcu_record_crc(data,n);pending.ack=VCU_ACK_INVALID;
    portEXIT_CRITICAL(&mux);
    emit_ctx_t e={active,ctx};
    uint64_t deadline=(uint64_t)(esp_timer_get_time()/1000)+10000u;
    bool ok=false;
    if(vcu_emit(data,n,token,line,&e)){
        while(still_active(&e)&&(uint64_t)(esp_timer_get_time()/1000)<deadline){
            portENTER_CRITICAL(&mux);vcu_ack_t a=pending.ack;portEXIT_CRITICAL(&mux);
            if(a!=VCU_ACK_INVALID){ok=a==VCU_ACK_OK;break;}
            sched_kick();vTaskDelay(pdMS_TO_TICKS(20)?pdMS_TO_TICKS(20):1);
        }
    }
    ok=ok&&still_active(&e);
    portENTER_CRITICAL(&mux);
    pending.busy=false;pending.awaiting=false;pending.cancel=false;
    pending.token=0;pending.crc=0;pending.ack=VCU_ACK_INVALID;
    portEXIT_CRITICAL(&mux);
    printf("OCM_COLLECT_SINK token=%016llx committed=%u\n",(unsigned long long)token,(unsigned)ok);
    return ok;
}
