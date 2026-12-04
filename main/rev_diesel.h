/* Diesel-only local fuel estimator. No gasoline prior or dynamic allocation.
 * One owning OBD task, reset per drive. No persisted or synthetic weights.
 * Train on distinct fresh ECU fuel observations, then freeze and validate
 * on later observations from the same feature cell and label source. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define REV_DIESEL_CELLS 64
#define REV_DIESEL_TRAIN 16
#define REV_DIESEL_CHECK 8
#define REV_DIESEL_LABEL_INTERVAL_MS 2000u
#define REV_DIESEL_SUPPORT_MS 120000u

typedef enum {
    REV_DIESEL_LABEL_NONE=0, REV_DIESEL_LABEL_PID, REV_DIESEL_LABEL_ECU_PROXY
} rev_diesel_label_t;
typedef enum {
    REV_DIESEL_FEATURE_STANDARD=1, /* rpm, calculated load, accelerator pedal */
    REV_DIESEL_FEATURE_INJECTION_REQUEST=2 /* rpm, requested mg/cycle, not measured injection */
} rev_diesel_feature_t;

typedef struct {
    rev_diesel_feature_t kind;
    float rpm, demand, auxiliary;
} rev_diesel_input_t;

typedef struct {
    uint32_t key, last_ms;
    float low[3], high[3];
    float sum, mean, check_abs, check_max, live_mae;
    uint8_t train_n, check_n;
    bool ready;
} rev_diesel_cell_t;

typedef struct {
    rev_diesel_cell_t cells[REV_DIESEL_CELLS];
    rev_diesel_label_t source;
    uint32_t last_label_ms;
    bool seen_label, latest_label_positive;
    uint32_t labels, accepted, rejected, invalidated, estimates, source_changes;
} rev_diesel_t;

/* Keep diesel identity sticky for a connection; explicit profile and
 * reported non-diesel identity conflict, and no model is trusted in conflict. */
typedef struct {
    bool configured, supported, seen_diesel, seen_other;
    int reported;
} rev_diesel_identity_t;
void rev_diesel_identity_init(rev_diesel_identity_t *id,bool configured,bool supported);
void rev_diesel_identity_report(rev_diesel_identity_t *id,int fuel_type);
bool rev_diesel_identity_suppressed(const rev_diesel_identity_t *id);
bool rev_diesel_identity_active(const rev_diesel_identity_t *id);

void rev_diesel_init(rev_diesel_t *m);
/* Call only for a new valid label whose features and rate were acquired fresh.
 * Timestamp is monotonic modulo 2^32. Rate-limit correlated samples.
 * No update from inferred fuel or injection quantity alone. */
bool rev_diesel_observe(rev_diesel_t *m, const rev_diesel_input_t *in,
                        rev_diesel_label_t source, float lph, uint32_t now_ms);
/* Estimate only in validated support, with recent successful label checks.
 * Failure leaves output unchanged. Never estimates zero/fuel cut. */
bool rev_diesel_predict(rev_diesel_t *m, const rev_diesel_input_t *in,
                        uint32_t now_ms, float *lph);
unsigned rev_diesel_ready_cells(const rev_diesel_t *m);
#ifdef __cplusplus
}
#endif
