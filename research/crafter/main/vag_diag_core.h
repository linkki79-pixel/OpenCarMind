/* MIT; pure, passive VAG diagnostics foundation. No hardware I/O.
 * Classical CAN normal addressing; TP2.0 data replay on a known channel.
 * No channel opening, flow-control transmission, session change or ECU write. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VAG_MESSAGE_MAX 128u
#define VAG_IDENTITY_MAX 64u
#define VAG_RX_MAX_MS 10000u

typedef enum { VAG_ISOTP=1, VAG_TP20=2 } vag_transport_t;
typedef enum { VAG_RX_MORE, VAG_RX_COMPLETE, VAG_RX_IGNORED, VAG_RX_INVALID } vag_rx_result_t;
typedef enum { VAG_CAP_UNKNOWN, VAG_CAP_ACK_ONLY, VAG_CAP_REJECTED, VAG_CAP_OBSERVED } vag_cap_t;
/* 'OK' is evidence of command acceptance, not of its bus behaviour.
 * The caller may keep stronger, separately verified behavioural evidence. */
vag_cap_t vag_cap_from_ack(const char *reply);
bool vag_cap_usable(vag_cap_t evidence);

typedef struct {
    uint32_t can_id;
    bool extended;
    uint8_t len;
    uint8_t bytes[8];
} vag_can_frame_t;

typedef struct {
    vag_transport_t transport;
    uint32_t sender, epoch;
    bool extended, started, invalid, complete;
    uint64_t deadline, last_ms;
    uint32_t gap_ms;
    uint16_t total, used;
    uint8_t seq;
    uint8_t data[VAG_MESSAGE_MAX];
} vag_rx_t;
/* Caller must know the sender and transport from a capture/profile.
 * For TP2.0, first_seq must be the observed next sequence of this channel.
 * Epoch changes, timeout, malformed fragments and channel close invalidate data.
 * This module never sends an ACK or opens a diagnostic channel. */
bool vag_rx_begin(vag_rx_t *rx, vag_transport_t transport, uint32_t sender,
                  bool extended, uint32_t epoch, uint8_t first_seq,
                  uint64_t now_ms, uint32_t timeout_ms, uint32_t gap_ms);
vag_rx_result_t vag_rx_feed(vag_rx_t *rx, const vag_can_frame_t *frame,
                            uint32_t epoch, uint64_t now_ms);
void vag_rx_abort(vag_rx_t *rx);
bool vag_rx_payload(const vag_rx_t *rx, const uint8_t **data, size_t *len);

typedef struct {
    uint8_t service; /* KWP 0x21 or UDS 0x22 only */
    uint16_t selector;
    uint16_t min_data, max_data; /* bytes excluding positive service and echoed identifier */
} vag_read_spec_t;
typedef enum { VAG_READ_INVALID, VAG_READ_POSITIVE, VAG_READ_NEGATIVE,
               VAG_READ_PENDING } vag_read_result_t;
bool vag_read_spec_valid(const vag_read_spec_t *spec);
vag_read_result_t vag_read_reply(const vag_read_spec_t *spec,
                                const uint8_t *msg, size_t len,
                                const uint8_t **data, size_t *data_len, uint8_t *nrc);

/* Raw measuring-block triples only. Do not invent physical scaling. */
typedef struct { uint8_t format, a, b; } vag_kwp_cell_t;
bool vag_kwp_cells(const uint8_t *data, size_t len, vag_kwp_cell_t *out,
                   size_t expected_count);

/* Explicit, local read profile; actual identity must be freshly observed on
 * the same physical endpoint/link. Not an ECU discovery or activation API.
 * This gate is for accepting an offline candidate, not permission to transmit. */
typedef struct {
    vag_transport_t transport;
    uint32_t sender;
    bool extended;
    uint8_t identity[VAG_IDENTITY_MAX];
    uint8_t identity_len;
    vag_read_spec_t read;
} vag_profile_t;
typedef struct {
    vag_transport_t transport;
    uint32_t sender, epoch;
    bool extended, observed, opt_in;
    uint8_t identity[VAG_IDENTITY_MAX];
    uint8_t identity_len;
} vag_identity_t;
bool vag_profile_matches(const vag_profile_t *profile,
                         const vag_identity_t *identity, uint32_t current_epoch);
vag_read_result_t vag_profile_reply(const vag_profile_t *profile,
                                    const vag_identity_t *identity,
                                    const vag_rx_t *rx, uint32_t current_epoch,
                                    const uint8_t **data, size_t *len, uint8_t *nrc);

/* ELM ATH1 ATS0, classical normal-addressed ISO-TP. Input excludes the
 * command echo and final prompt; no DLC column. The sender width is explicit.
 * An adapter reply contains no independent per-frame timestamps. */
#define VAG_ELM_TEXT_MAX 4096u
typedef enum { VAG_ELM_INVALID, VAG_ELM_NO_DATA, VAG_ELM_INCOMPLETE,
               VAG_ELM_COMPLETE } vag_elm_result_t;
bool vag_elm_frame(const char *line, size_t len, bool extended, vag_can_frame_t *frame);
vag_elm_result_t vag_elm_isotp_reply(const char *reply, size_t len,
                                     uint32_t sender, bool extended, uint32_t epoch,
                                     uint64_t captured_ms, vag_rx_t *rx);
