/* Experimental offline decoder for Crafter 2.5 TDI BA/5176.
 * It has no transport, does not transmit and is not enabled in the firmware.
 * A decoded value is a static-research result, not a road-validated measurement. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CRAFTER_CAN_NONE = 0, CRAFTER_CAN_RPM, CRAFTER_CAN_TORQUE, CRAFTER_CAN_FUEL,
    CRAFTER_CAN_ENGINE_REQUESTS, CRAFTER_CAN_SHIFT_REQUEST, CRAFTER_CAN_SHIFT_STATUS,
    CRAFTER_CAN_KIND_COUNT
} crafter_can_kind_t;

typedef enum {
    CRAFTER_REQUEST_NONE=0, CRAFTER_REQUEST_MIN, CRAFTER_REQUEST_MAX,
    CRAFTER_REQUEST_CONFLICT, CRAFTER_REQUEST_BAD_PARITY,
    CRAFTER_REQUEST_UNAVAILABLE, CRAFTER_REQUEST_CEILING
} crafter_request_state_t;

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
    /* 218/418: raw target/actual gear nibbles, never inferred from torque.
       Gear and clutch fields are outside the 218 torque parity coverage. */
    uint8_t target_gear_raw, actual_gear_raw;
    uint8_t clutch_mask_raw;  /* 218 D3 & E0 */
    uint8_t clutch_ecu_state; /* BA mapping, 80 = other/unknown */
    bool shift_bit_candidate, manual_bit_candidate;
    /* 218: value[0] nominal wire Nm; value[1] BA integer-decoded Nm.
       Request flags and parity are not a verdict on acceptance by ECU. */
    bool torque_toggle, torque_min_flag, torque_max_flag, torque_parity_ok;
    crafter_request_state_t request_state;
    /* 212: raw flags, independent of torque values. */
    bool egs_ack_bit, egs_enable_bit;
    /* 418 temperature: value[0] candidate Celsius; FF unavailable. */
    uint8_t gearbox_temp_raw;
} crafter_can_sample_t;

/* Standard 11-bit, non-RTR frames, exactly eight data bytes. True means recognized,
 * not that every signal is available. Unrecognized or malformed frames clear out. */
bool crafter_ba_can_decode(uint32_t id, bool extended, bool remote, const uint8_t *data,
                           size_t len, crafter_can_sample_t *out);
