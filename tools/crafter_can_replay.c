/* Offline candump -L decoder. No CAN sockets, device access or transmissions.
 * Build: cc -std=c11 -O2 -Wall -Wextra -Imain tools/crafter_can_replay.c main/crafter_can.c -o crafter_can_replay
 * Usage: crafter_can_replay can0 < capture.log > decoded.csv */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "crafter_can.h"

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_hex(const char *s, unsigned n, unsigned *out)
{
    unsigned v = 0;
    for (unsigned i = 0; i < n; i++) {
        int h = hexval(s[i]);
        if (h < 0) return false;
        v = (v << 4) | (unsigned)h;
    }
    *out = v;
    return true;
}

/* Return 1 for a selected classic data frame, 0 for an ignored record, -1 for malformed text.
 * Candump prints extended IDs as eight hex digits. CAN FD and RTR frames are not decoded. */
static int parse_line(const char *line, const char *channel, double *time, unsigned *id,
                      uint8_t data[8])
{
    char stamp[64], iface[64], frame[128];
    int end = 0;
    if (sscanf(line, "%63s %63s %127s %n", stamp, iface, frame, &end) != 3 || !end || line[end])
        return -1;
    if (strcmp(iface, channel) != 0) return 0;
    char *tail;
    if (stamp[0] != '(') return -1;
    double t = strtod(stamp + 1, &tail);
    if (tail == stamp + 1 || strcmp(tail, ")") != 0 || !isfinite(t) || t < 0) return -1;
    const char *hash = strchr(frame, '#');
    if (!hash) return -1;
    if (hash - frame == 8) return 0;
    if (hash - frame != 3 || !parse_hex(frame, 3, id) || *id > 0x7FF) return -1;
    if (hash[1] == '#' || hash[1] == 'R' || hash[1] == 'r') return 0;
    size_t digits = strlen(hash + 1);
    if (digits > 16 || digits % 2) return -1;
    for (size_t i = 0; i < digits / 2; i++) {
        unsigned v;
        if (!parse_hex(hash + 1 + 2 * i, 2, &v)) return -1;
        data[i] = (uint8_t)v;
    }
    /* Real captures also contain valid short frames for other CAN IDs. */
    if (*id != 0x308 && *id != 0x312 && *id != 0x608 && *id != 0x212 && *id != 0x218 && *id != 0x418) return 0;
    if (digits != 16) return -1;
    *time = t;
    return 1;
}

static void field(const crafter_can_sample_t *s, unsigned i)
{
    if (s->valid_mask & (1u << i)) printf("%.2f", (double)s->value[i]);
}

/* Keep all raw gear codes, but only label common six-speed/neutral/reverse
 * candidates. The enum is a public comparative matrix, not J514 calibration. */
static const char *gear_label(unsigned v)
{
    static const char *const labels[]={"N","1","2","3","4","5","6"};
    if(v<7)return labels[v];
    return v==11?"R":"";
}

static void shift_fields(const crafter_can_sample_t *s)
{
    bool a=s->kind==CRAFTER_CAN_ENGINE_REQUESTS;
    bool b=s->kind==CRAFTER_CAN_SHIFT_REQUEST;
    bool c=s->kind==CRAFTER_CAN_SHIFT_STATUS;
    /* Three 212 torque candidates and two raw response bits. */
    for(unsigned j=0;j<3;j++){putchar(',');if(a)field(s,j);}
    putchar(',');if(a)printf("%d",s->egs_ack_bit);
    putchar(',');if(a)printf("%d",s->egs_enable_bit);
    /* 218 request, flags, parity and state. */
    putchar(',');if(b)field(s,0);
    putchar(',');if(b)field(s,1);
    putchar(',');if(b)printf("%d",s->torque_toggle);
    putchar(',');if(b)printf("%d",s->torque_min_flag);
    putchar(',');if(b)printf("%d",s->torque_max_flag);
    putchar(',');if(b)printf("%d",s->torque_parity_ok);
    static const char *const states[]={"none","min","max","conflict","bad_parity","unavailable","ceiling"};
    putchar(',');if(b)fputs(states[s->request_state],stdout);
    /* Gear fields remain raw and candidate-labelled even if torque parity fails. */
    putchar(',');if(b||c)printf("%u",s->target_gear_raw);
    putchar(',');if(b||c)printf("%u",s->actual_gear_raw);
    putchar(',');if(b||c)fputs(gear_label(s->target_gear_raw),stdout);
    putchar(',');if(b||c)fputs(gear_label(s->actual_gear_raw),stdout);
    putchar(',');if(b)printf("%02X",s->clutch_mask_raw);
    putchar(',');if(b)printf("%02X",s->clutch_ecu_state);
    putchar(',');if(b||c)printf("%d",s->shift_bit_candidate);
    putchar(',');if(b)printf("%d",s->manual_bit_candidate);
    putchar(',');if(c)printf("%u",s->gearbox_temp_raw);
    putchar(',');if(c)field(s,0);
}

int main(int argc, char **argv)
{
    if (argc != 2 || !argv[1][0] || strlen(argv[1]) > 63) {
        fprintf(stderr, "Usage: %s interface < candump.log > decoded.csv\n", argv[0]);
        return 2;
    }
    const char *channel = argv[1];
    char line[512];
    size_t rows = 0, ignored = 0, malformed = 0, backwards = 0;
    double last[CRAFTER_CAN_KIND_COUNT] = {0};
    bool seen[CRAFTER_CAN_KIND_COUNT] = {false};
    puts("time_s,can_id,data_hex,interval_s,rpm,torque_static_nm,torque_max_atl_nm,"
         "torque_max_nm,torque_min_nm,fuel_lph_candidate,status_d7_hex,"
         "dpf_text_bit_candidate,heater_request_bit_candidate,status_matches_ba_layout,"
         "driver_torque_nm_candidate,alternate_driver_torque_nm_candidate,esp_torque_nm_candidate,"
         "egs_ack_bit,egs_enable_bit,egs_request_nm_candidate,egs_ecu_decoded_nm_candidate,egs_toggle,egs_min_flag,egs_max_flag,"
         "egs_parity_ok,egs_request_state,target_gear_raw,actual_gear_raw,target_gear_candidate,"
         "actual_gear_candidate,clutch_mask_hex,clutch_ecu_state_hex,shift_bit_candidate,"
         "manual_bit_candidate,gearbox_temp_raw,gearbox_temp_c_candidate");
    while (fgets(line, sizeof line, stdin)) {
        if (!strchr(line, '\n') && !feof(stdin)) {
            int c;
            while ((c = getchar()) != EOF && c != '\n') {}
            malformed++;
            continue;
        }
        double t;
        unsigned id;
        uint8_t data[8];
        int rc = parse_line(line, channel, &t, &id, data);
        if (rc < 0) { malformed++; continue; }
        if (!rc) { ignored++; continue; }
        crafter_can_sample_t s;
        if (!crafter_ba_can_decode(id, false, false, data, sizeof data, &s)) { ignored++; continue; }
        printf("%.6f,%03X,", t, id);
        for (unsigned i = 0; i < 8; i++) printf("%02X", data[i]);
        putchar(',');
        if (seen[s.kind]) {
            if (t >= last[s.kind]) printf("%.6f", t - last[s.kind]);
            else backwards++;
        }
        seen[s.kind] = true;
        last[s.kind] = t;
        putchar(',');
        if (s.kind == CRAFTER_CAN_RPM) field(&s, 0);
        for (unsigned i = 0; i < 4; i++) {
            putchar(',');
            if (s.kind == CRAFTER_CAN_TORQUE) field(&s, i);
        }
        putchar(',');
        if (s.kind == CRAFTER_CAN_FUEL) field(&s, 0);
        if (s.kind == CRAFTER_CAN_FUEL) {
            printf(",%02X,", s.status_raw);
            if (s.status_matches_ba_layout) printf("%d,%d,1", s.dpf_text_bit, s.heater_request_bit);
            else printf(",,0");
        } else printf(",,,,");
        shift_fields(&s);
        putchar('\n');
        rows++;
    }
    fprintf(stderr, "rows=%zu ignored=%zu malformed=%zu backwards=%zu (offline candidate data)\n",
            rows, ignored, malformed, backwards);
    if (ferror(stdin) || fflush(stdout) == EOF) return 2;
    return malformed || backwards ? 1 : 0;
}
