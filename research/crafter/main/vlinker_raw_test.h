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
#define VLINKER_COLLECT_MAX_ROUNDS 10u
/* Caller-owned private buffer. Host monotonic timestamps, not CAN wire
 * timestamps. Read the snapshots only after successful return. */
typedef struct {
    uint64_t started_ms, finished_ms;
    uint64_t accepted_ms[VLINKER_GROUP_COUNT];
    vlinker_group_t groups[VLINKER_GROUP_COUNT];
} vlinker_collect_round_t;
typedef struct {
    int status;
    bool baseline,raw_control,restored,setup_attempted,setup_reply,refusal;
    bool parameters,channel_closed;
    unsigned normal_samples,short_timeout_samples,count_samples;
    unsigned tester_tx,block_size,refusal_code,setup_replies;
    bool session_ok,identity_ok,group15_ok;
    bool session_ack,identity_ack,group_ack;
    unsigned nrc;
    uint8_t group15[24];
    unsigned groups_ok,failed_group,channel_tests,channel_test_replies;
    unsigned measurement_window_ms,ack_gap_max_ms,late_ack,extended_ack;
    unsigned proactive_tests,proactive_replies;
    unsigned rounds_completed,failed_round;
    vlinker_group_t groups[VLINKER_GROUP_COUNT];
    uint32_t quiet_ms;
    uint32_t peer_t1_us,peer_t3_us;
} vlinker_follow_result_t;
vlinker_follow_result_t vlinker_follow_run(const vlinker_raw_io_t *io,bool route);
/* Explicit stationary idle-only qualification; no automatic use. */
vlinker_follow_result_t vlinker_follow_idle_run(const vlinker_raw_io_t *io);
/* One bounded read of the 13 statically audited BA/5176 groups. */
vlinker_follow_result_t vlinker_follow_all_run(const vlinker_raw_io_t *io,bool idle);
/* Offline-qualified, bounded stationary-idle collector. No live command
 * is wired to this entry point. Caller must exclusively own the transport
 * and enforce stationary operation throughout. All requested rounds are
 * published atomically only after verified close/restoration/postflight;
 * on failure the output buffer is zeroed and rounds_completed is zero.
 * Capacity counts round objects, not bytes. No retries or auto reconnect. */
vlinker_follow_result_t vlinker_follow_collect_idle_run(
    const vlinker_raw_io_t *io,unsigned rounds,
    vlinker_collect_round_t *out,size_t capacity);
unsigned vlinker_follow_selftest(void);
