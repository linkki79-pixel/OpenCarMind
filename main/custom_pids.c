#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <math.h>
#include "esp_log.h"
#include "custom_pids.h"
#include "events.h"
#include <stdbool.h>

static const char *TAG = "custom_pid";

/* ------------------------------------------------------------ formula evaluator */
#define MAX_DEPTH 16   /* nesting of "(" and unary "-": bounds recursion on the OBD task stack */
typedef struct { const char *p; const uint8_t *b; int n; bool err; bool strict; int depth; } ev_t;

static void skip_ws(ev_t *e) { while (*e->p == ' ' || *e->p == '\t') e->p++; }

static int var_index(ev_t *e)
{
    /* A..Z = 0..25, AA..AZ = 26..51, BA.. = 52.. */
    int idx = -1;
    while (isalpha((unsigned char)*e->p)) {
        int c = toupper((unsigned char)*e->p) - 'A';
        idx = (idx < 0) ? c : (idx + 1) * 26 + c;
        e->p++;
    }
    return idx;
}

static float byte_val(ev_t *e, int idx)
{
    if (idx < 0 || idx >= e->n) { e->err = true; return 0; }
    return e->b[idx];
}

static float parse_expr(ev_t *e);

static float parse_factor(ev_t *e)
{
    skip_ws(e);
    if ((*e->p == '-' || *e->p == '(') && ++e->depth > MAX_DEPTH) { e->err = true; return 0; }
    if (*e->p == '-') { e->p++; float v = -parse_factor(e); e->depth--; return v; }
    if (*e->p == '(') {
        e->p++;
        float v = parse_expr(e);
        e->depth--;
        skip_ws(e);
        if (*e->p == ')') e->p++; else e->err = true;
        return v;
    }
    if (*e->p == '{') {               /* {A:3} -> bit 3 of byte A */
        e->p++;
        int idx = var_index(e);
        float v = byte_val(e, idx);
        skip_ws(e);
        if (*e->p == ':') {
            e->p++;
            char *end;
            long bit = strtol(e->p, &end, 10);
            if (end == e->p || bit < 0 || bit > 7) { e->err = true; return 0; }
            e->p = end;
            v = ((int)v >> bit) & 1;
        }
        skip_ws(e);
        if (*e->p == '}') e->p++; else e->err = true;
        return v;
    }
    if (isalpha((unsigned char)*e->p)) return byte_val(e, var_index(e));
    if (isdigit((unsigned char)*e->p) || *e->p == '.') return strtof(e->p, (char **)&e->p);
    e->err = true;
    return 0;
}

static float parse_term(ev_t *e)
{
    float v = parse_factor(e);
    for (;;) {
        skip_ws(e);
        if (*e->p == '*') { e->p++; v *= parse_factor(e); }
        else if (*e->p == '/') { e->p++; float d = parse_factor(e); if (e->strict && d == 0) e->err = true; v = d != 0 ? v / d : 0; }
        else return v;
    }
}

static float parse_expr(ev_t *e)
{
    float v = parse_term(e);
    for (;;) {
        skip_ws(e);
        if (*e->p == '+') { e->p++; v += parse_term(e); }
        else if (*e->p == '-') { e->p++; v -= parse_term(e); }
        else return v;
    }
}

static bool eval(const char *formula, const uint8_t *bytes, int n, float *result, bool strict)
{
    ev_t e = { .p = formula, .b = bytes, .n = n, .err = false, .strict = strict };
    float v = parse_expr(&e);
    skip_ws(&e);
    if (*e.p != 0 || (strict && !isfinite(v))) e.err = true;
    if (!e.err) *result = v;
    return !e.err;
}

bool custom_pid_eval(const char *formula, const uint8_t *bytes, int n, float *result)
{ return eval(formula, bytes, n, result, false); }

bool custom_pid_eval_strict(const char *formula, const uint8_t *bytes, int n, float *result)
{ return eval(formula, bytes, n, result, true); }

int custom_pid_injection_index(const custom_pid_t *pids, size_t n)
{
    int idx = -1;
    for (size_t i = 0; i < n; i++) if (pids[i].diesel_cylinders) {
        if (idx >= 0) return -1;
        idx = (int)i;
    }
    return idx;
}

/* ------------------------------------------------------------ CSV loader */
static void write_example(const char *path)
{
    char ex[160];
    snprintf(ex, sizeof ex, "%s", path);
    char *dot = strrchr(ex, '.');
    if (dot) strcpy(dot, ".example.csv");
    FILE *f = fopen(ex, "w");
    if (!f) return;
    fputs("# OpenCarMind custom PIDs. Copy this file to custom_pids.csv and edit. Max 8 rows.\n"
          "# Format (EngineLink style): ModePID,Description,Min,Max,Units,Formula,Header\n"
          "#  ModePID  = mode + PID/DID in hex, e.g. 0133 (mode 01 PID 33) or 22F40C (mode 22 DID F40C)\n"
          "#  Formula  = A,B,C.. are reply data bytes; + - * / ( ) and {A:3} for bit 3 of A\n"
          "#  Header   = 0 for functional (broadcast) addressing, or an 11-bit CAN ECU id such as 7E0\n"
          "# Optional eighth column DieselCylinders (1..16): only for verified total mg/cyc per cylinder.\n"
          "# Optional ninth column ReplyBytes: exact application reply length incl. service/id; physical 11-bit CAN header required.\n"
          "# Optional tenth ReplyPattern: data bytes after prefix; hex pairs, ?? any, ** except FF, ++ except 00/FF.\n"
          "# Optional eleventh ReplyHeader: exact 11-bit CAN receive ID (requires ReplyBytes and ReplyPattern).\n"
          "# Optional twelfth ReplyCapture=1: bounded research capture of filtered 21/22 reads.\n"
          "# Optional thirteenth DieselRole: diesel, fuel_proxy (L/h), injection_request (mg/cyc). Validate source first.\n"
          "# Tire pressure (TPMS) is manufacturer specific: look up your make's mode-22 DIDs and add them here.\n"
          "ModePID,Description,Min,Max,Units,Formula,Header\n"
          "0133,Baro,0,255,kPa,A,0\n"
          "010E,Timing adv,-64,63.5,deg,A/2-64,0\n", f);
    fclose(f);
}

static void trim(char *s)
{
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\r' || e[-1] == '\n' || e[-1] == '\t')) *--e = 0;
    char *b = s;
    while (*b == ' ' || *b == '\t') b++;
    if (b != s) memmove(s, b, strlen(b) + 1);
}

static bool all_hex(const char *s)
{
    for (; *s; s++) if (!isxdigit((unsigned char)*s)) return false;
    return true;
}

bool custom_pid_pattern_valid(const char *pattern, size_t bytes)
{
    if (!pattern || bytes == 0 || bytes > 64 || strlen(pattern) != 2 * bytes) return false;
    for (size_t i = 0; i < bytes; i++) {
        char a = pattern[2*i], b = pattern[2*i+1];
        if ((a == '?' || a == '*' || a == '+') && a == b) continue;
        if (!isxdigit((unsigned char)a) || !isxdigit((unsigned char)b)) return false;
    }
    return true;
}

bool custom_pid_pattern_matches(const char *pattern, const uint8_t *data, size_t bytes)
{
    if (!pattern || !data || !custom_pid_pattern_valid(pattern, bytes)) return false;
    for (size_t i = 0; i < bytes; i++) {
        char a = pattern[2*i], b = pattern[2*i+1];
        if (a == '?') continue;
        if (a == '*' || a == '+') {
            if (data[i] == 255 || (a == '+' && data[i] == 0)) return false;
            continue;
        }
        char pair[3] = {a,b,0};
        if (data[i] != (uint8_t)strtol(pair, NULL, 16)) return false;
    }
    return true;
}

uint8_t custom_pid_query_mask(const custom_pid_t *pids, size_t count, size_t index)
{
    if (!pids || index >= count || count > CUSTOM_PID_MAX) return 0;
    const custom_pid_t *a = &pids[index];
    uint8_t mask = (uint8_t)(1u << index);
    if (!a->reply_header[0] || !a->reply_pattern[0] || !a->reply_bytes || a->diesel_cylinders) return mask;
    for (size_t j = 0; j < count; j++) {
        const custom_pid_t *b = &pids[j];
        if (!b->diesel_cylinders && b->reply_pattern[0] && b->reply_bytes == a->reply_bytes &&
            !strcasecmp(a->cmd,b->cmd) && !strcasecmp(a->header,b->header) &&
            !strcasecmp(a->reply_header,b->reply_header) && !strcmp(a->prefix,b->prefix))
            mask |= (uint8_t)(1u << j);
    }
    return mask;
}

bool custom_pid_decode(const custom_pid_t *pid, const uint8_t *data, size_t bytes, float *result)
{
    if (!pid || !data || !result || !bytes || bytes > 64) return false;
    if (pid->reply_bytes && bytes + strlen(pid->prefix)/2 != pid->reply_bytes) return false;
    if (pid->reply_pattern[0] && !custom_pid_pattern_matches(pid->reply_pattern,data,bytes)) return false;
    return pid->reply_bytes || pid->diesel_cylinders
         ? custom_pid_eval_strict(pid->formula,data,(int)bytes,result)
         : custom_pid_eval(pid->formula,data,(int)bytes,result);
}

static bool read_only_service(const char *cmd)
{
    return strncmp(cmd, "01", 2) == 0 || strncmp(cmd, "09", 2) == 0 || strncmp(cmd, "21", 2) == 0 || strncmp(cmd, "22", 2) == 0;
}

size_t custom_pids_load(const char *path, custom_pid_t *out, size_t max)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        write_example(path);
        return 0;
    }
    char line[384];
    size_t n = 0;
    while (n < max && fgets(line, sizeof line, f)) {
        /* A truncated row is not a definition. Discard its remaining bytes. */
        if (!strchr(line, '\n') && !feof(f)) {
            int ch;
            while ((ch = fgetc(f)) != EOF && ch != '\n') {}
            continue;
        }
        trim(line);
        if (!line[0] || line[0] == '#') continue;
        if (strncasecmp(line, "ModePID", 7) == 0) continue;
        char *f7[13] = {0};
        int k = 0;
        char *p = line;
        f7[k++] = p;
        while (k < 13 && (p = strchr(p, ',')) != NULL) { *p++ = 0; f7[k++] = p; }
        if (k < 6) { ESP_LOGW(TAG, "skip malformed line: %s", line); continue; }
        if (strchr(f7[k-1], ',')) { sys_event(EV_WARN, "Custom PID refused: extra CSV columns"); continue; }
        for (int i = 0; i < k; i++) trim(f7[i]);
        custom_pid_t *c = &out[n];
        memset(c, 0, sizeof *c);
        /* reject, never truncate: a cut command is a different request, a cut header a different ECU */
        if (strlen(f7[0]) >= sizeof c->cmd || strlen(f7[5]) >= sizeof c->formula ||
            (k >= 7 && strlen(f7[6]) >= sizeof c->header)) {
            sys_event(EV_WARN, "Custom PID %.12s refused: a field is too long", f7[0]);
            continue;
        }
        snprintf(c->cmd, sizeof c->cmd, "%s", f7[0]);
        snprintf(c->name, sizeof c->name, "%s", f7[1]);
        snprintf(c->unit, sizeof c->unit, "%s", f7[4]);
        snprintf(c->formula, sizeof c->formula, "%s", f7[5]);
        if (k >= 7 && f7[6][0] && strcmp(f7[6], "0") != 0) snprintf(c->header, sizeof c->header, "%s", f7[6]);
        /* reply prefix: (mode + 0x40) followed by the PID digits */
        size_t L = strlen(c->cmd);
        if (L < 4 || L % 2 || !all_hex(c->cmd)) { ESP_LOGW(TAG, "bad ModePID %s", c->cmd); continue; }
        /* read-only services only: 01 current data, 09 vehicle info, 21/22 read data by local id / identifier. This file
           and the remote config can otherwise send any request to any ECU, ECU resets and writes included. */
        if (!read_only_service(c->cmd)) { sys_event(EV_WARN, "Custom PID %s refused: not a read-only service", c->cmd); continue; }
        size_t H = strlen(c->header);
        if (H && !((H == 3 || H == 6) && all_hex(c->header))) { sys_event(EV_WARN, "Custom PID header %s refused", c->header); continue; }
        if (k >= 8 && f7[7][0]) {
            char *end;
            long cylinders = strtol(f7[7], &end, 10);
            if (*end || cylinders < 1 || cylinders > 16 || strcmp(f7[4], "mg/cyc") != 0 ||
                strncmp(c->cmd, "09", 2) == 0) {
                sys_event(EV_WARN, "Custom PID %s refused: invalid diesel injection definition", c->cmd);
                continue;
            }
            c->diesel_cylinders = (uint8_t)cylinders;
        }
        if (k >= 9 && f7[8][0]) {
            char *end;
            long length = strtol(f7[8], &end, 10);
            if (*end || length <= (long)(L/2) || length > (long)(64+L/2) ||
                H != 3 || strtol(c->header, NULL, 16) > 0x7FF ||
                strtol(c->header, NULL, 16) == 0x7DF) {
                sys_event(EV_WARN, "Custom PID %s refused: invalid reply length or physical CAN header", c->cmd);
                continue;
            }
            c->reply_bytes = (uint8_t)length;
        }
        if (k >= 10 && f7[9][0]) {
            if (!c->reply_bytes || !custom_pid_pattern_valid(f7[9], c->reply_bytes-L/2)) {
                sys_event(EV_WARN, "Custom PID %s refused: invalid reply pattern", c->cmd);
                continue;
            }
            snprintf(c->reply_pattern, sizeof c->reply_pattern, "%s", f7[9]);
        }
        if (k >= 11 && f7[10][0]) {
            if (!c->reply_pattern[0] || strlen(f7[10]) != 3 || !all_hex(f7[10]) ||
                strtol(f7[10], NULL, 16) > 0x7FF || strtol(f7[10], NULL, 16) == 0x7DF ||
                strcasecmp(f7[10], c->header) == 0) {
                sys_event(EV_WARN, "Custom PID %s refused: invalid receive header", c->cmd);
                continue;
            }
            snprintf(c->reply_header, sizeof c->reply_header, "%s", f7[10]);
        }
        if (k >= 12 && f7[11][0]) {
            if (strcmp(f7[11],"1") || !c->reply_header[0] || c->diesel_cylinders ||
                !((L==4 && !strncmp(c->cmd,"21",2)) || (L==6 && !strncmp(c->cmd,"22",2)))) {
                sys_event(EV_WARN,"Custom PID %s refused: invalid reply capture definition",c->cmd);
                continue;
            }
            c->reply_capture = true;
        }
        if (k == 13 && f7[12][0]) {
            if (!strcmp(f7[12],"diesel")) c->diesel_role=CUSTOM_DIESEL_PROFILE;
            else if (!strcmp(f7[12],"fuel_proxy") && !strcmp(c->unit,"L/h"))
                c->diesel_role=CUSTOM_DIESEL_FUEL_PROXY;
            else if (!strcmp(f7[12],"injection_request") && !strcmp(c->unit,"mg/cyc"))
                c->diesel_role=CUSTOM_DIESEL_INJ_REQUEST;
            if (!c->diesel_role || c->diesel_cylinders ||
                (c->diesel_role!=CUSTOM_DIESEL_PROFILE &&
                 (!c->reply_header[0] || !c->reply_bytes || !c->reply_pattern[0] ||
                  !((L==4 && !strncmp(c->cmd,"21",2)) || (L==6 && !strncmp(c->cmd,"22",2)))))) {
                sys_event(EV_WARN,"Custom PID %s refused: invalid diesel role",c->cmd);
                continue;
            }
        }
        char m[3] = {c->cmd[0], c->cmd[1], 0};
        int mode = (int)strtol(m, NULL, 16) + 0x40;
        snprintf(c->prefix, sizeof c->prefix, "%02X%s", mode, c->cmd + 2);
        for (char *q = c->prefix; *q; q++) *q = toupper((unsigned char)*q);
        ESP_LOGI(TAG, "custom %u: %s '%s' [%s] = %s hdr=%s", (unsigned)n, c->cmd, c->name, c->unit, c->formula, c->header[0] ? c->header : "func");
        n++;
    }
    fclose(f);
    return n;
}

bool custom_pid_diesel_profile(const custom_pid_t *pids,size_t count)
{
    if(!pids || count>CUSTOM_PID_MAX)return false;
    for(size_t j=0;j<count;j++)if(pids[j].diesel_cylinders || pids[j].diesel_role)return true;
    return false;
}

int custom_pid_diesel_role_index(const custom_pid_t *pids,size_t count,custom_diesel_role_t role)
{
    if(!pids || count>CUSTOM_PID_MAX ||
       (role!=CUSTOM_DIESEL_FUEL_PROXY && role!=CUSTOM_DIESEL_INJ_REQUEST))return -1;
    int index=-1;
    for(size_t j=0;j<count;j++)if(pids[j].diesel_role==role){
        if(index>=0)return -1; /* ambiguous source never enables a label */
        index=(int)j;
    }
    return index;
}

const char *custom_pid_diesel_role_name(custom_diesel_role_t role)
{
    switch(role){
        case CUSTOM_DIESEL_PROFILE:return "diesel";
        case CUSTOM_DIESEL_FUEL_PROXY:return "fuel_proxy";
        case CUSTOM_DIESEL_INJ_REQUEST:return "injection_request";
        default:return "";
    }
}
