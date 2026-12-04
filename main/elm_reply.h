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
