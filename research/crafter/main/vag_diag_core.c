#include "vag_diag_core.h"
#include <string.h>

vag_cap_t vag_cap_from_ack(const char *reply)
{
    if (!reply) return VAG_CAP_UNKNOWN;
    if (!strcmp(reply, "OK")) return VAG_CAP_ACK_ONLY;
    if (!strcmp(reply, "?")) return VAG_CAP_REJECTED;
    return VAG_CAP_UNKNOWN;
}

bool vag_cap_usable(vag_cap_t evidence) { return evidence == VAG_CAP_OBSERVED; }

static bool valid_endpoint(vag_transport_t t, uint32_t id, bool ext)
{
    if (t == VAG_TP20) return !ext && id <= 0x7ffu;
    return t == VAG_ISOTP && id <= (ext ? 0x1fffffffu : 0x7ffu);
}

void vag_rx_abort(vag_rx_t *rx)
{
    if (!rx) return;
    memset(rx->data, 0, sizeof rx->data);
    rx->invalid = true;
    rx->complete = false;
    rx->total = rx->used = 0;
}

bool vag_rx_begin(vag_rx_t *rx, vag_transport_t t, uint32_t sender,
                  bool extended, uint32_t epoch, uint8_t first_seq,
                  uint64_t now, uint32_t timeout, uint32_t gap)
{
    if (!rx) return false;
    memset(rx, 0, sizeof *rx);
    rx->invalid = true;
    if (!valid_endpoint(t, sender, extended) || !epoch || first_seq > 15 ||
        (t == VAG_ISOTP && first_seq != 1) || !timeout || timeout > VAG_RX_MAX_MS ||
        !gap || gap > timeout || now > UINT64_MAX - timeout) return false;
    rx->transport=t; rx->sender=sender; rx->extended=extended; rx->epoch=epoch;
    rx->seq=first_seq; rx->last_ms=now; rx->deadline=now+timeout; rx->gap_ms=gap;
    rx->invalid=false;
    return true;
}

static vag_rx_result_t bad(vag_rx_t *r) { vag_rx_abort(r); return VAG_RX_INVALID; }

static vag_rx_result_t append(vag_rx_t *r, const uint8_t *data, size_t n)
{
    if (r->used > r->total || n > (size_t)(r->total-r->used)) return bad(r);
    memcpy(r->data+r->used,data,n);
    r->used=(uint16_t)(r->used+n);
    if (r->used==r->total) { r->complete=true; return VAG_RX_COMPLETE; }
    return VAG_RX_MORE;
}

static vag_rx_result_t iso(vag_rx_t *r, const vag_can_frame_t *f)
{
    unsigned kind=f->bytes[0]>>4;
    if (!r->started) {
        if (kind==0) {
            unsigned n=f->bytes[0]&15u;
            if (!n || n>7 || n>(unsigned)f->len-1u) return bad(r);
            r->started=true; r->total=(uint16_t)n;
            return append(r,f->bytes+1,n); /* transport padding is not payload */
        }
        if (kind!=1 || f->len!=8) return bad(r);
        unsigned n=((unsigned)(f->bytes[0]&15u)<<8)|f->bytes[1];
        if (n<=7 || n>VAG_MESSAGE_MAX) return bad(r);
        r->started=true; r->total=(uint16_t)n;
        return append(r,f->bytes+2,6);
    }
    if (kind!=2 || (f->bytes[0]&15u)!=r->seq || f->len<2) return bad(r);
    size_t left=r->total-r->used, n=left>7?7:left;
    if ((left>7 && f->len!=8) || (size_t)f->len<n+1) return bad(r);
    r->seq=(uint8_t)((r->seq+1)&15u);
    return append(r,f->bytes+1,n);
}

static vag_rx_result_t tp20(vag_rx_t *r, const vag_can_frame_t *f)
{
    uint8_t op=f->bytes[0], kind=op>>4;
    /* A4 break / A8 disconnect invalidate the selected stream.
       Other non-data traffic is outside this deliberately narrow decoder. */
    if (op==0xa4 || op==0xa8) return bad(r);
    if ((kind==0xb || kind==9) && f->len==1) return VAG_RX_IGNORED;
    if (op==0xa3 && f->len==1) return VAG_RX_IGNORED;
    if (op==0xa1 && f->len==6) return VAG_RX_IGNORED;
    if (kind>3 || (op&15u)!=r->seq) return bad(r);
    size_t off=1;
    if (!r->started) {
        if (f->len<4) return bad(r);
        unsigned n=((unsigned)f->bytes[1]<<8)|f->bytes[2];
        if (!n || n>VAG_MESSAGE_MAX) return bad(r);
        r->started=true; r->total=(uint16_t)n; off=3;
    }
    if (f->len<=off) return bad(r);
    size_t n=f->len-off, left=r->total-r->used;
    bool last=(kind&1u)!=0;
    /* A terminal data packet must end exactly at the declared length. */
    if (n>left || last!=(n==left)) return bad(r);
    r->seq=(uint8_t)((r->seq+1)&15u);
    return append(r,f->bytes+off,n);
}

vag_rx_result_t vag_rx_feed(vag_rx_t *r, const vag_can_frame_t *f,
                            uint32_t epoch, uint64_t now)
{
    if (!r || r->invalid) return VAG_RX_INVALID;
    if (epoch!=r->epoch || now<r->last_ms || now>=r->deadline ||
        now-r->last_ms>r->gap_ms) return bad(r);
    if (!f) return bad(r);
    if (f->can_id!=r->sender || f->extended!=r->extended) return VAG_RX_IGNORED;
    if (r->complete || !f->len || f->len>8) return bad(r);
    vag_rx_result_t result=r->transport==VAG_ISOTP?iso(r,f):tp20(r,f);
    if (result==VAG_RX_MORE || result==VAG_RX_COMPLETE) r->last_ms=now;
    return result;
}

bool vag_rx_payload(const vag_rx_t *r, const uint8_t **data, size_t *len)
{
    if (data) *data=NULL;
    if (len) *len=0;
    if (!r || !data || !len || r->invalid || !r->complete ||
        !r->total || r->used!=r->total || r->total>VAG_MESSAGE_MAX) return false;
    *data=r->data; *len=r->total;
    return true;
}

bool vag_read_spec_valid(const vag_read_spec_t *s)
{
    if (!s || (s->service!=0x21 && s->service!=0x22) ||
        (s->service==0x21 && s->selector>0xff) ||
        !s->min_data || s->min_data>s->max_data) return false;
    return s->max_data<=VAG_MESSAGE_MAX-(s->service==0x21?2u:3u);
}

vag_read_result_t vag_read_reply(const vag_read_spec_t *s,
                                 const uint8_t *msg, size_t len,
                                 const uint8_t **data, size_t *n, uint8_t *nrc)
{
    if (data) *data=NULL;
    if (n) *n=0;
    if (nrc) *nrc=0;
    if (!vag_read_spec_valid(s) || !msg || !len || !data || !n || !nrc) return VAG_READ_INVALID;
    if (msg[0]==0x7f) {
        if (len!=3 || msg[1]!=s->service || !msg[2]) return VAG_READ_INVALID;
        *nrc=msg[2];
        return msg[2]==0x78?VAG_READ_PENDING:VAG_READ_NEGATIVE;
    }
    size_t pre=s->service==0x21?2u:3u;
    if (len<pre || msg[0]!=(uint8_t)(s->service+0x40)) return VAG_READ_INVALID;
    unsigned sel=pre==2?msg[1]:((unsigned)msg[1]<<8)|msg[2];
    if (sel!=s->selector || len-pre<s->min_data || len-pre>s->max_data) return VAG_READ_INVALID;
    *data=msg+pre; *n=len-pre;
    return VAG_READ_POSITIVE;
}

bool vag_kwp_cells(const uint8_t *data, size_t len, vag_kwp_cell_t *out, size_t count)
{
    if (!data || !out || !count || count>(VAG_MESSAGE_MAX-2u)/3u || len!=count*3u)
        return false;
    for (size_t i=0;i<count;i++) out[i]=(vag_kwp_cell_t){data[3*i],data[3*i+1],data[3*i+2]};
    return true;
}

bool vag_profile_matches(const vag_profile_t *p, const vag_identity_t *i, uint32_t epoch)
{
    return p && i && i->observed && i->opt_in && epoch && i->epoch==epoch &&
        valid_endpoint(p->transport,p->sender,p->extended) &&
        p->transport==i->transport && p->sender==i->sender && p->extended==i->extended &&
        p->identity_len && p->identity_len<=VAG_IDENTITY_MAX &&
        p->identity_len==i->identity_len && vag_read_spec_valid(&p->read) &&
        !memcmp(p->identity,i->identity,p->identity_len);
}

vag_read_result_t vag_profile_reply(const vag_profile_t *p, const vag_identity_t *i,
                                    const vag_rx_t *r, uint32_t epoch,
                                    const uint8_t **data, size_t *len, uint8_t *nrc)
{
    if (data) *data=NULL;
    if (len) *len=0;
    if (nrc) *nrc=0;
    const uint8_t *msg; size_t n;
    if (!vag_profile_matches(p,i,epoch) || !r || r->epoch!=epoch ||
        r->transport!=p->transport || r->sender!=p->sender || r->extended!=p->extended ||
        !vag_rx_payload(r,&msg,&n)) return VAG_READ_INVALID;
    return vag_read_reply(&p->read,msg,n,data,len,nrc);
}

static int hex_digit(char c)
{
    if (c>='0' && c<='9') return c-'0';
    if (c>='A' && c<='F') return c-'A'+10;
    if (c>='a' && c<='f') return c-'a'+10;
    return -1;
}

static bool hspace(char c) { return c==' ' || c=='\t'; }

bool vag_elm_frame(const char *line, size_t len, bool ext, vag_can_frame_t *out)
{
    if (!line || !out || len>64) return false;
    while(len && hspace(*line)) {line++;len--;}
    while(len && hspace(line[len-1]))len--;
    size_t hdr=ext?8u:3u;
    if (len<hdr+2 || len>hdr+16 || (len-hdr)%2u) return false;
    vag_can_frame_t f={.extended=ext,.len=(uint8_t)((len-hdr)/2u)};
    for(size_t i=0;i<hdr;i++){
        int d=hex_digit(line[i]);if(d<0)return false;
        f.can_id=(f.can_id<<4)|(unsigned)d;
    }
    if(f.can_id>(ext?0x1fffffffu:0x7ffu))return false;
    for(size_t i=0;i<f.len;i++){
        int a=hex_digit(line[hdr+2*i]),b=hex_digit(line[hdr+2*i+1]);
        if(a<0||b<0)return false;
        f.bytes[i]=(uint8_t)((a<<4)|b);
    }
    *out=f;
    return true;
}

vag_elm_result_t vag_elm_isotp_reply(const char *reply, size_t len,
                                     uint32_t sender, bool ext, uint32_t epoch,
                                     uint64_t captured_ms, vag_rx_t *r)
{
    if (!vag_rx_begin(r,VAG_ISOTP,sender,ext,epoch,1,captured_ms,100,100))
        return VAG_ELM_INVALID;
    if (!reply || !len || len>VAG_ELM_TEXT_MAX) {
        vag_rx_abort(r);return VAG_ELM_INVALID;
    }
    size_t count=0;bool no_data=false;
    for(size_t off=0;off<len;){
        size_t end=off;
        while(end<len && reply[end]!='\r' && reply[end]!='\n')end++;
        size_t a=off,b=end;off=end<len?end+1:end;
        while(a<b && hspace(reply[a]))a++;
        while(b>a && hspace(reply[b-1]))b--;
        if(a==b)continue;
        if(++count>VAG_MESSAGE_MAX){vag_rx_abort(r);return VAG_ELM_INVALID;}
        if(b-a==7 && !memcmp(reply+a,"NO DATA",7)){
            if(count!=1){vag_rx_abort(r);return VAG_ELM_INVALID;}
            no_data=true;continue;
        }
        vag_can_frame_t f;
        /* An ELM command reply should be attributable to exactly the selected
           ECU. Do not silently discard other senders or extra responses. */
        if(no_data || !vag_elm_frame(reply+a,b-a,ext,&f) || f.can_id!=sender ||
           vag_rx_feed(r,&f,epoch,captured_ms)==VAG_RX_INVALID){
            vag_rx_abort(r);return VAG_ELM_INVALID;
        }
    }
    if(no_data){vag_rx_abort(r);return VAG_ELM_NO_DATA;}
    if(!count){vag_rx_abort(r);return VAG_ELM_INVALID;}
    const uint8_t *p;size_t n;
    if(vag_rx_payload(r,&p,&n))return VAG_ELM_COMPLETE;
    vag_rx_abort(r);return VAG_ELM_INCOMPLETE;
}
