/* MIT. Bounded BA/5176 collector supervision, independent of BLE and disk.
 * Single owner/task only. No implicit vehicle command or permission grant. */
#pragma once
#include "vlinker_raw_test.h"

#define VCS_RECORD_HEADER 32u
#define VCS_RECORD_ROUND (16u+33u*VLINKER_GROUP_COUNT)
#define VCS_RECORD_MAX (VCS_RECORD_HEADER+VCS_RECORD_ROUND*VLINKER_COLLECT_MAX_ROUNDS+4u)
#define VCS_MAX_BATCHES 32u
#define VCS_FRESH_MS 15000u
#define VCS_STATIONARY_FRESH_MS 1000u

typedef enum {
    VCS_IDLE, VCS_READY, VCS_WAIT_LINK, VCS_DONE, VCS_STOPPED,
    VCS_FENCED, VCS_STORAGE_ERROR
} vcs_state_t;

typedef struct {
    uint64_t now_ms, permit_id, stationary_checked_ms;
    uint32_t epoch; /* strictly increasing for every fresh physical link within this boot */
    bool authorized, stationary, safe, connected, verified_adapter, exclusive, ordinary_ready;
} vcs_gate_t;

/* The owner supplies a live independent stationary/STOP/safe-mode guard
 * with the same monotonic clock as raw->now_ms. The underlying blocking
 * command/quiet callbacks MUST enforce that guard throughout their wait.
 * Boundary checks below are not a replacement for continuous supervision.
 * On a fresh epoch the existing BLE/ELM owner must verify the saved adapter,
 * reset and initialize ordinary OBD, and acquire exclusive ownership.
 * No live firmware binding exists until that integration is qualified.
 * persist must commit durably before returning true, and not touch transport. */
typedef bool (*vcs_gate_fn)(void *,vcs_gate_t *);
typedef bool (*vcs_persist_fn)(void *,const uint8_t *,size_t);
typedef struct {
    void *ctx;
    vcs_gate_fn gate;
    vcs_persist_fn persist;
} vcs_ops_t;

typedef struct {
    vcs_state_t state;
    uint64_t permit_id, lease_until_ms, last_clock_ms, next_due_ms;
    uint32_t epoch, batches, attempts;
    unsigned rounds,max_batches,wait_step;
    bool simulated,need_new_epoch,latest_valid;
    vlinker_collect_round_t latest;
} vcs_t;

/* Initialize the state object to zero (VCS_IDLE) before first use.
 * Nonzero permit_id also identifies this unique run in the journal. Never
 * reuse it after a boot or renewed authorization. Lease uses monotonic ms. */
bool vcs_start(vcs_t *,uint64_t permit_id,uint64_t now_ms,uint64_t lease_until_ms,
               unsigned rounds,unsigned max_batches,bool simulated);
/* Caller-owned scratch and encoded buffer. One bounded acquisition per step.
 * No busy-loop, no automatic application retry, no reset of a fenced channel. */
vcs_state_t vcs_step(vcs_t *,const vcs_ops_t *,const vlinker_raw_io_t *,
                     vlinker_collect_round_t *,size_t,uint8_t *,size_t);
void vcs_stop(vcs_t *);
/* Historical data remains in the journal, never exposed as a fresh sample
 * while disconnected, fenced, expired, waiting, stopped or on another epoch. */
bool vcs_latest(const vcs_t *,const vcs_gate_t *,vlinker_collect_round_t *);
/* OCG2 v2 little-endian record, CRC32 over header+payload. Raw values only,
 * no calibrated units, UTC inference, VIN or adapter address. */
size_t vcs_encode(uint8_t *,size_t,uint64_t,uint32_t,uint32_t,uint64_t,bool,
                  const vlinker_collect_round_t *,unsigned);
