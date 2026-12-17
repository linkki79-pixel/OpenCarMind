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
    unsigned reason;
    uint32_t speed_seen, rpm_seen;
} crafter_auto_t;
enum { CA_WAIT=0, CA_MOTION=1, CA_EXPIRED=2, CA_NOT_READY=3, CA_STALE=4, CA_IDLE=5, CA_QUEUED=6, CA_ALREADY=7, CA_QUEUE_FAILED=8 };
static inline void crafter_auto_init(crafter_auto_t *s,uint64_t now){
    *s=(crafter_auto_t){.start_ms=now};
}
static inline bool crafter_auto_step(crafter_auto_t *s,uint64_t now,bool speed_fresh,float speed,bool rpm_fresh,float rpm,bool ready){
    if(s->closed)return false;
    if(now<s->start_ms||now-s->start_ms>60000u||(speed_fresh&&speed!=0.0f)){
        s->reason=(speed_fresh&&speed!=0.0f)?CA_MOTION:CA_EXPIRED;s->closed=true;return false;
    }
    if(!ready||!speed_fresh||!rpm_fresh||speed!=0.0f||!(rpm>=500.0f&&rpm<=1200.0f)){
        s->good_count=0;s->reason=!ready?CA_NOT_READY:(!speed_fresh||!rpm_fresh)?CA_STALE:CA_WAIT;return false;
    }
    if(!s->good_count||now<s->last_good_ms||now-s->last_good_ms>5000u){
        s->good_since_ms=now;s->good_count=0;
    }
    s->reason=CA_IDLE;s->last_good_ms=now;
    s->good_count++;
    if(s->good_count>=3u&&now-s->good_since_ms>=8000u){
        s->reason=CA_QUEUED;s->closed=true;return true;
    }
    return false;
}

/* A speed and RPM query need not land on the same OBD row. Count only distinct
 * pairs whose actual query timestamps are recent; never count repeated cached
 * values. Motion is checked even when the RPM query was absent. */
static inline bool crafter_auto_observe(crafter_auto_t *s,uint64_t now,bool speed_valid,float speed,uint32_t speed_at,bool rpm_valid,float rpm,uint32_t rpm_at,bool ready){
    bool sf=speed_valid&&speed_at&&(uint32_t)((uint32_t)now-speed_at)<=2000u;
    bool rf=rpm_valid&&rpm_at&&(uint32_t)((uint32_t)now-rpm_at)<=2000u;
    if(s->closed)return false;
    if((sf&&speed!=0.0f)||now<s->start_ms||now-s->start_ms>60000u||
       !ready||!sf||!rf||!(rpm>=500.0f&&rpm<=1200.0f))
        return crafter_auto_step(s,now,sf,speed,rf,rpm,ready);
    if(speed_at==s->speed_seen||rpm_at==s->rpm_seen)return false;
    s->speed_seen=speed_at;s->rpm_seen=rpm_at;
    return crafter_auto_step(s,now,sf,speed,rf,rpm,ready);
}
static inline void crafter_auto_link_reset(crafter_auto_t *s){
    s->good_count=0;s->speed_seen=0;s->rpm_seen=0;
}
