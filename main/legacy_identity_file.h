#pragma once
#include "elm_reply.h"

typedef enum {
    LEGACY_ID_NO_MATCH=0, LEGACY_ID_MATCH, LEGACY_ID_CANDIDATE_WRITTEN,
    LEGACY_ID_CANDIDATE_PRESENT, LEGACY_ID_IO_ERROR
} legacy_id_file_result_t;

/* Caller owns the storage lock. Never writes the active pin. A candidate is
 * created exclusively, only with an explicit local capture marker and no pin.
 * A candidate, whether complete or torn, is never itself an authorization. */
legacy_id_file_result_t legacy_identity_file(const char *dir,const elm_vehicle_identity_t *id,
    elm_identity_result_t result,char protocol,const char *header);
