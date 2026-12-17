/* MIT. Explicit bench-only read-only vLinker and TP2.0 transport qualification. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct {
    void *ctx;
    uint64_t (*now_ms)(void *);
    bool (*active)(void *);
    /* Exclusive owner, absolute deadline. Reply has no echo or prompt. */
    bool (*command)(void *,const char *,char *,size_t,uint64_t);
    void (*event)(void *,const char *,int,bool,int);
    /* Exclusive owner, no adapter writes, reject unexpected RX during wait. */
    bool (*quiet_until)(void *,uint64_t);
    /* Host-visible first/last line and last TP data line; zero if absent. */
    bool (*reply_times)(void *,uint64_t *,uint64_t *,uint64_t *);
} vlinker_raw_io_t;
enum { VR_OK=0, VR_NO_DATA=1, VR_UNSUPPORTED=2, VR_INVALID=3, VR_STOP=4 };
typedef struct {
    unsigned arms;
    bool reference,stp31,user1,short_variable,short_fixed,restored;
    int rx_dlc;
    int status;
    bool timing_complete;
} vlinker_raw_result_t;
/* Only fixed reads, no automatic entry into any manufacturer channel. */
vlinker_raw_result_t vlinker_raw_run(const vlinker_raw_io_t *io);
unsigned vlinker_raw_selftest(void);

/* Separately opted-in fixed timing or transport-only qualification.
 * Adapter-reported frames/parameters are not independent wire evidence. */
#define VLINKER_GROUP_COUNT 13u
typedef struct { uint8_t id, data[24]; } vlinker_group_t;
typedef struct {
    int status;
    bool baseline,raw_control,restored,setup_attempted,setup_reply,refusal;
    bool parameters,channel_closed;
    unsigned normal_samples,short_timeout_samples,count_samples;
    unsigned tester_tx,block_size,refusal_code,setup_replies;
    bool session_ok,identity_ok,group15_ok,post_parked,clean_close;
    uint64_t fuel_at_ms;
    bool session_ack,identity_ack,group_ack;
    unsigned nrc;
    uint8_t group15[24];
    unsigned groups_ok,failed_group,channel_tests,channel_test_replies;
    unsigned measurement_window_ms,ack_gap_max_ms,late_ack,extended_ack;
    unsigned proactive_tests,proactive_replies;
    vlinker_group_t groups[VLINKER_GROUP_COUNT];
    uint32_t quiet_ms;
    uint32_t peer_t1_us,peer_t3_us;
} vlinker_follow_result_t;
vlinker_follow_result_t vlinker_follow_run(const vlinker_raw_io_t *io,bool route);
/* Explicit stationary idle-only qualification; no automatic use. */
vlinker_follow_result_t vlinker_follow_idle_run(const vlinker_raw_io_t *io);
/* One bounded read of the 13 statically audited BA/5176 groups. */
vlinker_follow_result_t vlinker_follow_all_run(const vlinker_raw_io_t *io,bool idle);
unsigned vlinker_follow_selftest(void);

// R03 parked acquisition: fixed ordinary measurement groups and known LT3 routes.
// Only bounded commissioning or explicit stationary invocation. Results supplied by caller.
#define VLINKER_EXTRA_COUNT 70u
typedef struct {
    unsigned groups_ok, failed_group;
    int status;
    vlinker_group_t groups[VLINKER_EXTRA_COUNT];
} vlinker_extra_result_t;
vlinker_follow_result_t vlinker_follow_full_run(const vlinker_raw_io_t *,bool idle,vlinker_extra_result_t *);
vlinker_follow_result_t vlinker_follow_fuel_first_run(const vlinker_raw_io_t *,vlinker_extra_result_t *,bool (*permit)(void *));
#define LT3_MAX_ROWS 80u
#define LT3_MAX_DATA 64u
typedef struct {
    uint16_t request_id, response_id;
    uint8_t service,selector,len,nrc,status;
    uint8_t data[LT3_MAX_DATA];
} vlinker_lt3_row_t;
typedef struct {
    unsigned count, positives;
    bool restored, baseline, parked_lost;
    int status;
    vlinker_lt3_row_t rows[LT3_MAX_ROWS];
} vlinker_lt3_result_t;
void vlinker_lt3_collect_run(const vlinker_raw_io_t *,vlinker_lt3_result_t *);

/* Guard called once only after the exact adapter/ECU/stopped-idle preflight,
 * before any manufacturer request. False restores ordinary OBD without LT3. */
void vlinker_lt3_collect_guarded_run(const vlinker_raw_io_t *,vlinker_lt3_result_t *,bool (*permit)(void *));
