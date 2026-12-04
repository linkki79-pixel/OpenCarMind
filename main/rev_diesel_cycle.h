/* Shared production/host diesel acquisition gate. Timestamps bound the
 * complete request, including adapter wait; a successful but old reply
 * is not a missing reply. No ESP-IDF dependencies. */
#pragma once
#include "rev_diesel.h"
#include "econ.h"

typedef enum {
    DIESEL_UNREAD=0, DIESEL_NO_DATA, DIESEL_INVALID, DIESEL_VALID
} diesel_read_state_t;
typedef struct {
    diesel_read_state_t state;
    float value;
    uint32_t start_ms,end_ms;
} diesel_read_t;

typedef struct {
    uint32_t now_ms;
    bool active, learning, same_link, pid_supported;
    diesel_read_t rpm,load,pedal,coolant,speed,request,rate,proxy,injection;
} diesel_cycle_t;

/* Direct/proxy fuel and learned fallback only. Does not manufacture a
 * value from malformed, stale, out-of-range or wrong-link acquisitions.
 * Caller may separately supply a verified total-injection estimate. */
void rev_diesel_cycle(rev_diesel_t *m,const diesel_cycle_t *cycle,econ_in_t *in);
bool rev_diesel_read_fresh(const diesel_read_t *r,uint32_t now,uint32_t limit);
bool rev_diesel_tail_pid(uint8_t pid,bool active);
/* Strict Mode 01 parser for the diesel-relevant standard measurements.
 * rc is the adapter transaction result, not a byte count. */
diesel_read_state_t rev_diesel_decode_pid(uint8_t pid,int rc,const char *reply,float *value);

/* Integrate only intervals bounded by consecutive valid, fresh endpoints.
 * A missing row is a barrier, not a zero or an interpolation opportunity. */
typedef struct {
    bool valid;
    float speed,lph;
    uint32_t time_ms;
} diesel_trip_sample_t;
void rev_diesel_trip_step(diesel_trip_sample_t *previous,econ_trip_t *trip,
                          uint32_t now,bool speed_ok,float speed,float lph);
