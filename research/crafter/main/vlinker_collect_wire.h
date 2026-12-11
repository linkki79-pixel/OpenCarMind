/* MIT. OCG2 bounded USB transfer framing; CRC is not authentication. */
#pragma once
#include "vlinker_collect_supervisor.h"
#define VCU_CHUNK 96u
#define VCU_LINE_MAX 256u
typedef bool (*vcu_line_fn)(void *,const char *);
typedef enum { VCU_ACK_INVALID, VCU_ACK_OK, VCU_ACK_FAIL } vcu_ack_t;
/* Only complete OCG2 records produced after R01 acceptance are sent.
 * Unique nonzero token per transfer, no retransmission. All lines end at
 * the caller's newline boundary; line callback must return false on STOP. */
bool vcu_emit(const uint8_t *,size_t,uint64_t,vcu_line_fn,void *);
uint32_t vcu_record_crc(const uint8_t *,size_t);
vcu_ack_t vcu_parse_ack(const char *,uint64_t,uint32_t);
