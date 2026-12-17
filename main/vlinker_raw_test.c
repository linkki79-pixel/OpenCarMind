/* MIT. Bench-only fixed ordinary OBD differential. */
#include "vlinker_raw_test.h"
#include "vag_diag_core.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    const vlinker_raw_io_t *io;
    char text[768];
    uint64_t end;
    bool started;
    bool idle,all,ba_identity,idle_timing;
    vlinker_extra_result_t *extra;
    uint64_t channel_check_ms;
    unsigned channel_tests,channel_test_replies,proactive_tests,proactive_replies;
    unsigned ack_gap_max_ms,late_ack,extended_ack;
} job_t;
static const uint8_t bitmap[]={0x41,0x00,0x98,0x3b,0x80,0x19};
static const uint8_t calid[]={0x49,0x04,0x01,'0','7','4','9','0','6','0','3','2','B','A',' ','5','1','7','6'};
static const uint8_t rpm[]={0x41,0x0c,0,0};
static const uint8_t speed[]={0x41,0x0d,0};

static bool tx(job_t *j,const char *c,uint64_t end){
    j->text[0]=0;
    if(!j->io->active(j->io->ctx)||j->io->now_ms(j->io->ctx)>=end)return false;
    return j->io->command(j->io->ctx,c,j->text,sizeof j->text,end);
}
static int at(job_t *j,const char *c,uint64_t end){
    if(!tx(j,c,end))return VR_STOP;
    return !strcmp(j->text,"OK")?VR_OK:!strcmp(j->text,"?")?VR_UNSUPPORTED:VR_INVALID;
}
static bool counters(job_t *j,uint64_t end){
    return tx(j,"ATCS",end)&&(!strcmp(j->text,"T:00 R:00 F:0")||
        !strcmp(j->text,"T:00R:00")||!strcmp(j->text,"T:00 R:00"));
}
static bool match(const char *s,const uint8_t *expected,size_t n){
    vag_rx_t rx;
    const uint8_t *p;size_t len;
    return vag_elm_isotp_reply(s,strlen(s),0x7e8,false,1,1,&rx)==VAG_ELM_COMPLETE &&
        vag_rx_payload(&rx,&p,&len)&&len==n&&!memcmp(p,expected,n);
}
static bool idle_rpm(const char *s){
    vag_rx_t rx;
    const uint8_t *p;size_t len;
    if(vag_elm_isotp_reply(s,strlen(s),0x7e8,false,1,1,&rx)!=VAG_ELM_COMPLETE||
       !vag_rx_payload(&rx,&p,&len)||len!=4||p[0]!=0x41||p[1]!=0x0c)return false;
    unsigned q=(unsigned)p[2]*256u+p[3];
    return q>=500u*4u&&q<=1200u*4u;
}
/* Pre/post ordinary OBD check; not continuous motion monitoring during TP2. */
static bool parked_state(job_t *j,uint64_t end){
    return tx(j,"010C",end)&&(j->idle?idle_rpm(j->text):match(j->text,rpm,sizeof rpm))&&counters(j,end)&&
        tx(j,"010D",end)&&match(j->text,speed,sizeof speed)&&counters(j,end);
}
static bool base(job_t *j,uint64_t end,bool identity){
    static const char *const init[]={"ATE0","ATL0","ATS0","ATH1","ATD0","ATM0","ATTP6",
        "ATCAF1","ATCFC1","ATCEA","ATFCSM0","ATR1","ATAL","ATST64","ATSH7DF","ATCRA"};
    if(!tx(j,"ATZ",end)||strcmp(j->text,"ELM327 v2.3"))return false;
    for(unsigned i=0;i<sizeof init/sizeof *init;i++)if(at(j,init[i],end)!=VR_OK)return false;
    if(!tx(j,"0100",end)||!match(j->text,bitmap,sizeof bitmap)||!counters(j,end))return false;
    if(!identity)return true;
    return tx(j,"0904",end)&&match(j->text,calid,sizeof calid)&&counters(j,end)&&parked_state(j,end);
}
static uint64_t limit(job_t *j,uint64_t delta){
    uint64_t n=j->io->now_ms(j->io->ctx);
    return n+delta<j->end?n+delta:j->end;
}
static void evt(job_t *j,const char *name,int state,bool restored,int dlc){
    if(j->io->event)j->io->event(j->io->ctx,name,state,restored,dlc);
}
/* protocol 6, ST31, USER1. Explicit open/filter only in ST31. */
static int arm(job_t *j,vlinker_raw_result_t *r,const char *name,int protocol,
               bool padded,bool open,bool filter,int v,bool display){
    int state=VR_INVALID,dlc=-1;
    r->restored=false;
    if(j->io->now_ms(j->io->ctx)+8000>=j->end)return VR_STOP;
    r->arms++;
    if(!base(j,limit(j,12000),true)){evt(j,name,VR_STOP,false,-1);return VR_STOP;}
    uint64_t end=limit(j,8000);
#define A(c) do { state=at(j,(c),end);if(state!=VR_OK)goto done; } while(0)
    if(protocol==6){
        A("ATCAF0");
        if(!tx(j,"ATDPN",end)||strcmp(j->text,"6")){state=VR_INVALID;goto done;}
    }else{
        A("ATPC");
        if(protocol==31){A("STP31");}
        else {A("ATPB C0 01");A("ATTPB");}
        static const char *const init[]={"ATE0","ATL0","ATS0","ATH1","ATD0","ATCAF0","ATCFC0",
            "ATCEA","ATCSM0","ATR1","ATAT0","ATST32","ATAL","ATSH7DF","ATCRA7E8"};
        for(unsigned i=0;i<sizeof init/sizeof *init;i++)A(init[i]);
        if(protocol==31){
            if(!tx(j,"STPR",end)||(strcmp(j->text,"31")&&strcmp(j->text,"31 [ST]"))||
                !tx(j,"STPBRR",end)||strcmp(j->text,"500000")){
                state=VR_INVALID;goto done;
            }
            if(open){A("STPO");A("ATSH7DF");A("ATCRA7E8");}
            if(filter){
                A("ATCRA7E8");A("STFAC");
                state=at(j,"STFPA 07E8,07FF",end);
                if(state==VR_UNSUPPORTED){A("STFAP 07E8,07FF");}
                else if(state!=VR_OK)goto done;
            }
            if(v>=0){A(v?"ATV1":"ATV0");}
        }else if(!tx(j,"ATDPN",end)||strcmp(j->text,"B")){state=VR_INVALID;goto done;}
    }
    if(display){A("ATD1");}
    if(!counters(j,end)){state=VR_INVALID;goto done;}
    if(!tx(j,padded?"0201000000000000":"020100",end)){state=VR_STOP;goto done;}
    if(!strcmp(j->text,"NO DATA"))state=VR_NO_DATA;
    else{
        if(display){
            size_t n=strlen(j->text);
            if(n>=6&&!strncmp(j->text,"7E8",3)&&j->text[3]>='1'&&j->text[3]<='8'&&
                n==4+2u*(unsigned)(j->text[3]-'0')){
                dlc=j->text[3]-'0';
                memmove(j->text+3,j->text+4,n-3);
            }else {state=VR_INVALID;goto done;}
        }
        state=match(j->text,bitmap,sizeof bitmap)?VR_OK:VR_INVALID;
    }
    if(!counters(j,end))state=VR_INVALID;
done:
#undef A
    /* Every started arm must restore a known OBD baseline; never resume
       on a stale lease or incomplete prompt. */
    if(j->io->active(j->io->ctx))
        r->restored=base(j,j->io->now_ms(j->io->ctx)+12000,false);
    if(!r->restored)state=VR_STOP;
    if(display&&state==VR_OK)r->rx_dlc=dlc;
    evt(j,name,state,r->restored,display&&state==VR_OK?dlc:-1);
    return state;
}
static bool next(int s){return s==VR_OK||s==VR_NO_DATA||s==VR_UNSUPPORTED;}
static void timing(job_t *j,vlinker_raw_result_t *r){
    if(j->io->now_ms(j->io->ctx)+16000>=j->end)return;
    r->restored=false;
    if(!base(j,limit(j,12000),true)){r->status=VR_STOP;return;}
    uint64_t end=limit(j,8000);
    int status=VR_INVALID;
    if(at(j,"ATSH7E0",end)!=VR_OK||at(j,"ATCRA7E8",end)!=VR_OK||
       at(j,"ATAT0",end)!=VR_OK||at(j,"ATST32",end)!=VR_OK||!counters(j,end))goto done;
    if(!tx(j,"0100",end)||!match(j->text,bitmap,sizeof bitmap)||!counters(j,end))goto done;
    static const char *const pairs[]={"0100","01001","01001","0100","0100","01001"};
    for(unsigned i=0;i<6;i++){
        if(!tx(j,pairs[i],end)||!match(j->text,bitmap,sizeof bitmap)||!counters(j,end))goto done;
    }
    status=VR_OK;
done:
    if(j->io->active(j->io->ctx))
        r->restored=base(j,j->io->now_ms(j->io->ctx)+12000,false);
    r->timing_complete=status==VR_OK&&r->restored;
    if(!r->restored)r->status=VR_STOP;
    evt(j,"timing",r->restored?status:VR_STOP,r->restored,-1);
}
vlinker_raw_result_t vlinker_raw_run(const vlinker_raw_io_t *io){
    vlinker_raw_result_t r={.rx_dlc=-1,.status=VR_STOP};
    if(!io||!io->active||!io->now_ms||!io->command||!io->active(io->ctx))return r;
    job_t j={.io=io,.end=io->now_ms(io->ctx)+75000};
    if(!tx(&j,"VTI",limit(&j,3000))||strcmp(j.text,"vLinker FS v2.3.24"))return r;
    int s=arm(&j,&r,"reference-padded",6,true,false,false,-1,false);
    if(s!=VR_OK){r.status=s;return r;}r.reference=true;
    bool open=false,filter=false;
    s=arm(&j,&r,"stp31-padded",31,true,false,false,-1,false);
    if(!next(s)){r.status=s;return r;}
    if(s!=VR_OK&&s!=VR_UNSUPPORTED){
        open=true;s=arm(&j,&r,"stp31-open-padded",31,true,true,false,-1,false);
        if(!next(s)){r.status=s;return r;}
        if(s==VR_UNSUPPORTED)open=false;
        if(s!=VR_OK){
            filter=true;s=arm(&j,&r,"stp31-filter-padded",31,true,open,true,-1,false);
            if(!next(s)){r.status=s;return r;}
        }
    }
    if(s==VR_OK){
        r.stp31=true;
        s=arm(&j,&r,"stp31-variable-short",31,false,open,filter,1,false);
        if(!next(s)){r.status=s;return r;}r.short_variable=s==VR_OK;
        if(s==VR_NO_DATA){
            s=arm(&j,&r,"stp31-fixed-short",31,false,open,filter,0,false);
            if(!next(s)){r.status=s;return r;}r.short_fixed=s==VR_OK;
        }
        if(io->now_ms(io->ctx)+16000<j.end){
            s=arm(&j,&r,"stp31-rx-dlc",31,true,open,filter,-1,true);
            if(!next(s)){r.status=s;return r;}
        }
    }else{
        s=arm(&j,&r,"user1-padded",11,true,false,false,-1,false);
        if(!next(s)){r.status=s;return r;}r.user1=s==VR_OK;
    }
    r.status=(r.stp31||r.user1)?VR_OK:VR_NO_DATA;
    timing(&j,&r);
    return r;
}

/* Follow-up of the physically observed STP31 padded OBD control.
 * Deliberately separate from RAWTEST and all application-level services. */
static bool stp31_control(job_t *j,uint64_t end){
    static const char *const init[]={"ATPC","STP31","ATE0","ATL0","ATS0","ATH1","ATD0",
        "ATCAF0","ATCFC0","ATCEA","ATCSM0","ATR1","ATAT0","ATST32","ATAL","ATSH7DF","ATCRA7E8"};
    for(unsigned i=0;i<sizeof init/sizeof *init;i++)if(at(j,init[i],end)!=VR_OK)return false;
    return tx(j,"STPR",end)&&(!strcmp(j->text,"31")||!strcmp(j->text,"31 [ST]"))&&
        tx(j,"STPBRR",end)&&!strcmp(j->text,"500000")&&counters(j,end)&&
        tx(j,"0201000000000000",end)&&match(j->text,bitmap,sizeof bitmap)&&counters(j,end);
}
static bool dlc_frame(char *s,unsigned id,vag_can_frame_t *f){
    size_t n=strlen(s);
    if(n<6||s[3]<'1'||s[3]>'8'||n!=4u+2u*(unsigned)(s[3]-'0'))return false;
    unsigned dlc=(unsigned)(s[3]-'0');
    memmove(s+3,s+4,n-3);
    return vag_elm_frame(s,n-1,false,f)&&f->can_id==id&&f->len==dlc;
}
/* Identical repetitions of one transport control only. Never collapse
 * differing frames or general application data. */
static bool next_dlc(const char **cursor,unsigned id,vag_can_frame_t *f){
    const char *s=*cursor,*z=strchr(s,'\n');
    size_t n=z?(size_t)(z-s):strlen(s);
    char line[24];
    if(!n||n>=sizeof line)return false;
    memcpy(line,s,n);line[n]=0;
    if(!dlc_frame(line,id,f))return false;
    *cursor=z?z+1:s+n;
    return true;
}
static bool repeated_control(const char *s,unsigned id,vag_can_frame_t *out,unsigned *count){
    unsigned n=0;vag_can_frame_t f;
    while(*s){
        if(++n>24||!next_dlc(&s,id,&f))return false;
        if(n==1)*out=f;
        else if(f.len!=out->len||memcmp(f.bytes,out->bytes,f.len))return false;
    }
    if(count)*count=n;
    return n>0;
}
static uint32_t tp_time_us(uint8_t b){
    static const uint32_t unit[]={100,1000,10000,100000};
    return unit[b>>6]*(b&63u);
}
static int fast_follow(job_t *j,vlinker_follow_result_t *r){
    uint64_t end=limit(j,18000);
    /* Interleaved same filtered ordinary request. The suffix is a
       documented ELM response-count hypothesis, never a TP2.0 optimization.
       No count is applied to unknown or multi-frame responses. */
    bool count_ok=true;
    for(unsigned i=0;i<3;i++){
        if(at(j,"ATST32",end)!=VR_OK||
           !tx(j,"0201000000000000",end)||!match(j->text,bitmap,sizeof bitmap)||
           !counters(j,end))return VR_INVALID;
        r->normal_samples++;
        if(at(j,"ATST19",end)!=VR_OK)return VR_UNSUPPORTED;
        if(!tx(j,"0201000000000000",end))return VR_STOP;
        if(!strcmp(j->text,"NO DATA")){
            if(!counters(j,end))return VR_INVALID;
            return VR_NO_DATA;
        }
        if(!match(j->text,bitmap,sizeof bitmap)||!counters(j,end))return VR_INVALID;
        r->short_timeout_samples++;
        if(count_ok){
            if(at(j,"ATST32",end)!=VR_OK)return VR_INVALID;
            if(!tx(j,"02010000000000001",end))return VR_STOP;
            if(!strcmp(j->text,"?")||!strcmp(j->text,"NO DATA")){
                if(!counters(j,end))return VR_INVALID;
                count_ok=false;
            }else{
                if(!match(j->text,bitmap,sizeof bitmap)||!counters(j,end))return VR_INVALID;
                r->count_samples++;
            }
        }
    }
    return VR_OK;
}
static const struct { uint8_t id; uint8_t sig[8][2]; } known_groups[]={
    {15,{{0x01,0x69},{0x34,0x7a},{0x23,0x14},{0x34,0x7a},{0x25,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00}}},
    {1,{{0x01,0x69},{0x27,0x46},{0x64,0x45},{0x05,0x09},{0x31,0xc8},{0x12,0xff},{0x12,0xff},{0x21,0xff}}},
    {4,{{0x01,0x69},{0x1b,0x1f},{0x16,0x0a},{0x64,0x45},{0x08,0x0a},{0x27,0x46},{0x25,0x00},{0x05,0x09}}},
    {8,{{0x01,0x69},{0x34,0x7a},{0x34,0x7a},{0x34,0x7a},{0x25,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00}}},
    {11,{{0x01,0x69},{0x12,0xff},{0x12,0xff},{0x17,0x65},{0x25,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00}}},
    {22,{{0x01,0x69},{0x64,0x45},{0x64,0x45},{0x17,0x65},{0x25,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00}}},
    {24,{{0x01,0x69},{0x12,0xff},{0x12,0xff},{0x12,0xff},{0x10,0x02},{0x10,0x1f},{0x25,0x00},{0x25,0x00}}},
    {67,{{0x05,0x3c},{0x05,0x3c},{0x71,0xff},{0x71,0xff},{0x01,0x69},{0x27,0x46},{0x07,0x64},{0x05,0x09}}},
    {68,{{0x17,0x65},{0x08,0x0a},{0x17,0x65},{0x25,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00}}},
    {69,{{0x10,0xff},{0x10,0xff},{0x10,0xff},{0x10,0xff},{0x25,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00}}},
    {70,{{0x10,0xff},{0x3e,0xc3},{0x30,0x00},{0x30,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00}}},
    {73,{{0x13,0x1b},{0x5c,0x0a},{0x08,0x78},{0x17,0x65},{0x25,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00}}},
    {75,{{0x05,0x3c},{0x05,0x3c},{0x17,0x65},{0x05,0x3c},{0x25,0x00},{0x25,0x00},{0x25,0x00},{0x25,0x00}}},
};
_Static_assert(sizeof known_groups/sizeof *known_groups==VLINKER_GROUP_COUNT,"group table count");
static int group_index(uint8_t id){
    for(unsigned i=0;i<VLINKER_GROUP_COUNT;i++)if(known_groups[i].id==id)return (int)i;
    return -1;
}

/* TP2.0 channel test (A3) is a control frame, not KWP data.
 * Respond with the SAME local parameters advertised by A0. Data ACK
 * gets priority: peer T1 is 100ms, channel-test timeout is longer.
 * Never send A1 without a validated A3 on the established channel.
 * Bound challenges to 2 per exchange and 16 per route, no retries. */
static bool note_a3(job_t *j,unsigned *pending,uint64_t *deadline,uint64_t first,uint64_t end){
    if(*pending>=2||j->channel_tests>=16)return false;
    (*pending)++;j->channel_tests++;
    uint64_t d=first+500; /* conservative host-side candidate deadline */
    if(d>end)d=end;
    if(!*deadline||d<*deadline)*deadline=d;
    return true;
}
static bool finish_a3(job_t *j,unsigned pending,uint64_t deadline){
    if(!pending)return true;
    /* Identical A3s before any response form one outstanding check.
       Count actual response transactions separately from received frames. */
    uint64_t start=j->io->now_ms(j->io->ctx);
    if(start>=deadline||!tx(j,"A10F8AFF32FF",deadline)||
       strcmp(j->text,"NO DATA"))return false;
    j->channel_test_replies++;
    j->channel_check_ms=start;
    return true;
}

/* V14: only the fully identified BA/5176 stationary idle all-group
 * qualification with exact negotiated parameters. A tester-initiated
 * A3 is a transport channel check, not an application request. Static
 * ECU handler schedules A1 and reloads the ~1050ms nominal timer;
 * physical timing not independently measured. Run only between completed
 * transactions, before sending a new group. No suffix/count assumption,
 * no data ACK or sequence advance, no retries. A3 from peer may coexist. */
static bool proactive_check(job_t *j,uint64_t end){
    if(!j->idle_timing)return true;
    uint64_t start=j->io->now_ms(j->io->ctx);
    if(start>=end)return false;
    if(j->channel_check_ms&&start>=j->channel_check_ms&&
       start-j->channel_check_ms<400u)return true;
    if(j->proactive_tests>=13)return false;
    uint64_t deadline=start+500u;
    if(deadline>end)deadline=end;
    j->proactive_tests++;
    if(!tx(j,"A3",deadline))return false;
    uint64_t now=j->io->now_ms(j->io->ctx),first,last,data;
    if(!j->io->reply_times(j->io->ctx,&first,&last,&data)||
       first<start||last<first||last>now||now>=deadline)return false;
    unsigned confirmations=0,challenge=0;uint64_t challenge_deadline=0;
    const char *cur=j->text;vag_can_frame_t f;
    static const uint8_t expected[]={0xa1,0x0f,0x8a,0xff,0x4a,0xff};
    while(*cur){
        if(!next_dlc(&cur,0x3ca,&f))return false;
        if(f.len==sizeof expected&&!memcmp(f.bytes,expected,sizeof expected)){
            if(++confirmations>2)return false;
        }else if(f.len==1&&f.bytes[0]==0xa3){
            if(!note_a3(j,&challenge,&challenge_deadline,first,deadline))return false;
        }else return false;
    }
    if(!confirmations)return false;
    j->proactive_replies++;
    j->channel_check_ms=start;
    return finish_a3(j,challenge,challenge_deadline);
}

/* Static original BA/5176 group table, both calibration pages.
 * Format/parameter pairs only; no fabricated physical interpretation.
 * Empty cells must be the observed 25 00 00 placeholder; uncertain
 * descriptor group 87 cell 4 is retained raw, never treated as a value. */
static const struct {uint8_t id;uint16_t p0[8],p1[8];uint8_t unknown;} extra_groups[]={
    {2,{0x0169,0x21FF,0x10FF,0x0509,0x2500,0x2500,0x2500,0x2500},{0x0169,0x21FF,0x10FF,0x0509,0x2500,0x2500,0x2500,0x2500},0x00},
    {3,{0x0169,0x31C8,0x31C8,0x1765,0x2500,0x2500,0x2500,0x2500},{0x0169,0x31C8,0x31C8,0x1765,0x2500,0x2500,0x2500,0x2500},0x00},
    {5,{0x0169,0x2746,0x080A,0x0509,0x2500,0x2500,0x2500,0x2500},{0x0169,0x2746,0x080A,0x0509,0x2500,0x2500,0x2500,0x2500},0x00},
    {6,{0x0764,0x0764,0x080A,0x0764,0x0169,0x31C8,0x12FF,0x080A},{0x0764,0x0764,0x080A,0x0764,0x0169,0x31C8,0x12FF,0x080A},0x00},
    {7,{0x0509,0x0509,0x0509,0x0509,0x21FF,0x064C,0x2500,0x2500},{0x0509,0x0509,0x0509,0x0509,0x21FF,0x064C,0x2500,0x2500},0x00},
    {9,{0x0169,0x347A,0x347A,0x347A,0x2500,0x2500,0x2500,0x2500},{0x0169,0x347A,0x347A,0x347A,0x2500,0x2500,0x2500,0x2500},0x00},
    {10,{0x31C8,0x12FF,0x12FF,0x21FF,0x2500,0x2500,0x2500,0x2500},{0x31C8,0x12FF,0x12FF,0x21FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {12,{0x10FF,0x37A1,0x064C,0x0509,0x2500,0x2500,0x2500,0x2500},{0x10FF,0x37A1,0x064C,0x0509,0x2500,0x2500,0x2500,0x2500},0x00},
    {13,{0x3306,0x3306,0x3306,0x3306,0x3306,0x2500,0x10FF,0x10FF},{0x3306,0x3306,0x3306,0x3306,0x3306,0x2500,0x10FF,0x10FF},0x00},
    {14,{0x3306,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},{0x3306,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {16,{0x21FF,0x2500,0x2500,0x064C,0x2500,0x2500,0x2500,0x2500},{0x21FF,0x2500,0x2500,0x064C,0x2500,0x2500,0x2500,0x2500},0x00},
    {17,{0x10FF,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x10FF,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {18,{0x12FF,0x12FF,0x12FF,0x21FF,0x2500,0x2500,0x2500,0x2500},{0x12FF,0x12FF,0x12FF,0x21FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {19,{0x347A,0x347A,0x347A,0x5E64,0x2500,0x2500,0x2500,0x2500},{0x347A,0x347A,0x347A,0x5E64,0x2500,0x2500,0x2500,0x2500},0x00},
    {20,{0x0169,0x347A,0x5E64,0x5E64,0x2500,0x2500,0x2500,0x2500},{0x0169,0x347A,0x5E64,0x5E64,0x2500,0x2500,0x2500,0x2500},0x00},
    {21,{0x1003,0x2500,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x1003,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {23,{0x0169,0x6445,0x6445,0x1765,0x080A,0x080A,0x080A,0x2500},{0x0169,0x6445,0x6445,0x1765,0x080A,0x080A,0x080A,0x2500},0x00},
    {25,{0x0169,0x2500,0x080A,0x2500,0x1C80,0x1C80,0x1C80,0x2500},{0x0169,0x2500,0x080A,0x2500,0x1C80,0x1C80,0x1C80,0x2500},0x00},
    {26,{0x5F01,0x2500,0x2500,0x2500,0x1C80,0x1C80,0x1C80,0x2500},{0x5F01,0x2500,0x2500,0x2500,0x1C80,0x1C80,0x1C80,0x2500},0x00},
    {27,{0x080A,0x2500,0x0764,0x0764,0x1C80,0x1C80,0x1C80,0x2500},{0x080A,0x2500,0x0764,0x0764,0x1C80,0x1C80,0x1C80,0x2500},0x00},
    {28,{0x154C,0x154C,0x10FF,0x21FF,0x1C80,0x1C80,0x1C80,0x2500},{0x154C,0x154C,0x10FF,0x21FF,0x1C80,0x1C80,0x1C80,0x2500},0x00},
    {29,{0x0509,0x660A,0x0814,0x0814,0x1C80,0x1C80,0x1C80,0x2500},{0x0509,0x660A,0x0814,0x0814,0x1C80,0x1C80,0x1C80,0x2500},0x00},
    {30,{0x4064,0x1514,0x1F19,0x080A,0x2500,0x2500,0x2500,0x2500},{0x4064,0x1514,0x1F19,0x080A,0x2500,0x2500,0x2500,0x2500},0x00},
    {31,{0x080A,0x1764,0x1549,0x1549,0x2500,0x2500,0x2500,0x2500},{0x080A,0x1764,0x1549,0x1549,0x2500,0x2500,0x2500,0x2500},0x00},
    {32,{0x080A,0x0509,0x12FF,0x1549,0x2500,0x2500,0x2500,0x2500},{0x080A,0x0509,0x12FF,0x1549,0x2500,0x2500,0x2500,0x2500},0x00},
    {33,{0x0169,0x053C,0x12FF,0x1900,0x2500,0x2500,0x2500,0x2500},{0x0169,0x053C,0x12FF,0x1900,0x2500,0x2500,0x2500,0x2500},0x00},
    {34,{0x1001,0x10FF,0x080A,0x080A,0x2500,0x2500,0x2500,0x2500},{0x1001,0x10FF,0x080A,0x080A,0x2500,0x2500,0x2500,0x2500},0x00},
    {35,{0x10FF,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x10FF,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {36,{0x10FF,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x10FF,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {37,{0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500,0x2500},{0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {38,{0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},{0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {39,{0x0169,0x2746,0x3306,0x10FF,0x7102,0x7102,0x7102,0x7102},{0x0169,0x2746,0x3306,0x10FF,0x7102,0x7102,0x7102,0x7102},0x00},
    {40,{0x0169,0x2746,0x10FF,0x1FFF,0x7102,0x2500,0x2500,0x2500},{0x0169,0x2746,0x10FF,0x1FFF,0x7102,0x2500,0x2500,0x2500},0x00},
    {41,{0x1765,0x1765,0x1765,0x1766,0x2500,0x2500,0x2500,0x2500},{0x1765,0x1765,0x1765,0x1766,0x2500,0x2500,0x2500,0x2500},0x00},
    {42,{0x1419,0x10FF,0x1765,0x1765,0x2500,0x2500,0x2500,0x2500},{0x1419,0x10FF,0x1765,0x1765,0x2500,0x2500,0x2500,0x2500},0x00},
    {44,{0x0169,0x31C8,0x1001,0x2500,0x2500,0x2500,0x2500,0x2500},{0x0169,0x31C8,0x1001,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {46,{0x1765,0x1766,0x1765,0x1765,0x2500,0x2500,0x2500,0x2500},{0x1765,0x1766,0x1765,0x1765,0x2500,0x2500,0x2500,0x2500},0x00},
    {47,{0x1401,0x1401,0x1765,0x1765,0x2500,0x2500,0x2500,0x2500},{0x1401,0x1401,0x1765,0x1765,0x2500,0x2500,0x2500,0x2500},0x00},
    {50,{0x2500,0x2500,0x2500,0x2500,0x0814,0x2500,0x2500,0x2500},{0x2500,0x2500,0x2500,0x2500,0x0814,0x2500,0x2500,0x2500},0x00},
    {51,{0x0169,0x0169,0x080A,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x0169,0x0169,0x080A,0x10FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {52,{0x0814,0x0814,0x0814,0x0814,0x2500,0x2500,0x2500,0x2500},{0x0814,0x0814,0x0814,0x0814,0x2500,0x2500,0x2500,0x2500},0x00},
    {53,{0x0814,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},{0x0814,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {55,{0x080A,0x080A,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x080A,0x080A,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {56,{0x10FF,0x10FF,0x10FF,0x6BFF,0x2500,0x2500,0x2500,0x2500},{0x10FF,0x10FF,0x10FF,0x6BFF,0x2500,0x2500,0x2500,0x2500},0x00},
    {57,{0x0169,0x1B1F,0x160A,0x6445,0x2500,0x2500,0x2500,0x2500},{0x0169,0x1B1F,0x160A,0x6445,0x2500,0x2500,0x2500,0x2500},0x00},
    {58,{0x0169,0x1B1F,0x160A,0x6445,0x2500,0x2500,0x2500,0x2500},{0x0169,0x1B1F,0x160A,0x6445,0x2500,0x2500,0x2500,0x2500},0x00},
    {59,{0x0169,0x1B1F,0x1614,0x6445,0x2500,0x2500,0x2500,0x2500},{0x0169,0x1B1F,0x1614,0x6445,0x2500,0x2500,0x2500,0x2500},0x00},
    {60,{0x0169,0x1B1F,0x1614,0x6445,0x2500,0x2500,0x2500,0x2500},{0x0169,0x1B1F,0x1614,0x6445,0x2500,0x2500,0x2500,0x2500},0x00},
    {62,{0x0509,0x2500,0x0509,0x0509,0x2500,0x2500,0x2500,0x2500},{0x0509,0x2500,0x0509,0x0509,0x2500,0x2500,0x2500,0x2500},0x00},
    {63,{0x4564,0x3466,0x3466,0x080A,0x2500,0x2500,0x2500,0x2500},{0x4564,0x3466,0x3466,0x080A,0x2500,0x2500,0x2500,0x2500},0x00},
    {71,{0x0169,0x2745,0x1B1F,0x1614,0x2500,0x2500,0x2500,0x2500},{0x0169,0x2745,0x1B1F,0x1614,0x2500,0x2500,0x2500,0x2500},0x00},
    {74,{0x0169,0x053C,0x1FFF,0x2500,0x2500,0x2500,0x2500,0x2500},{0x0169,0x053C,0x1FFF,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {80,{0x5F01,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},{0x5F01,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {81,{0x5F01,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},{0x5F01,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {82,{0x5F01,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},{0x5F01,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {86,{0x10FF,0x10FF,0x10FF,0x10FF,0x0169,0x21FF,0x0764,0x080A},{0x10FF,0x10FF,0x10FF,0x10FF,0x0169,0x21FF,0x0764,0x080A},0x00},
    {87,{0x10FF,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x10FF,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},0x08},
    {89,{0x10FF,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x10FF,0x10FF,0x10FF,0x10FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {90,{0x0169,0x2746,0x31C8,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x0169,0x2746,0x31C8,0x10FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {91,{0x71FF,0x71FF,0x31C8,0x71FF,0x2500,0x2500,0x2500,0x2500},{0x71FF,0x71FF,0x31C8,0x71FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {93,{0x10FF,0x7102,0x1900,0x1900,0x2500,0x2500,0x2500,0x2500},{0x10FF,0x7102,0x1900,0x1900,0x2500,0x2500,0x2500,0x2500},0x00},
    {94,{0x053C,0x053C,0x053C,0x053C,0x2500,0x2500,0x2500,0x2500},{0x053C,0x053C,0x053C,0x053C,0x2500,0x2500,0x2500,0x2500},0x00},
    {95,{0x053C,0x053C,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},{0x053C,0x053C,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {97,{0x71FF,0x71FF,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},{0x71FF,0x71FF,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {106,{0x0169,0x0169,0x0169,0x080A,0x2500,0x2500,0x2500,0x2500},{0x0169,0x0169,0x0169,0x080A,0x2500,0x2500,0x2500,0x2500},0x00},
    {107,{0x347A,0x347A,0x080A,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x347A,0x347A,0x080A,0x10FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {108,{0x0169,0x080A,0x080A,0x10FF,0x2500,0x2500,0x2500,0x2500},{0x0169,0x080A,0x080A,0x10FF,0x2500,0x2500,0x2500,0x2500},0x00},
    {110,{0x080A,0x080A,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},{0x080A,0x080A,0x2500,0x2500,0x2500,0x2500,0x2500,0x2500},0x00},
    {111,{0x2500,0x2500,0x2500,0x064C,0x2500,0x2500,0x2500,0x2500},{0x2500,0x2500,0x2500,0x064C,0x2500,0x2500,0x2500,0x2500},0x00},
    {114,{0x630A,0x080A,0x080A,0x0764,0x2500,0x2500,0x2500,0x2500},{0x630A,0x080A,0x080A,0x0764,0x2500,0x2500,0x2500,0x2500},0x00},
};
_Static_assert(sizeof extra_groups/sizeof *extra_groups==VLINKER_EXTRA_COUNT,"extra group count");
static int extra_index(uint8_t id){
    for(unsigned i=0;i<VLINKER_EXTRA_COUNT;i++)if(extra_groups[i].id==id)return (int)i;
    return -1;
}
static bool extra_layout(const uint8_t *p,size_t n,uint8_t id){
    int i=extra_index(id);
    if(i<0||n!=26||p[0]!=0x61||p[1]!=id)return false;
    bool page0=true,page1=true;
    for(unsigned k=0;k<8;k++){
        if(extra_groups[i].unknown&(1u<<k))continue;
        unsigned sig=((unsigned)p[2+3*k]<<8)|p[3+3*k];
        if(sig!=extra_groups[i].p0[k])page0=false;
        if(sig!=extra_groups[i].p1[k])page1=false;
        if(sig==0x2500&&p[4+3*k])return false;
    }
    return page0||page1;
}
static bool known_group_layout(const uint8_t *,size_t,uint8_t,bool);
static bool group15_layout(const uint8_t *,size_t,bool);

/* Only the fixed normal diagnostic session and two read-only services.
 * Host delivery timestamps are not CAN timestamps. The peer ACK window
 * is distinct from application latency and the terminal data ACK window.
 * No repeat of an application request or guessing missing fragments. */
static bool candidate_exchange(job_t *j,uint8_t service,uint8_t selector,
        uint8_t *txseq,uint8_t *rxseq,uint32_t t1_us,uint32_t t3_us,
        uint64_t end,uint8_t *out,size_t *used,bool *acked,unsigned *nrc){
    *used=0;*acked=false;*nrc=0;
    if(!((service==0x10&&selector==0x89)||(service==0x1a&&selector==0x9b)||
         (service==0x21&&(selector==0x0f||(j->all&&group_index(selector)>=0)||(j->extra&&j->ba_identity&&extra_index(selector)>=0)))))return false;
    if(!j->io->reply_times||t1_us<100000||t1_us>1000000||t3_us>20000)return false;
    uint64_t budget=t1_us/1000u;
    char cmd[24];
    snprintf(cmd,sizeof cmd,"%02X0002%02X%02X",0x10|*txseq,service,selector);
    uint64_t start=j->io->now_ms(j->io->ctx);
    if(start>=end||end-start<=budget)return false;
    uint64_t app_end=start+1500;
    if(app_end>end)app_end=end;
    if(!tx(j,cmd,app_end))return false;
    uint64_t now=j->io->now_ms(j->io->ctx),first,last,data_last;
    if(!j->io->reply_times(j->io->ctx,&first,&last,&data_last)||
       first<start||last<first||last>now||first-start>budget||now>=app_end)return false;
    const char *cur=j->text;vag_can_frame_t f;
    uint8_t next=(uint8_t)((*txseq+1u)&15u);
    unsigned a3=0;uint64_t a3_deadline=0;
    for(;;){
        if(!next_dlc(&cur,0x3ca,&f)||f.len!=1)return false;
        if(f.bytes[0]!=(0xa3))break;
        if(!note_a3(j,&a3,&a3_deadline,first,app_end))return false;
    }
    if(f.bytes[0]!=(0xb0u|next))return false;
    *txseq=next;*acked=true;
    vag_rx_t rx;
    if(!vag_rx_begin(&rx,VAG_TP20,0x3ca,false,1,*rxseq,now,
                     (uint32_t)(app_end-now),(uint32_t)(app_end-now)))return false;
    unsigned frames=0,pending=0;
    for(unsigned batch=0;batch<6;batch++){
        bool complete=false,need_ack=false;
        if(!*cur)return false; /* B1 alone is not data; do not send a guessed ACK. */
        while(*cur){
            if(++frames>32||!next_dlc(&cur,0x3ca,&f))return false;
            if(f.len==1&&f.bytes[0]==0xa3){
                if(!note_a3(j,&a3,&a3_deadline,first,app_end))return false;
                continue;
            }
            uint8_t kind=f.bytes[0]>>4;
            if(kind>3||complete||need_ack)return false;
            /* Actual BA/5176 V6 trace: 11 80 03 7F 1A 78.
             * OVMS TP2.0 notes associate high flag 0x80 with NRC 78.
             * Normalize only this exact, terminal, ACK-required pending
             * reply for the outstanding service. Keep the general strict
             * decoder and all other length/flag combinations unchanged. */
            if(!rx.started&&f.len==6&&kind==1&&f.bytes[1]==0x80&&
               f.bytes[2]==3&&f.bytes[3]==0x7f&&f.bytes[4]==service&&
               f.bytes[5]==0x78)f.bytes[1]=0;
            vag_rx_result_t rr=vag_rx_feed(&rx,&f,1,now);
            if(rr!=VAG_RX_MORE&&rr!=VAG_RX_COMPLETE)return false;
            complete=rr==VAG_RX_COMPLETE;
            need_ack=kind<2;
            /* Any additional data after terminal/ACK boundary is rejected
               at the top of the next iteration; exact A3 alone is allowed. */
        }
        if(!complete&&!need_ack)return false;
        const uint8_t *p=NULL;size_t len=0;
        bool more=false;
        if(complete){
            if(!vag_rx_payload(&rx,&p,&len))return false;
            if(len==3&&p[0]==0x7f&&p[1]==service){
                *nrc=p[2];
                more=p[2]==0x78&&pending++<2;
            }
            if(!more){memcpy(out,p,len);*used=len;}
        }
        *rxseq=rx.seq;
        if(need_ack){
            char ack[4];snprintf(ack,sizeof ack,"%02X",0xb0u|*rxseq);
            /* Leave 30ms reserve for BLE TX. Prompt completion is bounded
               separately; refusing a late ACK is safer than blind retry. */
            now=j->io->now_ms(j->io->ctx);
            if(data_last<first||data_last>last||now<data_last||now>=app_end)return false;
            uint64_t gap=now-data_last;
            if(gap>j->ack_gap_max_ms&&gap<=UINT32_MAX)j->ack_gap_max_ms=(unsigned)gap;
            /* BA/5176 original flash (9611653d...0273):
               channel rows 0x49d20/28 contain T1=1000 (0.1ms).
               0xca718..0xca734 loads (T1/10+50)/period into the
               terminal/block ACK countdown; config period=10.
               0xcc418..0xcc438 decrements; 0xcc5c0 checks expiry.
               Nominal internal budget is 150ms, not a wire measurement.
               Extend ONLY a fully validated positive fixed-group read
               on this exact identified ECU, negotiated T1=100/T3=10.
               Other traffic keeps the previous 30ms reserve.
               Use the nominal 150ms internal timer as a candidate total
               budget, retaining 30ms reserve: 120ms host-side guard.
               This is not a measured wire deadline or a changed ECU
               timer, and never authorizes retransmission or writes. */
            unsigned guard=(unsigned)budget-30u;
            bool extra=j->all&&j->ba_identity&&service==0x21&&
                t1_us==100000&&t3_us==10000&&complete&&!more&&
                (selector==15?group15_layout(out,*used,j->idle):
                               (known_group_layout(out,*used,selector,j->idle)||(j->extra&&extra_layout(out,*used,selector))));
            if(extra)guard=(unsigned)budget+50u-30u;
            if(gap>=guard){j->late_ack++;return false;}
            if(gap>=budget-30u)j->extended_ack++;
            if(!tx(j,ack,app_end))return false;
            now=j->io->now_ms(j->io->ctx);
            if(complete&&!more){
                if(strcmp(j->text,"NO DATA")){
                    if(!j->io->reply_times(j->io->ctx,&first,&last,&data_last)||
                       last<first||last>now||now>=app_end)return false;
                    cur=j->text;
                    while(*cur){
                        if(!next_dlc(&cur,0x3ca,&f)||f.len!=1||f.bytes[0]!=0xa3||
                           !note_a3(j,&a3,&a3_deadline,first,app_end))return false;
                    }
                }
                return finish_a3(j,a3,a3_deadline);
            }
            if(!j->io->reply_times(j->io->ctx,&first,&last,&data_last)||
               last<first||last>now||now>=app_end)return false;
            cur=j->text;
        }else{
            if(!complete||more)return false;
            return finish_a3(j,a3,a3_deadline);
        }
        if(complete&&more){
            if(!vag_rx_begin(&rx,VAG_TP20,0x3ca,false,1,*rxseq,now,
                             (uint32_t)(app_end-now),(uint32_t)(app_end-now)))return false;
        }
    }
    return false;
}
static bool group15_layout(const uint8_t *p,size_t n,bool idle){
    const vag_read_spec_t spec={0x21,0x0f,24,24};
    const uint8_t *data;size_t len;uint8_t nrc;
    if(vag_read_reply(&spec,p,n,&data,&len,&nrc)!=VAG_READ_POSITIVE)return false;
    vag_kwp_cell_t cells[8];
    if(!vag_kwp_cells(data,len,cells,8))return false;
    const uint8_t sig[4][2]={{0x01,0x69},{0x34,0x7a},{0x23,0x14},{0x34,0x7a}};
    for(unsigned i=0;i<4;i++)if(cells[i].format!=sig[i][0]||cells[i].a!=sig[i][1])return false;
    for(unsigned i=4;i<8;i++)if(cells[i].format!=0x25||cells[i].a||cells[i].b)return false;
    return (idle?(cells[0].b>0&&cells[0].b<255):cells[0].b==0)&&cells[2].b!=255;
}
static bool known_group_layout(const uint8_t *p,size_t n,uint8_t id,bool idle){
    int index=group_index(id);
    if(index<0)return false;
    const vag_read_spec_t spec={0x21,id,24,24};
    const uint8_t *data;size_t len;uint8_t nrc;
    if(vag_read_reply(&spec,p,n,&data,&len,&nrc)!=VAG_READ_POSITIVE)return false;
    vag_kwp_cell_t cells[8];
    if(!vag_kwp_cells(data,len,cells,8))return false;
    for(unsigned i=0;i<8;i++){
        unsigned format=known_groups[index].sig[i][0],a=known_groups[index].sig[i][1];
        if(cells[i].format!=format||cells[i].a!=a)return false;
        if(format==0x25&&cells[i].b!=0)return false;
        /* Known RPM cell, use only stopped/idle consistency, not a physical calibration. */
        if(format==1&&a==105&&!(idle?(cells[i].b>0&&cells[i].b<255):cells[i].b==0))return false;
    }
    return true;
}
static bool candidate_reads(job_t *j,vlinker_follow_result_t *r,uint64_t end){
    uint8_t txseq=0,rxseq=0,msg[VAG_MESSAGE_MAX];size_t n=0;
    /* Exact ordinary CALID first, then standard KWP diagnostic mode 89.
       No other session, programming, security access, or arbitrary read. */
    if(at(j,"ATST0A",end)!=VR_OK)return false; /* 40ms inter-response window */
    if(!candidate_exchange(j,0x10,0x89,&txseq,&rxseq,r->peer_t1_us,r->peer_t3_us,
                           end,msg,&n,&r->session_ack,&r->nrc))return false;
    if(n!=2||msg[0]!=0x50||msg[1]!=0x89)return false;
    r->session_ok=true;
    if(!candidate_exchange(j,0x1a,0x9b,&txseq,&rxseq,r->peer_t1_us,r->peer_t3_us,
                           end,msg,&n,&r->identity_ack,&r->nrc))return false;
    static const uint8_t identity[]="\x5a\x9b" "074906032BA 5176";
    if(n<sizeof identity-1||memcmp(msg,identity,sizeof identity-1))return false;
    r->identity_ok=true;j->ba_identity=true;
    /* Preserve V13's proven engine-off and single-group route.
       Only the exactly qualified idle all-group experiment gets
       a 60ms adapter window and bounded proactive channel checks.
       The 150ms candidate total ACK budget/30ms reserve is unchanged. */
    r->measurement_window_ms=40;
    if(j->all)r->failed_group=15;
    j->idle_timing=j->all&&j->idle&&r->peer_t1_us==100000&&
        r->peer_t3_us==10000&&r->block_size==15;
    if(j->idle_timing){
        if(at(j,"ATST0F",end)!=VR_OK)return false;
        r->measurement_window_ms=60;
        if(!proactive_check(j,end))return false;
    }
    if(!candidate_exchange(j,0x21,0x0f,&txseq,&rxseq,r->peer_t1_us,r->peer_t3_us,
                           end,msg,&n,&r->group_ack,&r->nrc)||!group15_layout(msg,n,j->idle))return false;
    memcpy(r->group15,msg+2,24);r->group15_ok=true;r->fuel_at_ms=j->io->now_ms(j->io->ctx);
    if(!j->all)return true;
    r->groups[0].id=15;memcpy(r->groups[0].data,msg+2,24);r->groups_ok=1;
    for(unsigned i=1;i<VLINKER_GROUP_COUNT;i++){
        uint8_t g=known_groups[i].id;
        bool ack=false;
        r->failed_group=g;
        if(!proactive_check(j,end))return false;
        if(!candidate_exchange(j,0x21,g,&txseq,&rxseq,r->peer_t1_us,r->peer_t3_us,
                               end,msg,&n,&ack,&r->nrc)||!ack||!known_group_layout(msg,n,g,j->idle))return false;
        r->groups[i].id=g;memcpy(r->groups[i].data,msg+2,24);r->groups_ok++;
    }
    r->failed_group=0;
    if(j->extra){
        vlinker_extra_result_t *x=j->extra;
        x->status=VR_OK;
        for(unsigned i=0;i<VLINKER_EXTRA_COUNT;i++){
            uint8_t g=extra_groups[i].id;
            bool ack=false;
            x->failed_group=g;
            if(!proactive_check(j,end)||
               !candidate_exchange(j,0x21,g,&txseq,&rxseq,r->peer_t1_us,r->peer_t3_us,end,msg,&n,&ack,&r->nrc)||
               !ack||!extra_layout(msg,n,g)){
                x->status=VR_INVALID;
                break; /* preserve preceding qualified reads; do NOT retry */
            }
            x->groups[x->groups_ok].id=g;
            memcpy(x->groups[x->groups_ok++].data,msg+2,24);
            x->failed_group=0;
        }
    }
    return true;
}
static int route_follow(job_t *j,vlinker_follow_result_t *r){
    /* ODIS EnginContrModulC1KWP2000CAN20, correlated ECF and D-PDU logs:
       tester 02, destination 03, setup TX 202/RX 203, proposed ECU TX 3CA.
       Historical ODIS setup timed out: configured route, not wire proof.
       One setup, guarded normal session and fixed reads, one close. */
    uint64_t end=limit(j,10000);
    vag_can_frame_t f;
    if(at(j,"ATV1",end)!=VR_OK||at(j,"ATD1",end)!=VR_OK||
       at(j,"ATSH202",end)!=VR_OK||at(j,"ATCRA203",end)!=VR_OK||!counters(j,end))
        return VR_INVALID;
    /* BA/5176 static audit: ordinary ISO-TP sets shared diagnostic state 2;
       TP2.0 app 1 accepts 0,1,5, otherwise the ECU can return D7. Wait
       after all OBD/control and adapter setup, not before preflight.
       15 s is a conservative test interval, not a measured ECU timeout.
       This establishes local silence only, not the absence of other bus owners. */
    uint64_t start=j->io->now_ms(j->io->ctx);
    if(!j->io->quiet_until||!j->io->active(j->io->ctx)||
       start>=j->end||j->end-start<25000)return VR_STOP;
    bool quiet=j->io->quiet_until(j->io->ctx,start+15000);
    uint64_t finish=j->io->now_ms(j->io->ctx);
    if(finish>=start&&finish-start<=UINT32_MAX)r->quiet_ms=(uint32_t)(finish-start);
    if(!quiet||!j->io->active(j->io->ctx)||finish<start||
       finish-start<15000||finish>=j->end)return VR_STOP;
    end=limit(j,j->extra?105000:j->all?30000:10000);
    r->setup_attempted=true;
    r->channel_closed=false;
    /* First-response suffix proven on padded ordinary STP31 control;
       this use for a 7-byte C0 is a new bounded qualification. */
    if(!tx(j,"03C00010CA03011",end))return VR_STOP;
    if(!strcmp(j->text,"NO DATA"))return VR_NO_DATA;
    if(!repeated_control(j->text,0x203,&f,&r->setup_replies)||f.len!=7||f.bytes[0]!=2||f.bytes[6]!=1)return VR_INVALID;
    if(f.bytes[1]>=0xd6&&f.bytes[1]<=0xd8){
        r->channel_closed=true;
        r->refusal=true;
        r->refusal_code=f.bytes[1];
        return VR_NO_DATA;
    }
    unsigned ecu=f.bytes[2]|((unsigned)f.bytes[3]<<8);
    unsigned tester=f.bytes[4]|((unsigned)f.bytes[5]<<8);
    if(f.bytes[1]!=0xd0||ecu!=0x3ca||(tester!=0x3cc&&tester!=0x3cd))return VR_INVALID;
    r->setup_reply=true;
    r->tester_tx=tester;
    char hdr[12];snprintf(hdr,sizeof hdr,"ATSH%03X",tester);
    if(at(j,hdr,end)!=VR_OK||at(j,"ATCRA3CA",end)!=VR_OK)return VR_INVALID;
    int result=VR_INVALID;
    if(tx(j,"A00F8AFF32FF1",end)&&repeated_control(j->text,0x3ca,&f,NULL)&&
       f.len==6&&f.bytes[0]==0xa1&&f.bytes[1]>0&&f.bytes[1]<=15&&
       f.bytes[3]==0xff&&f.bytes[5]==0xff){
        uint32_t t1=tp_time_us(f.bytes[2]),t3=tp_time_us(f.bytes[4]);
        if(f.bytes[2]!=0xff&&f.bytes[4]!=0xff&&t1&&t1<=1000000u&&t1>4u*t3){
            r->parameters=true;r->peer_t1_us=t1;r->peer_t3_us=t3;r->block_size=f.bytes[1];
            result=candidate_reads(j,r,end)?VR_OK:VR_INVALID;
        }
    }
    /* The only permitted cleanup on a verified open channel. No guessed
       addresses or retries. STOP/lost prompt cancels further commands. */
    if(!j->io->active(j->io->ctx))return VR_STOP;
    uint64_t close_end=j->io->now_ms(j->io->ctx)+2000;
    if(!tx(j,"A81",close_end)||!repeated_control(j->text,0x3ca,&f,NULL)||f.len!=1||f.bytes[0]!=0xa8)
        return VR_STOP;
    r->channel_closed=true;
    if(!counters(j,close_end))return VR_INVALID;
    r->clean_close=true;
    return result;
}
static vlinker_follow_result_t follow_run(const vlinker_raw_io_t *io,bool route,bool idle,bool all,vlinker_extra_result_t *extra,bool (*permit)(void *),bool retain_fuel){
    vlinker_follow_result_t r={.status=VR_STOP,.channel_closed=true};
    if(!io||!io->active||!io->now_ms||!io->command||!io->active(io->ctx))return r;
    job_t j={.io=io,.end=io->now_ms(io->ctx)+(extra?155000:all?80000:route?55000:35000),.idle=idle,.all=all,.extra=extra};
    if(!tx(&j,"VTI",limit(&j,3000))||strcmp(j.text,"vLinker FS v2.3.24"))return r;
    if(!base(&j,limit(&j,12000),true))return r;
    r.baseline=true;
    if(permit&&!permit(io->ctx)){r.restored=true;r.post_parked=true;return r;}
    if(stp31_control(&j,limit(&j,8000))){
        r.raw_control=true;
        r.status=route?route_follow(&j,&r):fast_follow(&j,&r);
    }else r.status=VR_INVALID;
    if(io->active(io->ctx)){
        if(r.channel_closed){
            r.restored=base(&j,io->now_ms(io->ctx)+12000,false);
            if((idle||all)&&r.restored){
                r.post_parked=parked_state(&j,io->now_ms(io->ctx)+5000);
                if(!r.post_parked)r.status=VR_INVALID;
            }
        }
        else
            /* Local adapter reset only. Unknown ECU channel is not closed
               by resetting the adapter, so leave normal polling fenced. */
            (void)tx(&j,"ATZ",io->now_ms(io->ctx)+3000);
    }
    r.channel_tests=j.channel_tests;r.channel_test_replies=j.channel_test_replies;
    r.proactive_tests=j.proactive_tests;r.proactive_replies=j.proactive_replies;
    r.ack_gap_max_ms=j.ack_gap_max_ms;r.late_ack=j.late_ack;r.extended_ack=j.extended_ack;
    if(!r.restored)r.status=VR_STOP;
    if(!r.restored||!r.channel_closed||r.status!=VR_OK){
        if(!(retain_fuel&&r.restored&&r.channel_closed&&r.clean_close&&r.post_parked&&r.identity_ok&&r.group15_ok&&r.group_ack)){
            r.group15_ok=false;memset(r.group15,0,sizeof r.group15);r.fuel_at_ms=0;
        }
        r.groups_ok=0;memset(r.groups,0,sizeof r.groups);
    }
    return r;
}

vlinker_follow_result_t vlinker_follow_run(const vlinker_raw_io_t *io,bool route){return follow_run(io,route,false,false,NULL,NULL,false);}
vlinker_follow_result_t vlinker_follow_idle_run(const vlinker_raw_io_t *io){return follow_run(io,true,true,false,NULL,NULL,false);}

vlinker_follow_result_t vlinker_follow_all_run(const vlinker_raw_io_t *io,bool idle){return follow_run(io,true,idle,true,NULL,NULL,false);}

vlinker_follow_result_t vlinker_follow_full_run(const vlinker_raw_io_t *io,bool idle,vlinker_extra_result_t *extra){
    if(extra){memset(extra,0,sizeof *extra);extra->status=VR_STOP;}
    vlinker_follow_result_t r=follow_run(io,true,idle,true,extra,NULL,false);
    if(extra&&(!r.restored||!r.channel_closed||!r.identity_ok||r.status!=VR_OK)){
        extra->groups_ok=0;extra->status=VR_STOP;
    }
    return r;
}

vlinker_follow_result_t vlinker_follow_fuel_first_run(const vlinker_raw_io_t *io,vlinker_extra_result_t *extra,bool (*permit)(void *)){
    if(extra){memset(extra,0,sizeof *extra);extra->status=VR_STOP;}
    vlinker_follow_result_t r=follow_run(io,true,true,true,extra,permit,true);
    if(extra&&(!r.restored||!r.channel_closed||!r.identity_ok||r.status!=VR_OK)){
        extra->groups_ok=0;extra->status=VR_STOP;
    }
    return r;
}

/* Fixed LT3 KWP via ISO-TP on the same exclusive adapter. Custom FC uses
 * the actual ECU request ID, not response ID minus 8. No arbitrary request,
 * DTC clear, programming, actuator or coding. Capture candidate bytes only. */
typedef struct {uint16_t tx,rx;uint8_t n;uint8_t sel[12];} lt3_route_t;
static const lt3_route_t lt3_routes[]={
    {0x796,0x797,1,{0x7d}}, /* fuel in litres and percent */
    {0x791,0x4f1,11,{0x49,0x42,0x52,0x40,0x48,0x46,0x41,0x44,0x43,0x51,0x3b}},
    {0x733,0x4f3,3,{0x02,0x01,0x03}},
    /* R06: local ODIS static candidates, only after installed modules above.
       Identity reply and existing stationary guard are mandatory. */
    {0x7e1,0x7e9,2,{0x02,0x03}}, /* ASG906 */
    {0x784,0x785,2,{0x01,0x02}}, /* ESP906 */
    {0x4e0,0x5ff,2,{0x04,0x28}}, /* EZS_LT3: odometer and voltage only */
    {0x6c8,0x4e8,2,{0x20,0x21}}, /* TF906 */
    {0x667,0x4e7,2,{0x02,0xa0}}, /* DBE906 */
    {0x6a5,0x4e5,1,{0x02}},      /* OBF906 */
    {0x730,0x4f0,2,{0x03,0x05}}, /* AAG169 */
    {0x662,0x4e2,3,{0x20,0x22,0x26}}, /* SAM906 */
    {0x792,0x793,2,{0x03,0x07}}, /* MRM906 */
    {0x73b,0x4fb,1,{0x01}},
    {0x739,0x4f9,1,{0x01}},
    {0x72e,0x4ee,2,{0x01,0x02}},
    /* Optional heaters that were absent in actual session 51 go last. */

};
static bool lt3_header(job_t *j,const char *prefix,unsigned id,uint64_t end){
    char cmd[20];snprintf(cmd,sizeof cmd,"%s%03X",prefix,id);
    return at(j,cmd,end)==VR_OK;
}
static bool lt3_route(job_t *j,const lt3_route_t *r,uint64_t end){
    return lt3_header(j,"ATSH",r->tx,end)&&lt3_header(j,"ATCRA",r->rx,end)&&
        lt3_header(j,"ATFCSH",r->tx,end)&&at(j,"ATFCSD300000",end)==VR_OK&&
        at(j,"ATFCSM1",end)==VR_OK;
}
static int lt3_read(job_t *j,const lt3_route_t *r,uint8_t svc,uint8_t sel,
                    vlinker_lt3_result_t *out,uint64_t end){
    if(out->count>=LT3_MAX_ROWS)return VR_STOP;
    vlinker_lt3_row_t *row=&out->rows[out->count++];
    *row=(vlinker_lt3_row_t){.request_id=r->tx,.response_id=r->rx,.service=svc,.selector=sel,.status=VR_STOP};
    char cmd[8];snprintf(cmd,sizeof cmd,"%02X%02X",svc,sel);
    if(!tx(j,cmd,end))return VR_STOP;
    vag_rx_t rx;
    int parsed=vag_elm_isotp_reply(j->text,strlen(j->text),r->rx,false,1,1,&rx);
    if(parsed==VAG_ELM_NO_DATA){row->status=VR_NO_DATA;return VR_NO_DATA;}
    const uint8_t *data;size_t len;
    if(parsed!=VAG_ELM_COMPLETE||!vag_rx_payload(&rx,&data,&len)||len<2||len>LT3_MAX_DATA){
        row->status=VR_INVALID;return VR_INVALID;
    }
    if(len==3&&data[0]==0x7f&&data[1]==svc){
        row->status=VR_NO_DATA;row->nrc=data[2];return VR_NO_DATA;
    }
    if(data[0]!=(uint8_t)(svc+0x40)||data[1]!=sel||(svc==0x10&&len!=2)||(svc==0x1a&&len<3)){row->status=VR_INVALID;return VR_INVALID;}
    /* Known exact measurement lengths. Other HVAC variant layouts remain raw. */
    if(svc==0x21&&((r->tx==0x796&&len!=5)||
       (r->tx==0x733&&len!=(sel==1?14:sel==2?12:10))||
       ((r->tx==0x73b||r->tx==0x739)&&len!=19)||
       (r->tx==0x791&&(len<3||len>16)))) {
        row->status=VR_INVALID;return VR_INVALID;
    }
    row->len=(uint8_t)len;memcpy(row->data,data,len);row->status=VR_OK;
    out->positives++;
    return VR_OK;
}
void vlinker_lt3_collect_guarded_run(const vlinker_raw_io_t *io,vlinker_lt3_result_t *out,bool (*permit)(void *)){
    if(!out)return;
    memset(out,0,sizeof *out);out->status=VR_STOP;
    if(!io||!io->active||!io->now_ms||!io->command||!io->active(io->ctx))return;
    job_t j={.io=io,.end=io->now_ms(io->ctx)+100000,.idle=true};
    if(!tx(&j,"VTI",limit(&j,3000)))return;
    if(strcmp(j.text,"vLinker FS v2.3.24")){
        /* VTI did not alter adapter state. Do not reset a different adapter. */
        out->restored=true;return;
    }
    if(base(&j,limit(&j,12000),true)){
        out->baseline=true;
        if(permit&&!permit(io->ctx))goto restore;
        out->status=VR_OK;
        for(unsigned i=0;i<sizeof lt3_routes/sizeof *lt3_routes;i++){
            const lt3_route_t *r=&lt3_routes[i];
            if(!io->active(io->ctx)||io->now_ms(io->ctx)+5000>=j.end||
               !lt3_route(&j,r,limit(&j,5000))){out->status=VR_INVALID;break;}
            int v=lt3_read(&j,r,0x1a,0x87,out,limit(&j,2500));
            if(v==VR_NO_DATA)goto next_route; /* absent/negative optional ECU */
            if(v!=VR_OK){
                out->status=v;
                /* R07: a complete but invalid reply on a candidate module is
                 * isolated. Never interpret it or send more to that module.
                 * Re-enter ordinary OBD, recheck exact identity and parked
                 * state before continuing. Lost prompt/link is not recoverable. */
                if(i>=3&&v==VR_INVALID&&io->active(io->ctx)){
                    if(base(&j,limit(&j,12000),true))continue;
                    out->parked_lost=true;
                }
                break;
            }
            bool bad=false,extended=false;
            for(unsigned k=0;k<r->n;k++){
                v=lt3_read(&j,r,0x21,r->sel[k],out,limit(&j,2500));
                if(v==VR_INVALID||v==VR_STOP){out->status=v;bad=true;break;}
                /* If default session refused explicitly, use only the ODIS-defined
                   extended session, and return to normal before another ECU. */
                if((i<3||r->tx==0x73b||r->tx==0x739||r->tx==0x72e)&&k==0&&v==VR_NO_DATA&&(out->rows[out->count-1].nrc==0x7e||out->rows[out->count-1].nrc==0x7f||out->rows[out->count-1].nrc==0x80)){
                    v=lt3_read(&j,r,0x10,0x92,out,limit(&j,2500));
                    extended=true;
                    if(v==VR_OK)v=lt3_read(&j,r,0x21,r->sel[k],out,limit(&j,2500));
                    if(v==VR_INVALID||v==VR_STOP){out->status=v;bad=true;break;}
                }
            }
            if(extended){
                v=lt3_read(&j,r,0x10,0x81,out,limit(&j,2500));
                if(v!=VR_OK){out->status=VR_STOP;return;}
            }
            if(bad){
                if(i>=3&&v==VR_INVALID&&!extended&&io->active(io->ctx)){
                    if(base(&j,limit(&j,12000),true))continue;
                    out->parked_lost=true;
                }
                break;
            }
next_route:
            /* Between modules verify stopped engine/speed on ordinary OBD, then next
               route redefines its FC header. No motion monitoring within reply. */
            if(at(&j,"ATFCSM0",limit(&j,2000))!=VR_OK||
               at(&j,"ATSH7DF",limit(&j,2000))!=VR_OK||
               at(&j,"ATCRA",limit(&j,2000))!=VR_OK){out->status=VR_INVALID;break;}
            if(!parked_state(&j,limit(&j,5000))){out->status=VR_INVALID;out->parked_lost=true;break;}
        }
    }
restore:
    if(io->active(io->ctx))out->restored=base(&j,io->now_ms(io->ctx)+12000,false);
    if(!out->restored)out->status=VR_STOP;
}
void vlinker_lt3_collect_run(const vlinker_raw_io_t *io,vlinker_lt3_result_t *out){
    vlinker_lt3_collect_guarded_run(io,out,NULL);
}
