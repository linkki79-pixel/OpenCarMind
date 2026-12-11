/* MIT. Offline-only diesel research adapter for the existing R.E.V encoder
 * and rev_fuel_t learner. No actuator, NVS, SD learner state or live output. */
#pragma once
#include "rev_learn.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RCS_BINS 5u
#define RCS_CHANNELS 10u
#define RCS_INPUT (RCS_BINS*RCS_CHANNELS*3u)
#define RCS_PROFILE "074906032BA 5176"
#define RCS_MAX_LABELS REV_LABEL_RING

typedef enum { RCS_SIMULATED=1, RCS_RECORDED_CANDIDATE=2 } rcs_origin_t;
typedef enum { RCS_OK, RCS_BAD_SOURCE, RCS_BAD_TIME, RCS_BAD_FEATURE,
    RCS_BAD_LABEL, RCS_UNALIGNED, RCS_BAD_STATE, RCS_ENCODER_ERROR,
    RCS_OUTLIER } rcs_result_t;
/* Each field is a real ordinary-OBD observation with its own acceptance
 * clock. valid is a bitset in the existing model's 10-channel order.
 * Caller must prove source, same run/epoch and timestamps before marking
 * accepted; an old cached row is not a new sample. */
typedef struct {
    uint16_t valid;
    float value[RCS_CHANNELS];
    int64_t accepted_ms[RCS_CHANNELS];
} rcs_bin_t;
typedef struct {int64_t accepted_ms; uint8_t bytes[24];} rcs_label_t;
typedef struct {
    char calid[sizeof RCS_PROFILE];
    uint64_t run;
    uint32_t epoch;
    int64_t end_ms;
    rcs_origin_t origin;
    bool accepted;
    unsigned labels_n;
    rcs_bin_t bins[RCS_BINS];
    rcs_label_t labels[RCS_MAX_LABELS];
} rcs_window_t;
typedef struct {float input[RCS_INPUT],lo_lph,hi_lph,mean_lph;} rcs_prepared_t;

/* Exact group15 interval, no extrapolation of upper-clipped wire code. */
bool rcs_group15_fuel(const uint8_t bytes[24],float *lo,float *hi);
rcs_result_t rcs_prepare(const rcs_window_t *,rcs_prepared_t *);
/* Actual encoder is supplied by the existing model owner; z has 64
 * values, without bias. Test fixtures never claim vehicle provenance. */
typedef bool (*rcs_encode_fn)(void *,const float input[RCS_INPUT],float z[REV_NF-1]);

/* Caller-owned research state (~75KiB), isolated from rev_task.c's s_fuel.
 * No save or promotion API. Train and final evaluation cannot overlap.
 * Single run/epoch/origin, chronological nonoverlapping 5s windows. */
typedef struct {
    rev_fuel_t fuel;
    uint64_t run;
    uint32_t epoch;
    rcs_origin_t origin;
    int64_t last_end_ms;
    unsigned trained,evaluated;
    bool initialized,frozen;
    double prior_abs_error,learned_abs_error;
    double prior_interval_error,learned_interval_error;
} rcs_shadow_t;
bool rcs_shadow_init(rcs_shadow_t *,uint64_t,uint32_t,rcs_origin_t);
rcs_result_t rcs_shadow_train(rcs_shadow_t *,const rcs_window_t *,rcs_encode_fn,void *);
bool rcs_shadow_freeze(rcs_shadow_t *);
rcs_result_t rcs_shadow_evaluate(rcs_shadow_t *,const rcs_window_t *,rcs_encode_fn,void *);

/* Explicit synthetic fixture for tests only. No live path calls it. */
void rcs_sim_window(rcs_window_t *,int64_t,uint8_t);

#ifdef __cplusplus
}
#endif
