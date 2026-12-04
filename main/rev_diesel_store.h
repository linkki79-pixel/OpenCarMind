/* Diesel persistence, separate from rev_state.bin. One caller owns scratch.
 * Versioned fixed-width record, full identity equality, dual slots, CRC32.
 * No RTC or stale uptime values in the file; restore is not prediction permission. */
#pragma once
#include "rev_diesel.h"
#include "custom_pids.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define REV_DIESEL_ID_ITEMS 4
#define REV_DIESEL_STORE_VERSION 1u
#define REV_DIESEL_PATH_MAX 128

typedef struct {
    char cmd[12], prefix[12], unit[8], formula[64], header[8];
    char reply_pattern[129], reply_header[4];
    uint8_t reply_bytes, role;
} rev_diesel_role_key_t;

typedef struct {
    uint8_t vin[17], calids[16*REV_DIESEL_ID_ITEMS], cvns[4*REV_DIESEL_ID_ITEMS];
    uint8_t count, protocol, header[3], fuel_type, source;
    uint8_t supported[32];
    rev_diesel_role_key_t proxy, request;
} rev_diesel_store_key_t;

/* Exact J1979 CAN application data after the single-item/count byte. Build
 * a canonical identity from a verified physical engine, never broadcast VIN alone.
 * 1..4 matching CALID/CVN items; no missing/placeholder identity. */
bool rev_diesel_store_key_make(rev_diesel_store_key_t *out,const uint8_t vin[17],
    const uint8_t *calids,const uint8_t *cvns,unsigned count,char protocol,
    const char *header,int fuel_type,rev_diesel_label_t source,const uint8_t supported[32],
    const custom_pid_t *proxy,const custom_pid_t *request);
bool rev_diesel_store_key_valid(const rev_diesel_store_key_t *key);
/* Compact path locator, NOT an identity check. Full key is checked in each slot. */
bool rev_diesel_store_path(char *out,size_t cap,const char *directory,const rev_diesel_store_key_t *key);

typedef enum { REV_DIESEL_STORE_EMPTY=0, REV_DIESEL_STORE_LOADED,
    REV_DIESEL_STORE_RECOVERED, REV_DIESEL_STORE_BLOCKED, REV_DIESEL_STORE_IO } rev_diesel_store_result_t;

/* Scratch is deliberately caller-owned (PSRAM on the board, no large stack). */
typedef struct {
    uint8_t magic[4];
    uint32_t version, payload_size, generation;
    rev_diesel_store_key_t key;
    uint8_t reserved[2];
    rev_diesel_checkpoint_t checkpoint;
} rev_diesel_store_record_t;

typedef struct {
    rev_diesel_store_record_t slot;
} rev_diesel_store_scratch_t;

/* Output model unchanged on failure. Missing is distinct from invalid/foreign
 * state; an unsupported version or foreign valid record blocks overwrite. */
rev_diesel_store_result_t rev_diesel_store_load(const char *base,const rev_diesel_store_key_t *key,
    rev_diesel_t *model,rev_diesel_store_scratch_t *scratch,uint32_t *generation);
bool rev_diesel_store_save(const char *base,const rev_diesel_store_key_t *key,const rev_diesel_t *model,
    rev_diesel_store_scratch_t *scratch,uint32_t *generation);

#ifdef __cplusplus
}
#endif
