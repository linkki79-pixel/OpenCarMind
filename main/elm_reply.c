#include "elm_reply.h"
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#define REPLY_MAX 70u

typedef struct { const char *p; size_t n; } line_t;

static bool horizontal(char c) { return c == ' ' || c == '\t'; }
static bool newline(char c) { return c == '\r' || c == '\n'; }

static int digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static bool next_line(const char **cursor, line_t *line)
{
    const char *p = *cursor;
    while (*p) {
        const char *start = p;
        while (*p && !newline(*p)) p++;
        const char *end = p;
        while (*p && newline(*p)) p++;
        while (start < end && horizontal(*start)) start++;
        while (end > start && horizontal(end[-1])) end--;
        if (end > start) {
            line->p = start;
            line->n = (size_t)(end - start);
            *cursor = p;
            return true;
        }
    }
    *cursor = p;
    return false;
}

static int hex_bytes(line_t line, uint8_t *dst, size_t cap)
{
    size_t i = 0, n = 0;
    while (i < line.n) {
        while (i < line.n && horizontal(line.p[i])) i++;
        if (i == line.n) break;
        if (i + 1 >= line.n || n == cap) return -1;
        int a = digit(line.p[i]), b = digit(line.p[i+1]);
        if (a < 0 || b < 0) return -1;
        dst[n++] = (uint8_t)(a * 16 + b);
        i += 2;
    }
    return (int)n;
}

int elm_reply_data(const char *reply, const char *prefix, size_t expected_bytes,
                   uint8_t *out, size_t capacity)
{
    if (!reply || !prefix || !out || !capacity || expected_bytes > REPLY_MAX) return -1;
    size_t plen = strlen(prefix);
    uint8_t wanted[6], data[REPLY_MAX];
    if (!plen || plen > sizeof wanted * 2 || (plen & 1)) return -1;
    int pre = hex_bytes((line_t){prefix, plen}, wanted, sizeof wanted);
    if (pre <= 0 || (size_t)pre * 2 != plen) return -1;

    const char *cursor = reply;
    line_t line;
    if (!next_line(&cursor, &line)) return -1;
    size_t used = 0;
    if (line.n == 3 && digit(line.p[0]) >= 0 && digit(line.p[1]) >= 0 && digit(line.p[2]) >= 0) {
        size_t declared = (size_t)(digit(line.p[0])*256 + digit(line.p[1])*16 + digit(line.p[2]));
        if (declared <= 7 || declared > sizeof data || (expected_bytes && declared != expected_bytes)) return -1;
        unsigned seq = 0;
        while (used < declared) {
            if (!next_line(&cursor, &line) || line.n < 3 || digit(line.p[0]) != (int)(seq & 15u) ||
                line.p[1] != ':') return -1;
            size_t segment = seq == 0 ? 6 : 7;
            if (segment > declared-used) segment = declared-used;
            int n = hex_bytes((line_t){line.p+2,line.n-2}, data+used, segment);
            if (n < 0 || (size_t)n != segment) return -1;
            used += (size_t)n;
            seq++;
        }
    } else {
        int n = hex_bytes(line, data, sizeof data);
        if (n <= 0) return -1;
        used = (size_t)n;
    }
    if (next_line(&cursor, &line)) return -1;
    if ((expected_bytes && used != expected_bytes) || used <= (size_t)pre ||
        used-(size_t)pre > capacity || memcmp(data,wanted,(size_t)pre)) return -1;
    memcpy(out, data+pre, used-(size_t)pre);
    return (int)(used-(size_t)pre);
}

int elm_vehicle_info(const char *reply,uint8_t pid,size_t item_size,
                     uint8_t *out,size_t cap,unsigned max_items)
{
    if(!out||!item_size||item_size>17||!max_items||max_items>4)return -1;
    if((pid==2&&(item_size!=17||max_items!=1))||
       (pid==4&&item_size!=16)||(pid==6&&item_size!=4)||
       (pid!=2&&pid!=4&&pid!=6))return -1;
    char prefix[5];snprintf(prefix,sizeof prefix,"49%02X",pid);
    uint8_t b[65];
    int n=elm_reply_data(reply,prefix,0,b,sizeof b);
    if(n<=1||!b[0]||b[0]>max_items||(size_t)n!=1+item_size*b[0]||
       (size_t)n-1>cap)return -1;
    memcpy(out,b+1,(size_t)n-1);return b[0];
}

elm_filter_result_t elm_filtered_read(elm_reply_tx_t tx, bool (*active)(void), bool (*same_link)(void),
                                      const char *header, const char *query,
                                      char *reply, size_t cap, uint32_t timeout_ms, int *received)
{
    if (!tx || !active || !same_link || !header || strlen(header) != 3 || !query || !reply || !cap || !received)
        return ELM_FILTER_READ_FAILED;
    if (digit(header[0]) < 0 || digit(header[0]) > 7 || digit(header[1]) < 0 || digit(header[2]) < 0)
        return ELM_FILTER_READ_FAILED;
    *received = -1;
    if (!same_link()) return ELM_FILTER_LINK_CHANGED;
    if (!active()) return ELM_FILTER_READ_FAILED;
    char cmd[9] = "ATCRA", ack[64];
    memcpy(cmd+5,header,3);
    cmd[8] = 0;
    int rc = tx(cmd,ack,sizeof ack,timeout_ms);
    if (!same_link()) return ELM_FILTER_LINK_CHANGED;
    bool set = rc > 0 && !strcmp(ack,"OK");
    if (set && active()) *received = tx(query,reply,cap,timeout_ms);
    if (!same_link()) { *received=-1; return ELM_FILTER_LINK_CHANGED; }
    /* Stop/search on the same connection still requires restoration. */
    rc = tx("ATCRA",ack,sizeof ack,timeout_ms);
    if (!same_link()) { *received=-1; return ELM_FILTER_LINK_CHANGED; }
    if (rc <= 0 || strcmp(ack,"OK")) return ELM_FILTER_REINIT;
    if (!set) return ELM_FILTER_UNSUPPORTED;
    return *received > 0 && active() ? ELM_FILTER_OK : ELM_FILTER_READ_FAILED;
}

const char *elm_identity_result_name(elm_identity_result_t result)
{
    static const char *const names[]={
        "not_attempted","complete","link_changed","filter_unsupported","filter_reinit",
        "bitmap_invalid","vin_not_supported","calid_not_supported","cvn_not_supported",
        "vin_unavailable","vin_conflict","calid_unavailable","cvn_unavailable","count_mismatch"};
    return (unsigned)result<sizeof names/sizeof names[0]?names[result]:"unknown";
}

static elm_identity_result_t identity_query(elm_reply_tx_t tx,bool (*active)(void),bool (*same_link)(void),
    const char *rx,const char *cmd,char *reply,size_t cap,uint32_t timeout,bool *complete)
{
    if(!same_link()||!active())return ELM_IDENT_LINK_CHANGED;
    reply[0]=0;int received=-1;
    elm_filter_result_t f=elm_filtered_read(tx,active,same_link,rx,cmd,reply,cap,timeout,&received);
    *complete=f==ELM_FILTER_OK;
    if(f==ELM_FILTER_REINIT)return ELM_IDENT_FILTER_REINIT;
    if(f==ELM_FILTER_LINK_CHANGED)return ELM_IDENT_LINK_CHANGED;
    if(!same_link()||!active())return ELM_IDENT_LINK_CHANGED;
    if(f==ELM_FILTER_UNSUPPORTED)return ELM_IDENT_FILTER_UNSUPPORTED;
    return ELM_IDENT_NOT_ATTEMPTED;
}

elm_identity_result_t elm_read_vehicle_identity(elm_reply_tx_t tx,bool (*active)(void),bool (*same_link)(void),
    const char *rx,const char *broadcast_vin,uint32_t timeout_ms,elm_vehicle_identity_t *out)
{
    if(!out)return ELM_IDENT_NOT_ATTEMPTED;
    memset(out,0,sizeof *out);
    if(!tx||!active||!same_link||!rx||!broadcast_vin)return ELM_IDENT_NOT_ATTEMPTED;
    char reply[256];bool complete;
    elm_identity_result_t r=identity_query(tx,active,same_link,rx,"0900",reply,sizeof reply,timeout_ms,&complete);
    if(r!=ELM_IDENT_NOT_ATTEMPTED)return r;
    uint8_t b[5];
    if(complete&&elm_reply_data(reply,"4900",7,b,sizeof b)==5&&b[0]==1){
        out->bitmap_known=true;memcpy(out->bitmap,b+1,4);
        if(!(b[1]&0x40))return ELM_IDENT_VIN_UNSUPPORTED;
        if(!(b[1]&0x10))return ELM_IDENT_CALID_UNSUPPORTED;
    }else if(!complete||strcmp(reply,"NO DATA")){
        /* An explicit completed NO DATA means support is unknown; keep
           the old strict individual read path. Never ignore malformed bitmap
           data, an ambiguous sender, timeout or transport failure. */
        return ELM_IDENT_BITMAP_INVALID;
    }
    r=identity_query(tx,active,same_link,rx,"0902",reply,sizeof reply,timeout_ms,&complete);
    if(r!=ELM_IDENT_NOT_ATTEMPTED)return r;
    if(!complete||elm_vehicle_info(reply,2,17,out->vin,sizeof out->vin,1)!=1)
        return ELM_IDENT_VIN_UNAVAILABLE;
    out->vin_read=true;
    if(broadcast_vin[0]&&(strlen(broadcast_vin)!=17||memcmp(out->vin,broadcast_vin,17)))
        return ELM_IDENT_VIN_CONFLICT;
    r=identity_query(tx,active,same_link,rx,"0904",reply,sizeof reply,timeout_ms,&complete);
    if(r!=ELM_IDENT_NOT_ATTEMPTED)return r;
    int n=complete?elm_vehicle_info(reply,4,16,out->calids,sizeof out->calids,4):-1;
    if(n<=0)return ELM_IDENT_CALID_UNAVAILABLE;
    out->calid_count=(uint8_t)n;
    if(out->bitmap_known&&!(out->bitmap[0]&0x04))return ELM_IDENT_CVN_UNSUPPORTED;
    r=identity_query(tx,active,same_link,rx,"0906",reply,sizeof reply,timeout_ms,&complete);
    if(r!=ELM_IDENT_NOT_ATTEMPTED)return r;
    n=complete?elm_vehicle_info(reply,6,4,out->cvns,sizeof out->cvns,4):-1;
    if(n<=0)return ELM_IDENT_CVN_UNAVAILABLE;
    out->cvn_count=(uint8_t)n;
    if(out->calid_count!=out->cvn_count)return ELM_IDENT_COUNT_MISMATCH;
    return ELM_IDENT_COMPLETE;
}

static bool identity_fields_valid(const elm_vehicle_identity_t *id)
{
    if(!id||!id->vin_read||!id->calid_count||id->calid_count>4)return false;
    bool varied=false;
    for(unsigned j=0;j<17;j++){
        unsigned c=id->vin[j];
        if(!((c>='0'&&c<='9')||(c>='A'&&c<='Z'&&c!='I'&&c!='O'&&c!='Q')))return false;
        varied|=c!=id->vin[0];
    }
    if(!varied)return false;
    for(unsigned j=0;j<id->calid_count;j++){
        bool alnum=false,ended=false,nonzero=false;
        for(unsigned k=0;k<16;k++){
            unsigned c=id->calids[j*16+k];
            if(!c){ended=true;continue;}
            if(ended||c<32||c>126)return false;
            alnum|=(c>='0'&&c<='9')||(c>='A'&&c<='Z')||(c>='a'&&c<='z');
            nonzero|=c!='0'&&c!=' ';
        }
        if(!alnum||!nonzero)return false;
    }
    return true;
}

bool elm_identity_verified(const elm_vehicle_identity_t *id,elm_identity_result_t result)
{
    if(result!=ELM_IDENT_COMPLETE||!identity_fields_valid(id)||id->calid_count!=id->cvn_count)return false;
    for(unsigned j=0;j<id->cvn_count;j++){
        bool nonzero=false,nonff=false;
        for(unsigned k=0;k<4;k++){
            unsigned c=id->cvns[j*4+k];nonzero|=c!=0;nonff|=c!=255;
        }
        if(!nonzero||!nonff)return false;
    }
    return true;
}

int elm_legacy_identity_format(const elm_vehicle_identity_t *id,elm_identity_result_t result,
    char protocol,const char *header,char *out,size_t cap)
{
    if(result!=ELM_IDENT_CVN_UNSUPPORTED||!identity_fields_valid(id)||!id->bitmap_known||
       (id->bitmap[0]&0x54)!=0x50||id->cvn_count||
       (protocol!='6'&&protocol!='8')||!header||strlen(header)!=3||
       header[0]!='7'||header[1]!='E'||header[2]<'0'||header[2]>'7'||!out)return -1;
    char expected[ELM_LEGACY_PIN_MAX];
    int n=snprintf(expected,sizeof expected,"OCM-LEGACY-1 %c %s %.17s ",protocol,header,(const char*)id->vin);
    if(n<0||(size_t)n+32u*id->calid_count>=sizeof expected||
       (size_t)n+32u*id->calid_count>=cap)return -1;
    static const char hex[]="0123456789ABCDEF";
    for(unsigned j=0;j<16u*id->calid_count;j++){
        unsigned b=id->calids[j];expected[n++]=hex[b>>4];expected[n++]=hex[b&15];
    }
    expected[n]=0;
    memcpy(out,expected,(size_t)n+1);
    return n;
}

bool elm_legacy_identity_matches(const elm_vehicle_identity_t *id,elm_identity_result_t result,
    char protocol,const char *header,const char *record,size_t len)
{
    char expected[ELM_LEGACY_PIN_MAX];
    int n=elm_legacy_identity_format(id,result,protocol,header,expected,sizeof expected);
    if(n<0||!record||len>=ELM_LEGACY_PIN_MAX)return false;
    if(len&&record[len-1]=='\n'){len--;if(len&&record[len-1]=='\r')len--;}
    return len==(size_t)n&&!memcmp(record,expected,len);
}

static bool capture_hex(const char *s, size_t n)
{
    if (!s || strlen(s)!=n) return false;
    for (size_t j=0;j<n;j++) if (digit(s[j])<0) return false;
    return true;
}

int elm_capture_line(char *out, size_t cap, int64_t start_ms, int64_t end_ms,
                     const char *request, const char *tx_header, const char *rx_header,
                     elm_capture_status_t status, const char *reply)
{
    static const char *const labels[]={"skipped","filter_unsupported","filter_reinit",
        "read_failed","link_changed","bad_reply","framing_ok"};
    static const char hex[]="0123456789ABCDEF";
    if (!out || !cap || !request || !reply || start_ms<0 || end_ms<start_ms ||
        (unsigned)status>=sizeof labels/sizeof labels[0]) return -1;
    if (!((capture_hex(request,4) && !strncmp(request,"21",2)) ||
          (capture_hex(request,6) && !strncmp(request,"22",2))) ||
        !capture_hex(tx_header,3) || !capture_hex(rx_header,3) ||
        digit(tx_header[0])>7 || digit(rx_header[0])>7) return -1;
    size_t n=0;
    while(n<256 && reply[n]) n++;
    if (n>255 || (status==ELM_CAPTURE_FRAMING_OK && !n)) return -1;
    int k=snprintf(out,cap,"%lld,C1:%s:%s:%s:%s:%lld,",
                   (long long)end_ms,request,tx_header,rx_header,labels[status],(long long)start_ms);
    if(k<0 || (size_t)k>=cap || cap-(size_t)k<2*n+2) return -1;
    size_t pos=(size_t)k;
    for(size_t j=0;j<n;j++) {
        unsigned b=(unsigned char)reply[j];
        out[pos++]=hex[b>>4];out[pos++]=hex[b&15];
    }
    out[pos++]='\n';out[pos]=0;
    return (int)pos;
}
