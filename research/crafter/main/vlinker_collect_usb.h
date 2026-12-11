/* MIT. ESP USB bench bridge; never writes to the vehicle. */
#pragma once
#include "vlinker_collect_wire.h"
typedef bool (*vcusb_active_fn)(void *);
/* One publisher at a time; console task handles ACK independently.
 * Returns true only for the matching host durable-commit acknowledgement.
 * No automatic retransmission. The caller must enforce lease/STOP. */
bool vcusb_publish(const uint8_t *,size_t,vcusb_active_fn,void *);
bool vcusb_ack_command(const char *);
void vcusb_cancel(void);
