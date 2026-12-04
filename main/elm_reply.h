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
#include <stdbool.h>

typedef int (*elm_reply_tx_t)(const char *, char *, size_t, uint32_t);
typedef enum {
    ELM_FILTER_OK, ELM_FILTER_READ_FAILED, ELM_FILTER_UNSUPPORTED, ELM_FILTER_REINIT
} elm_filter_result_t;
/* Apply an explicit receive filter, read once, and ALWAYS attempt restoration.
 * The caller must stop ordinary polling and reset the adapter on REINIT.
 * This sequence is for the single owning OBD task, not concurrent transactions. */
elm_filter_result_t elm_filtered_read(elm_reply_tx_t tx, bool (*active)(void),
                                      const char *header, const char *query,
                                      char *reply, size_t cap, uint32_t timeout_ms, int *received);
