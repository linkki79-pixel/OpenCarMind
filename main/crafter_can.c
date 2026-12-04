#include "crafter_can.h"

static uint16_t be16(const uint8_t *b)
{ return (uint16_t)(((uint16_t)b[0] << 8) | b[1]); }

bool crafter_ba_can_decode(uint32_t id, bool extended, bool remote, const uint8_t *data,
                           size_t len, crafter_can_sample_t *out)
{
    if (!out) return false;
    *out = (crafter_can_sample_t){0};
    if (extended || remote || !data || len != 8 || id > 0x7FF) return false;
    if (id == 0x308) {
        out->kind = CRAFTER_CAN_RPM;
        out->raw[0] = be16(data + 1);
        if (out->raw[0] <= 12000) {
            out->value[0] = out->raw[0];
            out->valid_mask = 1;
        }
    } else if (id == 0x312) {
        out->kind = CRAFTER_CAN_TORQUE;
        for (unsigned i = 0; i < 4; i++) {
            out->raw[i] = be16(data + 2 * i);
            uint16_t v = out->raw[i] & 0x1FFF;
            /* 0x1FFE is the encoder's ceiling. Neither ceiling nor reserved value
               identifies an exact torque. Preserve the word for offline inspection. */
            if (v >= 0x1FFE) continue;
            out->value[i] = v * 0.25f - 500.0f;
            out->valid_mask |= 1u << i;
        }
    } else if (id == 0x608) {
        out->kind = CRAFTER_CAN_FUEL;
        uint32_t v = out->raw[0] = be16(data + 5);
        out->status_raw = data[7];
        out->status_matches_ba_layout = (data[7] & 0x40) == 0;
        if (out->status_matches_ba_layout) {
            out->dpf_text_bit = (data[7] & 0x20) != 0;
            out->heater_request_bit = (data[7] & 0x10) != 0;
        }
        /* BA encodes a centi-L/h candidate x as floor(694*x/217), capped at
           0xFFFE. Only accept words produced by that exact integer transform. */
        if (v < 0xFFFE) {
            uint32_t x = (v * 217u + 693u) / 694u;
            if (x * 694u / 217u == v) {
                out->value[0] = x * 0.01f;
                out->valid_mask = out->candidate_mask = 1;
            }
        }
    } else {
        return false;
    }
    return true;
}
