/* One commissioning opportunity at the beginning of the first ordinary OBD
 * session, not a recurrent trigger at traffic lights. Fresh readings only.
 * Persistent claim and exact ECU/adapter checks are separate prerequisites. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct {
    uint64_t start_ms,last_good_ms,good_since_ms;
    unsigned good_count;
    bool closed;
} crafter_auto_t;
static inline void crafter_auto_init(crafter_auto_t *s,uint64_t now){
    *s=(crafter_auto_t){.start_ms=now};
}
static inline bool crafter_auto_step(crafter_auto_t *s,uint64_t now,bool speed_fresh,float speed,bool rpm_fresh,float rpm,bool ready){
    if(s->closed)return false;
    if(now<s->start_ms||now-s->start_ms>60000u||(speed_fresh&&speed!=0.0f)){
        s->closed=true;return false;
    }
    if(!ready||!speed_fresh||!rpm_fresh||speed!=0.0f||!(rpm>=500.0f&&rpm<=1200.0f)){
        s->good_count=0;return false;
    }
    if(!s->good_count||now<s->last_good_ms||now-s->last_good_ms>5000u){
        s->good_since_ms=now;s->good_count=0;
    }
    s->last_good_ms=now;
    s->good_count++;
    if(s->good_count>=3u&&now-s->good_since_ms>=8000u){
        s->closed=true;return true;
    }
    return false;
}
