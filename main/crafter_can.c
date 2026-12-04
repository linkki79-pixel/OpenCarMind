#include "crafter_can.h"

static uint16_t be16(const uint8_t *b)
{ return (uint16_t)(((uint16_t)b[0] << 8) | b[1]); }

static bool torque_value(crafter_can_sample_t *s, unsigned pos, uint16_t word, bool candidate)
{
    s->raw[pos]=word;
    uint16_t v=word&0x1FFF;
    if(v>=0x1FFE)return false;
    s->value[pos]=v*0.25f-500.0f;
    s->valid_mask|=(uint8_t)(1u<<pos);
    if(candidate)s->candidate_mask|=(uint8_t)(1u<<pos);
    return true;
}

static bool even_torque_parity(uint16_t word, uint8_t d5)
{
    unsigned parity=(d5>>7)&1u;
    for(unsigned bit=0;bit<16;bit++)parity^=(word>>bit)&1u;
    return parity==0;
}

static uint8_t clutch_state(uint8_t mask)
{
    switch(mask){
        case 0x20:return 0x10;
        case 0x40:return 0x01;
        case 0x80:return 0x04;
        case 0xA0:return 0x08;
        case 0xC0:return 0x02;
        default:return 0x80;
    }
}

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
    } else if(id==0x212) {
        out->kind=CRAFTER_CAN_ENGINE_REQUESTS;
        for(unsigned j=0;j<3;j++)torque_value(out,j,be16(data+2+2*j),true);
        out->raw[3]=be16(data); /* idle-target word retained without assumed scale */
        out->egs_ack_bit=(data[6]&0x40)!=0;
        out->egs_enable_bit=(data[6]&0x20)!=0;
    } else if(id==0x218) {
        out->kind=CRAFTER_CAN_SHIFT_REQUEST;
        uint16_t w=out->raw[0]=be16(data);
        out->target_gear_raw=data[2]>>4;
        out->actual_gear_raw=data[2]&15;
        out->clutch_mask_raw=data[3]&0xE0;
        out->clutch_ecu_state=clutch_state(out->clutch_mask_raw);
        out->shift_bit_candidate=(data[3]&2)!=0;
        out->manual_bit_candidate=(data[3]&1)!=0;
        out->torque_toggle=(w&0x8000)!=0;
        out->torque_min_flag=(w&0x4000)!=0;
        out->torque_max_flag=(w&0x2000)!=0;
        out->torque_parity_ok=even_torque_parity(w,data[5]);
        uint16_t v=w&0x1FFF;
        if(!out->torque_min_flag && !out->torque_max_flag)out->request_state=CRAFTER_REQUEST_NONE;
        else if(!out->torque_parity_ok)out->request_state=CRAFTER_REQUEST_BAD_PARITY;
        else if(v==0x1FFF)out->request_state=CRAFTER_REQUEST_UNAVAILABLE;
        else if(out->torque_min_flag && out->torque_max_flag)out->request_state=CRAFTER_REQUEST_CONFLICT;
        else if(v==0x1FFE)out->request_state=CRAFTER_REQUEST_CEILING;
        else {
            out->request_state=out->torque_min_flag?CRAFTER_REQUEST_MIN:CRAFTER_REQUEST_MAX;
            torque_value(out,0,w,true);
            /* BA's receive arithmetic truncates to 0.1 Nm before subtracting
               the offset; nominal wire resolution is 0.25 Nm. */
            out->value[1]=((int)(v*25u/10u)-5000)*0.1f;
            out->valid_mask|=2;
            out->candidate_mask|=2;
        }
    } else if(id==0x418) {
        out->kind=CRAFTER_CAN_SHIFT_STATUS;
        out->target_gear_raw=data[4]>>4;
        out->actual_gear_raw=data[4]&15;
        out->shift_bit_candidate=(data[3]&0x20)!=0;
        out->gearbox_temp_raw=data[2];
        out->raw[0]=data[2];
        if(data[2]!=255){
            out->value[0]=(float)((int)data[2]-50);
            out->valid_mask=out->candidate_mask=1;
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
