/* User-defined PIDs loaded from the SD card (EngineLink/Torque-style CSV). */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define CUSTOM_PID_MAX 8
typedef enum { CUSTOM_DIESEL_NONE=0, CUSTOM_DIESEL_PROFILE, CUSTOM_DIESEL_FUEL_PROXY,
               CUSTOM_DIESEL_INJ_REQUEST } custom_diesel_role_t;

typedef struct {
    char cmd[12];       /* e.g. "0105", "222813" (mode + PID/DID hex) */
    char prefix[12];    /* expected reply prefix: mode+0x40 then the PID hex, e.g. "4105", "622813" */
    char name[16];
    char unit[8];
    char formula[64];   /* A, B, ... with + - * / ( ) and {A:3} bit extraction */
    char header[8];     /* "" or "0" = functional; else e.g. "7E0" (11-bit CAN only) */
    uint8_t diesel_cylinders; /* opt-in: total mg per cylinder per four-stroke cycle */
    uint8_t reply_bytes;      /* opt-in: exact application reply length, including prefix */
    char reply_pattern[129];  /* optional two characters per data byte, excluding prefix */
    char reply_header[4];     /* optional explicit 11-bit receive filter */
    bool reply_capture;      /* explicit research opt-in: store adapter replies in .raw */
    custom_diesel_role_t diesel_role; /* opt-in after independent source validation */
} custom_pid_t;

/* Parse CONFIG path; returns number loaded (0 if the file is missing). Writes an example file if none exists. */
size_t custom_pids_load(const char *path, custom_pid_t *out, size_t max);
/* Evaluate formula against the data bytes. Returns false on a syntax error or missing byte. */
bool   custom_pid_eval(const char *formula, const uint8_t *bytes, int n, float *result);
/* Fuel inputs must not turn a bad formula into a valid zero. */
bool   custom_pid_eval_strict(const char *formula, const uint8_t *bytes, int n, float *result);
/* A missing or ambiguous injection definition is not a fuel source. */
int    custom_pid_injection_index(const custom_pid_t *pids, size_t n);
/* Fixed data-byte signatures: hex pair, ?? any, ** not FF, ++ neither 00 nor FF. */
bool   custom_pid_pattern_valid(const char *pattern, size_t bytes);
bool   custom_pid_pattern_matches(const char *pattern, const uint8_t *data, size_t bytes);
/* Coalesce only explicit pattern-checked, receive-filtered non-injection rows. */
uint8_t custom_pid_query_mask(const custom_pid_t *pids, size_t count, size_t index);
bool custom_pid_decode(const custom_pid_t *pid, const uint8_t *data, size_t bytes, float *result);

bool custom_pid_diesel_profile(const custom_pid_t *pids, size_t count);
int custom_pid_diesel_role_index(const custom_pid_t *pids, size_t count, custom_diesel_role_t role);
const char *custom_pid_diesel_role_name(custom_diesel_role_t role);
