/* Experimental offline decoder for Crafter 2.5 TDI BA/5176.
 * It has no transport, does not transmit and is not enabled in the firmware.
 * A decoded value is a static-research result, not a road-validated measurement. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CRAFTER_CAN_NONE = 0, CRAFTER_CAN_RPM, CRAFTER_CAN_TORQUE, CRAFTER_CAN_FUEL
} crafter_can_kind_t;

typedef struct {
    crafter_can_kind_t kind;
    uint16_t raw[4];       /* complete big-endian wire words, including flags */
    float value[4];        /* RPM, Nm or L/h; use only bits set in valid_mask */
    uint8_t valid_mask;
    uint8_t candidate_mask; /* valid values whose physical scale still needs vehicle validation */
    uint8_t status_raw;     /* 0x608 D7, independent of fuel-word validity */
    bool status_matches_ba_layout; /* BA encoder leaves D7 bit 6 clear */
    bool dpf_text_bit;      /* text-warning candidate, not an active-regeneration state */
    bool heater_request_bit; /* DPF or oxidation catalyst load-request candidate */
} crafter_can_sample_t;

/* Standard 11-bit, non-RTR frames, exactly eight data bytes. True means recognized,
 * not that every signal is available. Unrecognized or malformed frames clear out. */
bool crafter_ba_can_decode(uint32_t id, bool extended, bool remote, const uint8_t *data,
                           size_t len, crafter_can_sample_t *out);
