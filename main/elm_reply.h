#pragma once
#include <stddef.h>
#include <stdint.h>

/* Parse one complete ATH0/CAF1 reply. prefix is the expected application
 * service and identifier in hex. expected_bytes includes that prefix (0:
 * accept the declared/observed length). Returns data bytes after prefix,
 * or -1 without modifying out. No arbitrary substring search, no merging
 * distinct ECU replies. A headers-off reply does not prove sender identity. */
int elm_reply_data(const char *reply, const char *prefix, size_t expected_bytes,
                   uint8_t *out, size_t capacity);
/* CAN Mode 09: a count byte and exactly that many fixed-size items.
 * Reject wrong service, partial/multiple messages and count/length mismatches. */
int elm_vehicle_info(const char *reply,uint8_t pid,size_t item_size,
                     uint8_t *out,size_t cap,unsigned max_items);
#include <stdbool.h>

typedef int (*elm_reply_tx_t)(const char *, char *, size_t, uint32_t);
typedef enum {
    ELM_FILTER_OK, ELM_FILTER_READ_FAILED, ELM_FILTER_UNSUPPORTED, ELM_FILTER_REINIT,
    ELM_FILTER_LINK_CHANGED
} elm_filter_result_t;
/* Apply an explicit receive filter, read once, and restore on the SAME link.
 * active may turn false for a stop/search; same_link remains true until the
 * transport epoch changes or the link goes down. Never restore on a new link.
 * The caller must stop polling and confirm reset on REINIT or LINK_CHANGED.
 * This sequence is for the single owning OBD task, not concurrent transactions. */
elm_filter_result_t elm_filtered_read(elm_reply_tx_t tx, bool (*active)(void), bool (*same_link)(void),
                                      const char *header, const char *query,
                                      char *reply, size_t cap, uint32_t timeout_ms, int *received);
/* Bounded, read-only Mode 09 capability/identity acquisition. Never invent
 * a missing CVN; only COMPLETE may be used for a strict storage key.
 * The caller must reset the adapter on FILTER_REINIT. */
typedef enum {
    ELM_IDENT_NOT_ATTEMPTED=0, ELM_IDENT_COMPLETE, ELM_IDENT_LINK_CHANGED,
    ELM_IDENT_FILTER_UNSUPPORTED, ELM_IDENT_FILTER_REINIT, ELM_IDENT_BITMAP_INVALID,
    ELM_IDENT_VIN_UNSUPPORTED, ELM_IDENT_CALID_UNSUPPORTED, ELM_IDENT_CVN_UNSUPPORTED,
    ELM_IDENT_VIN_UNAVAILABLE, ELM_IDENT_VIN_CONFLICT, ELM_IDENT_CALID_UNAVAILABLE,
    ELM_IDENT_CVN_UNAVAILABLE, ELM_IDENT_COUNT_MISMATCH
} elm_identity_result_t;
typedef struct {
    bool bitmap_known, vin_read;
    uint8_t bitmap[4], vin[17], calids[64], cvns[16];
    uint8_t calid_count, cvn_count;
} elm_vehicle_identity_t;
elm_identity_result_t elm_read_vehicle_identity(elm_reply_tx_t tx,bool (*active)(void),bool (*same_link)(void),
    const char *rx,const char *broadcast_vin,uint32_t timeout_ms,elm_vehicle_identity_t *out);
const char *elm_identity_result_name(elm_identity_result_t result);
/* Identity evidence for estimates, independent of persistence. Legacy opt-in
 * must match a local record byte for byte; missing CVN is never synthesized. */
bool elm_identity_verified(const elm_vehicle_identity_t *id,elm_identity_result_t result);
#define ELM_LEGACY_PIN_MAX 180
/* Returns the exact local pin text length, excluding NUL, or -1. */
int elm_legacy_identity_format(const elm_vehicle_identity_t *id,elm_identity_result_t result,
    char protocol,const char *header,char *out,size_t cap);
bool elm_legacy_identity_matches(const elm_vehicle_identity_t *id,elm_identity_result_t result,
    char protocol,const char *header,const char *record,size_t len);


/* A C1 capture row in the existing raw CSV. Bounded normalized adapter text,
 * encoded as hex; the requested filter is NOT an observed CAN sender ID. */
#define ELM_CAPTURE_LINE_MAX 640
typedef enum {
    ELM_CAPTURE_SKIPPED, ELM_CAPTURE_FILTER_UNSUPPORTED, ELM_CAPTURE_FILTER_REINIT,
    ELM_CAPTURE_READ_FAILED, ELM_CAPTURE_LINK_CHANGED, ELM_CAPTURE_BAD_REPLY,
    ELM_CAPTURE_FRAMING_OK
} elm_capture_status_t;
int elm_capture_line(char *out, size_t cap, int64_t start_ms, int64_t end_ms,
                     const char *request, const char *tx_header, const char *rx_header,
                     elm_capture_status_t status, const char *reply);
