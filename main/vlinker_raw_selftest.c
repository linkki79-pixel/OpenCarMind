/* MIT. In-memory adapter tests, callable on the same ESP32 image. */
#include "vlinker_raw_test.h"
#include <string.h>
#include <stdio.h>

typedef struct { uint64_t t; unsigned commands,raw_requests,counts; int fault;
    bool alive,stp,user1,open,filter,fixed,dlc,raw_seen,bad; } fake_t;
static uint64_t tm(void *p){return ((fake_t*)p)->t;}
static bool active(void *p){return ((fake_t*)p)->alive;}
static bool cmd(void *p,const char *c,char *out,size_t cap,uint64_t end){
    fake_t *f=p;f->t+=1;f->commands++;
    if(f->t>=end||!f->alive)return false;
    if(!strncmp(c,"ATSP",4)||!strcmp(c,"91C00010000301")||!strcmp(c,"03C00010CA0301")||!strcmp(c,"A8"))f->bad=true;
    const char *v="OK";
    if(!strcmp(c,"VTI"))v=f->fault==7?"other":"vLinker FS v2.3.24";
    else if(!strcmp(c,"ATZ")){
        f->stp=f->user1=f->open=f->filter=f->fixed=f->dlc=false;
        v="ELM327 v2.3";
    }else if(!strcmp(c,"ATTP6"))v=f->fault==8?"?":"OK";
    else if(!strcmp(c,"STP31"))f->stp=true;
    else if(!strcmp(c,"ATTPB"))f->user1=true;
    else if(!strcmp(c,"STPR"))v="31";
    else if(!strcmp(c,"STPBRR"))v="500000";
    else if(!strcmp(c,"ATDPN"))v=f->user1?"B":"6";
    else if(!strcmp(c,"STPO")){f->open=true;if(f->fault==9)v="?";}
    else if(!strcmp(c,"STFPA 07E8,07FF")||!strcmp(c,"STFAP 07E8,07FF"))f->filter=true;
    else if(!strcmp(c,"ATV0"))f->fixed=true;
    else if(!strcmp(c,"ATV1"))f->fixed=false;
    else if(!strcmp(c,"ATD1"))f->dlc=true;
    else if(!strcmp(c,"ATD0"))f->dlc=false;
    else if(!strcmp(c,"ATCS"))v="T:00 R:00 F:0";
    else if(!strcmp(c,"0100")||!strcmp(c,"01001")){
        if(!strcmp(c,"01001"))f->counts++;
        v=f->fault==6&&f->raw_seen?"NO DATA":"7E8064100983B8019";
        if(f->fault==10&&!strcmp(c,"01001"))v="?";
    }else if(!strcmp(c,"0904"))v=f->fault==4?"NO DATA":
        "7E81013490401303734\n7E82139303630333242\n7E82241203531373600";
    else if(!strcmp(c,"010C"))v=f->fault==11?"7E804410C0100":"7E804410C0000";
    else if(!strcmp(c,"010D"))v="7E803410D00";
    else if(!strcmp(c,"0201000000000000")||!strcmp(c,"020100")){
        f->raw_requests++;f->raw_seen=true;
        bool pad=strlen(c)==16;
        bool ok=(!f->stp&&!f->user1)||
          (f->stp&&(f->fault==0||f->fault==6||f->fault==10||
             (f->fault==1&&f->open)||(f->fault==2&&f->filter)||(f->fault==9&&f->filter)))||
          (f->user1&&f->fault==3);
        if(f->fault==5&&f->stp){f->alive=false;return false;}
        if(!ok||(!pad&&!f->fixed))v="NO DATA";
        else v=f->dlc?"7E88064100983B801900":"7E8064100983B801900";
    }else if(strncmp(c,"AT",2)&&strncmp(c,"ST",2))f->bad=true;
    snprintf(out,cap,"%s",v);return true;
}
unsigned vlinker_raw_selftest(void){
    unsigned failures=0;
    for(int f=0;f<=11;f++){
        fake_t p={.alive=true,.fault=f,.t=1000};
        vlinker_raw_io_t io={&p,tm,active,cmd,NULL,NULL,NULL};
        vlinker_raw_result_t r=vlinker_raw_run(&io);
        bool ok=!p.bad;
        if(f<=2||f==9||f==10)ok=ok&&r.reference&&r.stp31&&r.restored&&
            !r.short_variable&&r.short_fixed&&r.rx_dlc==8;
        if(f==3)ok=ok&&r.reference&&r.user1&&r.restored&&!r.stp31;
        if(f==4||f==7||f==8||f==11)ok=ok&&!p.raw_requests&&!r.restored;
        if(f==5||f==6)ok=ok&&!r.restored&&r.status==VR_STOP;
        if(f==10)ok=ok&&!r.timing_complete&&p.counts==1;
        if(f==0)ok=ok&&r.timing_complete&&p.counts==3;
        if(!ok){printf("OCM_RAW_SELFTEST_FAIL case=%d status=%d arms=%u restored=%d dlc=%d\n",
            f,r.status,r.arms,r.restored,r.rx_dlc);failures++;}
    }
    return failures;
}

/* Follow-up emulator deliberately independent of the old fake raw matrix. */
typedef struct {
    uint64_t t,last_ecu,quiet_end,first,last,data_last;
    unsigned fault,setup,params,close,count,raw,restore,quiet_calls,session,ident,group,acks;
    bool alive,stp,dlc,variable,short_timeout,opened,bad,known_base;
    char tx[8],rx[8];
} follow_fake_t;
static uint64_t ft(void *p){return ((follow_fake_t*)p)->t;}
static bool fa(void *p){return ((follow_fake_t*)p)->alive;}
static bool frt(void *p,uint64_t *first,uint64_t *last,uint64_t *data_last){
    follow_fake_t *f=p;*first=f->first;*last=f->last;*data_last=f->data_last?f->data_last:f->last;return f->alive;
}
static bool fq(void *p,uint64_t until){
    follow_fake_t *f=p;
    f->quiet_calls++;
    if(!f->alive||until-f->t!=15000||!f->raw||!f->known_base||
       !f->stp||!f->dlc||!f->variable||strcmp(f->tx,"202")||strcmp(f->rx,"203")||f->setup)
        f->bad=true;
    if(f->fault==23){f->t+=100;f->alive=false;return false;}
    if(f->fault==24){f->t+=14999;return true;}
    if(f->fault==25){f->t+=100;return false;}
    if(f->fault==26){f->t=until+60000;return true;}
    f->t=until;f->quiet_end=until;
    return true;
}
static void make_batch(char *out,size_t cap,const uint8_t *msg,size_t n,
        unsigned txack,unsigned seq,unsigned fault){
    size_t used=(size_t)snprintf(out,cap,"3CA1%02X",txack);
    unsigned frame=0;
    for(size_t off=0;off<n;){
        uint8_t b[8];unsigned pre=off?1:3;
        unsigned k=(unsigned)(n-off<8-pre?n-off:8-pre);
        bool last=off+k==n;
        b[0]=(uint8_t)((last?0x10:0x20)|(seq++&15));
        if(!off){b[1]=(uint8_t)(n>>8);b[2]=(uint8_t)n;}
        memcpy(b+pre,msg+off,k);
        if(fault==35&&last)break;
        if(fault==41&&frame==0)
            used+=(size_t)snprintf(out+used,cap-used,"\n3CB%u",pre+k);
        else used+=(size_t)snprintf(out+used,cap-used,"\n3CA%u",pre+k);
        for(unsigned i=0;i<pre+k;i++)used+=(size_t)snprintf(out+used,cap-used,"%02X",b[i]);
        if(fault==42&&frame==0){
            used+=(size_t)snprintf(out+used,cap-used,"\n3CA%u",pre+k);
            for(unsigned i=0;i<pre+k;i++)used+=(size_t)snprintf(out+used,cap-used,"%02X",b[i]);
        }
        frame++;off+=k;
    }
}
static bool fc(void *p,const char *c,char *out,size_t cap,uint64_t end){
    follow_fake_t *f=p;
    f->t+=2;f->first=f->last=f->t;f->data_last=0;
    if(!f->alive||f->t>=end)return false;
    if(f->quiet_end&&!f->setup&&strcmp(c,"03C00010CA03011"))f->bad=true;
    if(c[0]!='A'&&c[0]!='S'&&strcmp(c,"VTI")&&strcmp(c,"03C00010CA03011"))f->last_ecu=f->t;
    const char *v="OK";
    if(!strcmp(c,"VTI"))v="vLinker FS v2.3.24";
    else if(!strcmp(c,"ATZ")){
        if(f->raw||f->setup)f->restore++;
        f->stp=f->dlc=f->variable=f->short_timeout=false;
        f->tx[0]=f->rx[0]=0;
        v="ELM327 v2.3";
    }else if(!strcmp(c,"STP31"))f->stp=true;
    else if(!strcmp(c,"STPR"))v=f->stp?"31":"6";
    else if(!strcmp(c,"STPBRR"))v="500000";
    else if(!strcmp(c,"ATD0"))f->dlc=false;
    else if(!strcmp(c,"ATD1"))f->dlc=true;
    else if(!strcmp(c,"ATV1"))f->variable=true;
    else if(!strcmp(c,"ATST19"))f->short_timeout=true;
    else if(!strcmp(c,"ATST32"))f->short_timeout=false;
    else if(!strncmp(c,"ATSH",4))snprintf(f->tx,sizeof f->tx,"%s",c+4);
    else if(!strncmp(c,"ATCRA",5))snprintf(f->rx,sizeof f->rx,"%s",c+5);
    else if(!strcmp(c,"ATCS"))v="T:00 R:00 F:0";
    else if(!strcmp(c,"0100")){
        if(f->opened)f->bad=true;
        v=f->fault==15&&f->restore?"NO DATA":"7E8064100983B8019";
    }else if(!strcmp(c,"0904"))v=f->fault==14?"NO DATA":
        "7E81013490401303734\n7E82139303630333242\n7E82241203531373600";
    else if(!strcmp(c,"010C")){
        if(f->fault>=67&&f->fault<=76){
            v=f->fault==68?"7E804410C0000":f->fault==69?"7E804410C1F40":
                f->fault==74&&f->restore?"7E804410C0000":"7E804410C0C80";
        }else v=f->fault==16?"7E804410C0100":"7E804410C0000";
    }
    else if(!strcmp(c,"010D")){v=f->fault==70||(f->fault==73&&f->restore)?"7E803410D05":"7E803410D00";f->known_base=true;}
    else if(!strcmp(c,"0201000000000000")||!strcmp(c,"02010000000000001")){
        if(!f->known_base||!f->stp||f->dlc||strcmp(f->tx,"7DF")||strcmp(f->rx,"7E8")||f->opened)f->bad=true;
        f->raw++;
        bool counted=strlen(c)==17;
        if(counted)f->count++;
        if(f->fault==1&&counted)v="?";
        else if(f->fault==2&&f->short_timeout)v="NO DATA";
        else if(f->fault==3&&counted)v="7E9064100983B801900";
        else if(f->fault==4&&counted){f->alive=false;return false;}
        else if(f->fault==17)v="NO DATA";
        else v="7E8064100983B801900";
    }else if(!strcmp(c,"03C00010CA03011")){
        f->setup++;
        if(!f->stp||!f->dlc||!f->variable||strcmp(f->tx,"202")||strcmp(f->rx,"203")||!f->raw||f->setup>1||f->quiet_calls!=1||!f->quiet_end||f->t-f->last_ecu<15000)f->bad=true;
        f->opened=true;
        if(f->fault==6)v="NO DATA";
        else if(f->fault==7)v="201702D0CA03CC0301";
        else if(f->fault==8)v="203802D0CA03CC0301"; /* inconsistent DLC */
        else if(f->fault==9)v="203702D0CA03100301"; /* rejected address range */
        else if(f->fault==10){v="203702D70000CC0301";f->opened=false;}
        else if(f->fault==13){f->alive=false;return false;}
        else if(f->fault==18)v="203700D0CA03CC0301"; /* wrong tester */
        else if(f->fault==19)v="203702D00003CC0301"; /* wrong ECU channel */
        else if(f->fault==20)v="203702D0CA03CA0301"; /* channel collision */
        else if(f->fault==21)v="203702D0CA03E00701"; /* ordinary OBD address */
        else if(f->fault==22)v="291700D00003400701"; /* stale former profile */
        else if(f->fault==27)v="203702D0CA03CD0301";
        else if(f->fault==28)v="203702D0CA03400701";
        else if(f->fault==30){
            out[0]=0;
            for(unsigned i=0;i<11;i++)snprintf(out+strlen(out),cap-strlen(out),"%s203702D0CA03CC0301",i?"\n":"");
            return true;
        }else if(f->fault==31)v="203702D0CA03CC0301\n203702D0CA03CD0301";
        else if(f->fault==44)v="?";
        else if(f->fault==45){
            out[0]=0;
            for(unsigned i=0;i<25;i++)snprintf(out+strlen(out),cap-strlen(out),"%s203702D0CA03CC0301",i?"\n":"");
            return true;
        }else v="203702D0CA03CC0301";
    }else if(!strcmp(c,"A00F8AFF32FF1")){
        f->params++;
        if(!f->opened||!f->stp||!f->dlc||strcmp(f->tx,f->fault==27?"3CD":"3CC")||strcmp(f->rx,"3CA")||f->params>1)f->bad=true;
        if(f->fault==11)v="NO DATA";
        else if(f->fault==12)v="3CA6A1008AFF32FF";
        else if(f->fault==32)v="3CA6A10F8AFF32FF\n3CA6A10F8AFF32FF";
        else if(f->fault==43)v="3CA6A10F45FF32FF";
        else v="3CA6A10F8AFF32FF";
    }else if(!strcmp(c,"1000021089")){
        f->session++;
        if(!f->opened||!f->params||strcmp(f->rx,"3CA")||f->session!=1||f->ident||f->group||f->acks)f->bad=true;
        if(f->fault==48)v="3CA1B1";
        else if(f->fault==49)v="3CA1B1\n3CA61000037F1022";
        else if(f->fault==52||f->fault==53)v="3CA1B1\n3CA61000037F1078";
        else if(f->fault==56)v="3CA1B1\n3CA51000025081";
        else{
            if(f->fault==50){f->first=f->t+30;f->last=f->t+160;f->t+=200;}
            if(f->fault==51){f->first=f->t+30;f->last=f->t+40;f->t+=125;}
            if(f->fault==55){f->first=f->t+130;f->last=f->t+140;f->t+=150;}
            v="3CA1B1\n3CA51000025089";
        }
    }else if(!strcmp(c,"B1")){
        f->acks++;
        if(f->session!=1||f->ident||f->group||f->acks!=1||!f->opened)f->bad=true;
        v=f->fault==52?"3CA51100025089":"NO DATA";
    }else if(!strcmp(c,"B2")&&f->fault==52){
        f->acks++;
        if(f->session!=1||f->ident||f->group||f->acks!=2||!f->opened)f->bad=true;
        v="NO DATA";
    }else if(!strcmp(c,"1100021A9B")){
        f->ident++;
        if(!f->opened||!f->params||strcmp(f->rx,"3CA")||f->session!=1||f->ident>1||f->group||f->acks!=(f->fault==52?2u:1u))f->bad=true;
        if(f->fault==37){f->t=end;f->alive=false;return false;}
        if(f->fault==54){snprintf(out,cap,"3CA1B2");return true;}
        if(f->fault>=58&&f->fault<=66){
            const char *q="3CA1B2\n3CA61180037F1A78"; /* exact V6 trace */
            if(f->fault==60)q="3CA1B2\n3CA61180037F2178"; /* wrong service */
            if(f->fault==61)q="3CA1B2\n3CA61180037F1A22"; /* not pending */
            if(f->fault==62)q="3CA1B2\n3CA61190037F1A78"; /* unknown flags */
            if(f->fault==63)q="3CA1B2\n3CA61180047F1A78"; /* wrong length */
            if(f->fault==64)q="3CA1B2\n3CA61280037F1A78"; /* wrong sequence */
            if(f->fault==65){f->first=f->t+43;f->last=f->t+73;f->t+=145;} /* too late */
            else{f->first=f->t+43;f->last=f->t+73;f->t+=118;}
            snprintf(out,cap,"%s",q);return true;
        }
        uint8_t m[]="\x5a\x9b" "074906032BA 5176";
        if(f->fault==33)m[2]='X';
        make_batch(out,cap,m,sizeof m-1,f->fault==34?0xb3:0xb2,f->fault==52?2:1,
                   f->fault==41?41:0);
        return true;
    }else if(!strcmp(c,"B2")&&(f->fault==58||f->fault==59||f->fault==66)){
        f->acks++;
        if(f->ident!=1||f->group||f->acks!=2||!f->opened)f->bad=true;
        if(f->fault==59){snprintf(out,cap,"NO DATA");return true;}
        if(f->fault==66){snprintf(out,cap,"3CA61280037F1A78");return true;}
        uint8_t m[]="\x5a\x9b" "074906032BA 5176";
        /* ACK continuation returns application data only, no request ACK. */
        make_batch(out,cap,m,sizeof m-1,0xb2,2,0);
        char *data=strchr(out,'\n');
        if(!data)return false;
        memmove(out,data+1,strlen(data+1)+1);
        return true;
    }else if(!strcmp(c,"B3")&&f->fault==66){
        f->acks++;
        if(f->ident!=1||f->group||f->acks!=3||!f->opened)f->bad=true;
        uint8_t m[]="\x5a\x9b" "074906032BA 5176";
        make_batch(out,cap,m,sizeof m-1,0xb2,3,0);
        char *data=strchr(out,'\n');if(!data)return false;
        memmove(out,data+1,strlen(data+1)+1);return true;
    }else if(!strcmp(c,f->fault==66?"B6":(f->fault==52||f->fault==58)?"B5":"B4")){
        f->acks++;
        if(f->ident!=1||f->group||f->acks!=(f->fault==66?4u:(f->fault==52||f->fault==58)?3u:2u)||!f->opened)f->bad=true;
        v=f->fault==40?"?":"NO DATA";
    }else if(!strcmp(c,"120002210F")){
        f->group++;
        if(f->ident!=1||f->acks!=(f->fault==66?4u:(f->fault==52||f->fault==58)?3u:2u)||f->group!=1||!f->opened)f->bad=true;
        uint8_t m[]={0x61,0x0f,1,0x69,0,0x34,0x7a,0,0x23,0x14,0,0x34,0x7a,0,
                     0x25,0,0,0x25,0,0,0x25,0,0,0x25,0,0};
        if(f->fault==36)m[8]=0x22;
        if(f->fault==38)m[10]=255;
        if(f->fault==39)m[4]=1;
        if(f->fault==47)m[1]=0x10;
        if(f->fault>=67&&f->fault<=76){m[4]=f->fault==71?0:f->fault==76?255:38;m[10]=f->fault==72?255:8;}
        make_batch(out,cap,m,sizeof m,0xb3,f->fault==66?6:(f->fault==52||f->fault==58)?5:4,f->fault);
        return true;
    }else if(!strcmp(c,f->fault==66?"BA":(f->fault==52||f->fault==58)?"B9":"B8")){
        f->acks++;
        if(f->ident!=1||f->group!=1||f->acks!=(f->fault==66?5u:(f->fault==52||f->fault==58)?4u:3u)||!f->opened)f->bad=true;
        v="NO DATA";
    }else if(!strcmp(c,"A81")){
        f->close++;
        if(!f->opened||strcmp(f->tx,f->fault==27?"3CD":"3CC")||strcmp(f->rx,"3CA")||f->close>1)f->bad=true;
        if(f->fault==5||f->fault==46)v="NO DATA";
        else{v=f->fault==32?"3CA1A8\n3CA1A8":"3CA1A8";f->opened=false;}
    }else if(strncmp(c,"AT",2)&&strncmp(c,"ST",2))f->bad=true;
    if(!strncmp(c,"ATSP",4)||!strcmp(c,"ATSH7E0"))f->bad=true;
    snprintf(out,cap,"%s",v);
    return true;
}
static const uint8_t all_ids[]={15,1,4,8,11,22,24,67,68,69,70,73,75};
static const uint8_t all_payloads[13][24]={
    {0x01,0x69,0x00,0x34,0x7a,0x9d,0x23,0x14,0x00,0x34,0x7a,0x57,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00},
    {0x01,0x69,0x00,0x27,0x46,0x00,0x64,0x45,0x00,0x05,0x09,0x00,0x31,0xc8,0x00,0x12,0xff,0x00,0x12,0xff,0x00,0x21,0xff,0x00},
    {0x01,0x69,0x00,0x1b,0x1f,0x00,0x16,0x0a,0x00,0x64,0x45,0x00,0x08,0x0a,0x00,0x27,0x46,0x00,0x25,0x00,0x00,0x05,0x09,0x00},
    {0x01,0x69,0x00,0x34,0x7a,0x00,0x34,0x7a,0x00,0x34,0x7a,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00},
    {0x01,0x69,0x00,0x12,0xff,0x00,0x12,0xff,0x00,0x17,0x65,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00},
    {0x01,0x69,0x00,0x64,0x45,0x00,0x64,0x45,0x00,0x17,0x65,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00},
    {0x01,0x69,0x00,0x12,0xff,0x00,0x12,0xff,0x00,0x12,0xff,0x00,0x10,0x02,0x00,0x10,0x1f,0x00,0x25,0x00,0x00,0x25,0x00,0x00},
    {0x05,0x3c,0x00,0x05,0x3c,0x00,0x71,0xff,0x00,0x71,0xff,0x00,0x01,0x69,0x00,0x27,0x46,0x00,0x07,0x64,0x00,0x05,0x09,0x00},
    {0x17,0x65,0x00,0x08,0x0a,0x00,0x17,0x65,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00},
    {0x10,0xff,0x00,0x10,0xff,0x00,0x10,0xff,0x00,0x10,0xff,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00},
    {0x10,0xff,0x00,0x3e,0xc3,0x00,0x30,0x00,0x00,0x30,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00},
    {0x13,0x1b,0x00,0x5c,0x0a,0x00,0x08,0x78,0x00,0x17,0x65,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00},
    {0x05,0x3c,0x00,0x05,0x3c,0x00,0x17,0x65,0x00,0x05,0x3c,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00,0x25,0x00,0x00},
};

typedef struct {const char *reply;unsigned first,last,data,prompt;} captured_group_t;
static const captured_group_t v13_off[]={
    {"3CA1B3\n3CA82A001A610F016900\n3CA82B347AA123140034\n3CA82C7A572500002500\n3CA81D00250000250000",43,89,89,134},
    {"3CA1B4\n3CA82E001A6101016900\n3CA82F27460064450005\n3CA820096831C80012FF\n3CA8116012FF6721FF00",43,89,89,149},
    {"3CA1B5\n3CA822001A6104016900\n3CA8231B1F80160A0064\n3CA8244500080A102746\n3CA81500250000050968\n3CA1A3",43,133,89,179},
    {"3CA1B6\n3CA826001A6108016900\n3CA827347A57347A3234\n3CA8287A682500002500\n3CA81900250000250000",43,104,104,149},
    {"3CA1B7\n3CA82A001A610B016900\n3CA82B12FF6212FF6717\n3CA82C650C2500002500\n3CA81D00250000250000",43,134,134,149},
    {"3CA1B8\n3CA82E001A6116016900\n3CA82F64454964450017\n3CA82065182500002500\n3CA81100250000250000",43,104,104,149},
    {"3CA1B9\n3CA822001A6118016900\n3CA82312FF6112FF6012\n3CA824FF671002FF101F\n3CA8151F250000250000",43,104,104,149},
    {"3CA1BA\n3CA826001A6143053C64\n3CA827053C6571FF8071\n3CA828FF800169002746\n3CA81900076400050968\n3CA1A3",43,133,89,179},
    {"3CA1BB\n3CA82A001A6144176524\n3CA82B080A0117650025\n3CA82C00002500002500\n3CA81D00250000250000",43,89,89,134},
    {"3CA1BC\n3CA82E001A614510FF00\n3CA82F10FF0010FF0010\n3CA820FF002500002500\n3CA81100250000250000",43,89,89,149},
    {"3CA1BD\n3CA822001A614610FF00\n3CA8233EC30030000030\n3CA82400002500002500\n3CA81500250000250000",73,104,104,149},
    {"3CA1BE\n3CA826001A6149131B87\n3CA8275C0A2008781B17\n3CA82865242500002500\n3CA81900250000250000",43,104,104,149},
    {"3CA1BF\n3CA82A001A614B053C64\n3CA82B053C6417652405\n3CA82C3C672500002500\n3CA81D00250000250000\n3CA1A3",43,148,104,179},
};
static const captured_group_t v13_idle[]={
    {"3CA1B3\n3CA82A001A610F016928\n3CA82B347A5023140734\n3CA82C7A322500002500\n3CA81D00250000250000",43,104,104,149},
    {"3CA1B4\n3CA82E001A6101016928\n3CA82F27462264452D05\n3CA820096C31C86112FF\n3CA8116012FF6721FF00",43,89,89,134},
    {"3CA1B5\n3CA822001A6104016928\n3CA8231B1F8E160A3764\n3CA824452D080A002746\n3CA8152225000005096C\n3CA1A3",43,133,89,179},
    {"3CA1B6\n3CA826001A6108016928\n3CA827347A32347A8534\n3CA8287A7D2500002500\n3CA81900250000250000",43,89,89,134},
    {"3CA1B7\n3CA82A001A610B016928\n3CA82B12FF6712FF6717\n3CA82C658C2500002500\n3CA81D00250000250000",43,104,104,149},
    {"3CA1B8",43,43,0,74},
};

/* Actual V7 session/identity responses and group15 engine-off bytes;
 * the remaining group payloads are explicitly synthetic static fixtures.
 * Check every expected request and independent sequence counter. */
typedef struct {
    follow_fake_t base;
    unsigned scenario,step,index,requests,group_acks,a3_replies,measurement_sets,long_sets,probes,probe_ok;
    uint64_t last_probe;
    bool idle,waiting,just_failed,a3_pending;
} full_fake_t;
static bool full_fc(void *p,const char *c,char *out,size_t cap,uint64_t end){
    full_fake_t *x=p;follow_fake_t *f=&x->base;
    if(!strcmp(c,"010C")||!strcmp(c,"010D")){
        if(!fc(f,c,out,cap,end))return false;
        if(!strcmp(c,"010C")){
            bool on=x->idle&&x->scenario!=9;
            if(x->scenario==10)on=true;
            snprintf(out,cap,"%s",on?"7E804410C0C80":"7E804410C0000");
        }else if(x->scenario==7&&f->restore)snprintf(out,cap,"7E803410D01");
        return true;
    }
    if(!strcmp(c,"ATST07")){f->bad=true;return false;}
    if(!strcmp(c,"ATST0F")){
        if(x->scenario<35||x->scenario==46||!x->idle||!f->opened||!f->params||
           x->step!=5||x->requests||x->long_sets++)f->bad=true;
        if(!fc(f,c,out,cap,end))return false;
        if(x->scenario==42)snprintf(out,cap,"?");
        return true;
    }
    if(!strcmp(c,"ATST0A")){
        if(!f->opened||!f->params||x->step||x->measurement_sets++)f->bad=true;
        return fc(f,c,out,cap,end);
    }
    if(!strcmp(c,"A00F8AFF32FF1")&&x->scenario>=24){
        if(!fc(f,c,out,cap,end))return false;
        if(x->scenario!=32)snprintf(out,cap,"3CA6A10F8AFF4AFF");
        return true;
    }
    if(!f->opened||!f->params||!strcmp(c,"A81")||!strncmp(c,"AT",2)||!strncmp(c,"ST",2))
        return fc(f,c,out,cap,end);
    if(!f->alive||f->t>=end)return false;
    const char *request[]={"1000021089","B1","1100021A9B","B2","BA"};
    const char *reply[]={"3CA1B1\n3CA51000025089","NO DATA",
        "3CA1B2\n3CA61180037F1A78",
        "3CA82200305A9B303734\n3CA82339303630333242\n3CA82441203531373603\n"
        "3CA825000C0611111111\n3CA8261111523520322C\n3CA827354C2045444320\n"
        "3CA82830453031444720\n3CA21920","NO DATA"};
    uint64_t start=f->t;f->data_last=0;
    if(!strcmp(c,"A3")){
        if(x->scenario<35||x->scenario==46||!x->idle||!x->long_sets||
           x->step!=5||x->waiting||x->a3_pending||
           (x->last_probe&&start-x->last_probe<400))f->bad=true;
        x->probes++;
        if(x->scenario==44){f->alive=false;return false;}
        const char *v="3CA6A10F8AFF4AFF";
        if(x->probes==1){
            if(x->scenario==37)v="NO DATA";
            if(x->scenario==38)v="3CA6A10F8AFF32FF";
            if(x->scenario==39)v="3CB6A10F8AFF4AFF";
            if(x->scenario==40){v="3CA1A3\n3CA6A10F8AFF4AFF";x->a3_pending=true;}
            if(x->scenario==43)v="3CA6A10F8AFF4AFF\n3CA51000025089";
            if(x->scenario==47)v="3CA6A10F8AFF4AFF\n3CA6A10F8AFF4AFF";
        }
        f->first=start+43;f->last=start+58;f->t=start+118;
        snprintf(out,cap,"%s",v);
        if(x->scenario!=37&&x->scenario!=38&&x->scenario!=39&&x->scenario!=43){
            x->probe_ok++;x->last_probe=start;
        }
        return f->t<=end;
    }
    if(!strcmp(c,"A10F8AFF32FF")){
        if(!x->a3_pending||x->waiting){f->bad=true;return false;}
        x->a3_pending=false;x->a3_replies++;x->last_probe=start;
        f->first=f->last=f->t=start+58;
        snprintf(out,cap,"%s",x->scenario==17?"3CA1A8":"NO DATA");
        return f->t<=end;
    }
    if(x->a3_pending&&!x->waiting){f->bad=true;return false;}
    if(x->step<5){
        if(strcmp(c,request[x->step])){f->bad=true;return false;}
        unsigned step=x->step++;
        f->first=start+(step==1||step==4?58:43);
        f->last=start+(step==1||step==4?58:step==3?104:73);
        f->t=start+(step==1||step==4?58:step==3?149:step==2?119:103);
        if(f->t>end)return false;
        snprintf(out,cap,"%s",reply[step]);
        return true;
    }
    if(x->index>=13){f->bad=true;return false;}
    unsigned g=all_ids[x->index],seq=(10+4*x->index)&15;
    char expected[24];
    if(x->waiting){
        snprintf(expected,sizeof expected,"%02X",0xb0u|((seq+4)&15));
        if(strcmp(c,expected)){f->bad=true;return false;}
        x->waiting=false;x->group_acks++;x->index++;
        f->first=f->last=f->t=start+58;
        if(x->scenario==15&&x->index==3){x->a3_pending=true;snprintf(out,cap,"3CA1A3");}
        else snprintf(out,cap,"NO DATA");
        return f->t<=end;
    }
    snprintf(expected,sizeof expected,"%02X000221%02X",0x10u|((2+x->index)&15),g);
    if(strcmp(c,expected)){f->bad=true;return false;}
    if(x->measurement_sets!=1)f->bad=true;
    if(x->scenario>=35&&x->scenario!=46&&
       (!x->long_sets||!x->last_probe||start-x->last_probe>=400))f->bad=true;
    x->requests++;x->waiting=true;
    uint8_t m[26]={0x61,(uint8_t)g};
    memcpy(m+2,all_payloads[x->index],24);
    if(x->idle){
        for(unsigned i=2;i<26;i+=3)if(m[i]==1&&m[i+1]==105)m[i+2]=38;
        if(g==15)m[10]=8;
    }
    if(x->scenario>=13&&x->scenario<24&&x->index<=2){
        /* Exact captured V9 idle first three groups. Subsequent groups
           are synthetic. Per-line timestamps are modeled, not measured. */
        static const char *actual[]={
            "3CA1B3\n3CA82A001A610F016928\n3CA82B347A5023140734\n3CA82C7A322500002500\n3CA81D00250000250000",
            "3CA1B4\n3CA82E001A6101016928\n3CA82F27462364452D05\n3CA820096B31C86012FF\n3CA8116012FF6821FF00",
            "3CA1B5\n3CA822001A6104016928\n3CA8231B1F8E160A3864\n3CA824452D080A002746\n3CA8152325000005096B"};
        snprintf(out,cap,"%s",actual[x->index]);
        f->first=start+43;f->data_last=f->last=start+104;f->t=start+149;
        if(x->index==2&&x->scenario!=15){
            const char *tail=x->scenario==16?"\n3CA1A4":
                x->scenario==19?"\n3CB1A3":x->scenario==20?"\n3CA2A300":
                x->scenario==21?"\n3CA1A3\n3CA1A3\n3CA1A3":
                x->scenario==22?"\n3CA1A3\n3CA11A":
                x->scenario==14?"\n3CA1A3\n3CA1A3":"\n3CA1A3";
            if(x->scenario==23){
                snprintf(out,cap,"3CA1B5\n3CA822001A6104016928\n3CA1A3\n3CA8231B1F8E160A3864\n3CA824452D080A002746\n3CA8152325000005096B");
            }else snprintf(out+strlen(out),cap-strlen(out),"%s",tail);
            x->a3_pending=true;
            f->last=start+119;f->t=start+164;
            if(x->scenario==18)f->data_last=start+89;
        }
        return f->t<=end;
    }
    if(x->scenario==46){
        /* Exact V13 engine-off regression, all thirteen replies. */
        const captured_group_t *c=&v13_off[x->index];
        snprintf(out,cap,"%s",c->reply);
        f->first=start+c->first;f->last=start+c->last;
        f->data_last=start+c->data;f->t=start+c->prompt;
        if(strstr(c->reply,"3CA1A3"))x->a3_pending=true;
        return f->t<=end;
    }
    if(x->scenario>=35&&x->index<5){
        /* Actual first five V13 idle replies; model +20ms prompt wait.
           The recorded A3 remains present as an adverse timing case. */
        const captured_group_t *c=&v13_idle[x->index];
        snprintf(out,cap,"%s",c->reply);
        f->first=start+c->first;f->last=start+c->last;
        f->data_last=start+c->data;f->t=start+c->prompt+20;
        if(strstr(c->reply,"3CA1A3"))x->a3_pending=true;
        return f->t<=end;
    }
    if(x->scenario>=35&&x->index==5){
        /* Actual ACK-only V13 group22 plus counterfactual delayed
           positive data. The values for the latter are synthetic. */
        if(x->scenario==36){
            const captured_group_t *c=&v13_idle[5];
            snprintf(out,cap,"%s",c->reply);
            f->first=f->last=start+c->first;f->data_last=0;
            f->t=start+c->prompt+20;return f->t<=end;
        }
        m[7]=45;m[10]=45; /* plausible rail codes, not live evidence */
        if(x->scenario==48)m[5]^=1; /* wrong signature */
        make_batch(out,cap,m,sizeof m,0xb0u|((3+x->index)&15),seq,0);
        f->first=start+43;f->data_last=f->last=start+144;
        f->t=start+209; /* delayed response captured in longer window */
        if(x->scenario==41)f->t=start+264; /* 120ms host gap: reject */
        if(x->scenario==45||x->scenario==48){
            snprintf(out+strlen(out),cap-strlen(out),"\n3CA1A3");
            x->a3_pending=true;f->last=start+189;f->t=start+254;
        }
        return f->t<=end;
    }
    if(x->scenario>=24&&x->scenario<35&&x->index<8){
        /* Exact V10 engine-off payloads and A3 placement. Model host
           delivery timestamps with millisecond rounding. Later groups
           synthetic; no claim that simulated A1/ACK is vehicle proof. */
        static const char *actual[]={
            "3CA1B3\n3CA82A001A610F016900\n3CA82B347A9F23140034\n3CA82C7A572500002500\n3CA81D00250000250000",
            "3CA1B4\n3CA82E001A6101016900\n3CA82F27460064450005\n3CA820096A31C80012FF\n3CA8116012FF6721FF00",
            "3CA1B5\n3CA822001A6104016900\n3CA8231B1F80160A0064\n3CA1A3\n3CA8244500080A102746\n3CA8150025000005096A",
            "3CA1B6\n3CA826001A6108016900\n3CA827347A57347A3234\n3CA8287A682500002500\n3CA81900250000250000",
            "3CA1B7\n3CA82A001A610B016900\n3CA82B12FF6212FF6817\n3CA82C650C2500002500\n3CA81D00250000250000",
            "3CA1B8\n3CA82E001A6116016900\n3CA82F64454964450017\n3CA82065182500002500\n3CA81100250000250000",
            "3CA1B9\n3CA822001A6118016900\n3CA82312FF6112FF6012\n3CA824FF681002FF101F\n3CA8151F250000250000",
            "3CA1BA\n3CA826001A6143053C64\n3CA827053C6671FF8071\n3CA828FF800169002746\n3CA8190007640005096A\n3CA1A3"};
        snprintf(out,cap,"%s",actual[x->index]);
        f->first=start+43;
        f->data_last=f->last=start+104;f->t=start+149;
        if(x->index==0||x->index==1||x->index==6)f->data_last=f->last=start+89;
        if(x->index==2){x->a3_pending=true;f->data_last=f->last=start+119;f->t=start+149;}
        if(x->index==5)f->t=start+164;
        if(x->scenario==27&&x->index==0){
            /* Actual V11 ACK-only reply; never guess a data ACK. */
            snprintf(out,cap,"3CA1B3");f->data_last=0;f->last=f->first;f->t=start+73;
            return f->t<=end;
        }
        if(x->index==7){
            x->a3_pending=true;f->data_last=start+89;f->last=start+119;
            f->t=start+(x->scenario==28?208:x->scenario==29?209:164);
            if(x->scenario==34){
                /* Actual V12 group67 bytes; observed prompt 178.596ms,
                   reported guard gap92ms including host processing. */
                snprintf(out,cap,"3CA1BA\n3CA826001A6143053C64\n3CA827053C6571FF8071\n3CA828FF800169002746\n3CA81900076400050968\n3CA1A3");
                f->last=start+134;f->t=start+181;
            }
            if(x->scenario==31){
                /* Complete transport but wrong measured-group layout;
                   it must not receive the extended timing allowance. */
                char *z=strstr(out,"053C64");
                if(!z){f->bad=true;return false;}z[1]='6';
            }
            if(x->scenario==33){
                snprintf(out,cap,"3CA1BA\n3CA61680037F2178\n3CA1A3");
            }
            if(x->scenario==26){
                char *tail=strstr(out,"\n3CA819");
                if(!tail){f->bad=true;return false;}*tail=0;
            }
            if(x->scenario==30){f->first=start+101;f->data_last=start+119;f->last=start+134;f->t=start+164;}
        }
        return f->t<=end;
    }
    unsigned fault=0;
    if(x->index==3){
        if(x->scenario==2)m[1]^=1;
        if(x->scenario==3)m[2]^=1;
        if(x->scenario==4)m[16]=1; /* unavailable fifth cell */
        if(x->scenario==5){fault=35;x->just_failed=true;}
        if(x->scenario==6){seq=(seq+1)&15;x->just_failed=true;}
        if(x->scenario==11)m[7]=255; /* clipped non-RPM value remains raw */
    }
    f->first=start+43;f->last=start+104;f->t=start+149;
    if(f->t>end)return false;
    make_batch(out,cap,m,sizeof m,0xb0u|((3+x->index)&15),seq,fault);
    return true;
}
static unsigned full_selftest(void){
    unsigned failures=0;
    for(unsigned scenario=0;scenario<49;scenario++){
        full_fake_t x={.base={.t=1000,.alive=true,.fault=scenario==8?5:0},.scenario=scenario,.idle=scenario==1||scenario==9||(scenario>=13&&scenario<24)||(scenario>=35&&scenario!=46)};
        vlinker_raw_io_t io={&x,ft,fa,full_fc,NULL,fq,frt};
        vlinker_follow_result_t r=scenario==12?vlinker_follow_run(&io,true):vlinker_follow_all_run(&io,x.idle);
        bool ok=!x.base.bad;
        if(scenario>=35){
            if(scenario==35||scenario==40||scenario==45||scenario==46||scenario==47){
                ok=ok&&r.status==VR_OK&&r.restored&&r.channel_closed&&r.identity_ok&&r.group15_ok&&
                    r.groups_ok==13&&x.requests==13&&x.group_acks==13&&x.base.setup==1&&x.base.close==1;
                for(unsigned i=0;i<13;i++)ok=ok&&r.groups[i].id==all_ids[i];
                if(scenario==46)ok=ok&&r.measurement_window_ms==40&&!x.long_sets&&!x.probes&&
                    !r.proactive_tests&&!r.proactive_replies&&r.channel_tests==3&&r.channel_test_replies==3;
                else ok=ok&&r.measurement_window_ms==60&&x.long_sets==1&&x.probes>1&&x.probes<=13&&
                    r.proactive_tests==x.probes&&r.proactive_replies==x.probe_ok&&x.probes==x.probe_ok&&
                    !r.late_ack&&r.groups[0].data[8]==7&&r.groups[5].data[2]==38;
            }else{
                ok=ok&&!r.group15_ok&&!r.groups_ok;
                if(scenario==36||scenario==41||scenario==48)
                    ok=ok&&r.status==VR_INVALID&&r.restored&&r.channel_closed&&x.requests==6&&x.group_acks==5&&
                        r.failed_group==22&&r.late_ack==(scenario==41||scenario==48?1u:0u);
                else if(scenario==44)ok=ok&&r.status==VR_STOP&&!r.restored&&!r.channel_closed&&
                    x.probes==1&&!x.requests&&!x.base.close;
                else if(scenario==42)ok=ok&&r.status==VR_INVALID&&r.restored&&r.channel_closed&&
                    !x.probes&&!x.requests&&r.failed_group==15&&r.measurement_window_ms==40;
                else ok=ok&&r.status==VR_INVALID&&r.restored&&r.channel_closed&&
                    x.probes==1&&!r.proactive_replies&&!x.requests&&r.failed_group==15;
                for(unsigned i=0;i<13;i++)ok=ok&&!r.groups[i].id;
            }
        }else if(scenario==0||scenario==1||scenario==11||scenario==13||scenario==14||scenario==15||scenario==23||scenario==24||scenario==25||scenario==28||scenario==34){
            ok=ok&&r.status==VR_OK&&r.restored&&r.channel_closed&&r.identity_ok&&r.group15_ok&&
                r.groups_ok==13&&x.requests==13&&x.group_acks==13&&x.base.setup==1&&x.base.close==1;
            for(unsigned i=0;i<13;i++)ok=ok&&r.groups[i].id==all_ids[i];
            if(scenario==0)for(unsigned i=0;i<13;i++)ok=ok&&!memcmp(r.groups[i].data,all_payloads[i],24);
            if(scenario==11)ok=ok&&r.groups[3].data[5]==255;
            if(scenario>=13&&scenario<24)ok=ok&&r.groups[0].data[8]==7&&r.groups[2].data[5]==142&&
                x.a3_replies==1&&r.channel_test_replies==1&&r.channel_tests==(scenario==14?2u:1u);
            ok=ok&&r.measurement_window_ms==40&&x.measurement_sets==1&&!r.late_ack;
            if(scenario>=24)ok=ok&&r.groups[7].data[2]==100&&r.groups[7].data[5]==(scenario==34?101u:102u)&&
                r.groups[7].data[8]==128&&x.a3_replies==2&&r.channel_test_replies==2&&r.channel_tests==2&&
                r.ack_gap_max_ms==(scenario==34?92u:scenario==28?119u:75u)&&r.extended_ack==1;
        }else if(scenario==12){
            ok=ok&&r.status==VR_OK&&r.restored&&r.channel_closed&&r.group15_ok&&r.groups_ok==0&&
                x.requests==1&&x.group_acks==1&&!memcmp(r.group15,all_payloads[0],24)&&
                x.measurement_sets==1&&r.measurement_window_ms==40&&!r.extended_ack;
        }else{
            ok=ok&&!r.group15_ok&&r.groups_ok==0;
            if(scenario>=2&&scenario<=6)ok=ok&&r.restored&&r.channel_closed&&r.status==VR_INVALID&&x.requests==4&&r.failed_group==8;
            if(scenario==7)ok=ok&&r.restored&&r.channel_closed&&r.status==VR_INVALID&&x.requests==13;
            if(scenario==8)ok=ok&&!r.restored&&!r.channel_closed&&r.status==VR_STOP&&x.requests==13;
            if(scenario==9||scenario==10)ok=ok&&!r.baseline&&!x.base.setup&&!x.requests;
            if(scenario>=16&&scenario<24)ok=ok&&r.restored&&r.channel_closed&&r.status==VR_INVALID&&x.requests==3&&
                r.failed_group==4&&x.a3_replies==(scenario==17?1u:0u)&&x.group_acks==(scenario==17?3u:2u);
            if(scenario>=24&&scenario!=27)ok=ok&&r.restored&&r.channel_closed&&r.status==VR_INVALID&&
                x.requests==8&&x.group_acks==7&&x.a3_replies==1&&r.failed_group==67&&r.measurement_window_ms==40&&
                r.late_ack==(scenario==29||scenario>=31?1u:0u)&&!r.extended_ack;
            if(scenario==27)ok=ok&&r.restored&&r.channel_closed&&r.status==VR_INVALID&&
                r.identity_ok&&x.requests==1&&!x.group_acks&&x.measurement_sets==1&&r.measurement_window_ms==40&&r.failed_group==15;
            for(unsigned i=0;i<13;i++)ok=ok&&r.groups[i].id==0;
        }
        if(!ok){printf("OCM_FULL_SELFTEST_FAIL scenario=%u status=%d count=%u requests=%u acks=%u bad=%d\n",scenario,r.status,r.groups_ok,x.requests,x.group_acks,x.base.bad);failures++;}
    }
    /* Preserve fuel only after clean close and stationary restoration. */
    full_fake_t x={.base={.t=1000,.alive=true},.scenario=36,.idle=true};
    vlinker_raw_io_t io={&x,ft,fa,full_fc,NULL,fq,frt};
    vlinker_extra_result_t extra;
    vlinker_follow_result_t r=vlinker_follow_fuel_first_run(&io,&extra,NULL);
    if(r.status!=VR_INVALID||!r.group15_ok||!r.post_parked||!r.restored||!r.clean_close||r.group15[8]!=7||!r.fuel_at_ms){
        printf("R08 fuel preservation failure status=%d fuel=%d code=%u parked=%d close=%d\n",r.status,r.group15_ok,r.group15[8],r.post_parked,r.clean_close);failures++;
    }
    x=(full_fake_t){.base={.t=1000,.alive=true},.scenario=44,.idle=true};
    r=vlinker_follow_fuel_first_run(&io,&extra,NULL);
    if(r.group15_ok||r.restored){puts("R08 unsafe fuel retention");failures++;}
    return failures;
}

unsigned vlinker_follow_selftest(void){
    unsigned failures=0;
    for(unsigned f=0;f<=76;f++){
        bool route=f>=5;
        follow_fake_t x={.t=1000,.fault=f,.alive=true};
        vlinker_raw_io_t io={&x,ft,fa,fc,NULL,f==29?NULL:fq,f==57?NULL:frt};
        vlinker_follow_result_t r=f>=67&&f!=75?vlinker_follow_idle_run(&io):vlinker_follow_run(&io,route);
        bool ok=!x.bad&&x.setup<=1&&x.params<=1&&x.close<=1;
        switch(f){
        case 0:ok=ok&&r.status==VR_OK&&r.restored&&r.normal_samples==3&&r.short_timeout_samples==3&&r.count_samples==3;break;
        case 1:ok=ok&&r.status==VR_OK&&r.restored&&r.normal_samples==3&&r.short_timeout_samples==3&&r.count_samples==0&&x.count==1;break;
        case 2:ok=ok&&r.status==VR_NO_DATA&&r.restored&&r.normal_samples==1&&r.short_timeout_samples==0&&x.count==0;break;
        case 3:ok=ok&&r.status==VR_INVALID&&r.restored&&r.count_samples==0&&x.count==1;break;
        case 4:ok=ok&&r.status==VR_STOP&&!r.restored&&x.count==1;break;
        case 5:ok=ok&&r.setup_reply&&r.parameters&&!r.channel_closed&&!r.restored&&x.close==1;break;
        case 6:case 7:case 8:case 9:case 18:case 19:case 20:case 21:case 22:case 28:
            ok=ok&&r.setup_attempted&&!r.setup_reply&&!r.channel_closed&&!r.restored&&x.params==0&&x.close==0;break;
        case 10:ok=ok&&r.refusal&&r.refusal_code==0xd7&&r.channel_closed&&r.restored&&!r.setup_reply&&x.close==0;break;
        case 11:case 12:
            ok=ok&&r.setup_reply&&!r.parameters&&r.channel_closed&&r.restored&&x.close==1&&r.status==VR_INVALID;break;
        case 13:ok=ok&&r.setup_attempted&&!r.restored&&x.close==0&&x.params==0;break;
        case 14:case 16:ok=ok&&!r.baseline&&!r.raw_control&&!r.setup_attempted&&!x.raw;break;
        case 15:ok=ok&&r.setup_reply&&r.parameters&&r.channel_closed&&!r.restored;break;
        case 17:ok=ok&&r.baseline&&!r.raw_control&&!r.setup_attempted&&r.restored;break;
        case 23:ok=ok&&r.status==VR_STOP&&!r.restored&&!x.setup;break;
        case 24:case 25:case 26:case 29:ok=ok&&r.status==VR_STOP&&r.restored&&!x.setup&&!x.params&&!x.close;break;
        case 27:ok=ok&&r.status==VR_OK&&r.restored&&r.parameters&&r.channel_closed&&r.tester_tx==0x3cd&&r.group15_ok;break;
        case 30:case 32:
            ok=ok&&r.status==VR_OK&&r.restored&&r.group15_ok&&x.acks==3&&x.group==1&&r.setup_replies==(f==30?11u:1u);break;
        case 31:case 44:case 45:
            ok=ok&&r.setup_attempted&&!r.setup_reply&&!r.restored&&!x.ident&&!x.group&&!x.close;break;
        case 33:case 34:case 40:case 41:
            ok=ok&&r.status==VR_INVALID&&r.restored&&!r.identity_ok&&!x.group&&!r.group15_ok&&x.close==1;break;
        case 35:case 36:case 38:case 39:case 42:case 47:
            ok=ok&&r.status==VR_INVALID&&r.restored&&r.identity_ok&&!r.group15_ok&&x.group==1&&x.close==1;break;
        case 37:
            ok=ok&&r.status==VR_STOP&&!r.restored&&!r.group15_ok&&x.ident==1&&!x.group&&!x.close;break;
        case 43:
            ok=ok&&r.status==VR_INVALID&&r.restored&&!x.ident&&!x.group&&!r.group15_ok&&x.close==1;break;
        case 46:
            ok=ok&&r.status==VR_STOP&&!r.restored&&!r.group15_ok&&x.group==1&&x.acks==3&&x.close==1;break;
        case 48: /* exact V5-style ACK-only response */
        case 49:case 51:case 53:case 55:case 56:
            ok=ok&&r.status==VR_INVALID&&r.restored&&!r.session_ok&&!x.ident&&!x.group&&x.close==1;break;
        case 50:case 52:
            ok=ok&&r.status==VR_OK&&r.restored&&r.session_ok&&r.identity_ok&&r.group15_ok&&x.acks==(f==52?4u:3u);break;
        case 54:
            ok=ok&&r.status==VR_INVALID&&r.restored&&r.session_ok&&r.identity_ack&&!r.identity_ok&&!x.group&&x.close==1;break;
        case 57:
            ok=ok&&r.status==VR_INVALID&&r.restored&&!x.session&&!x.ident&&!x.group&&x.close==1;break;
        case 58:case 66:
            ok=ok&&r.status==VR_OK&&r.restored&&r.session_ok&&r.identity_ok&&r.group15_ok&&x.ident==1&&x.group==1&&x.acks==(f==66?5u:4u)&&x.close==1;break;
        case 59:
            ok=ok&&r.status==VR_INVALID&&r.restored&&r.identity_ack&&!r.identity_ok&&r.nrc==0x78&&x.ident==1&&!x.group&&x.acks==2&&x.close==1;break;
        case 60:case 61:case 62:case 63:case 64:
            ok=ok&&r.status==VR_INVALID&&r.restored&&r.identity_ack&&!r.identity_ok&&!x.group&&x.acks==1&&x.close==1;break;
        case 65:
            ok=ok&&r.status==VR_INVALID&&r.restored&&r.identity_ack&&!r.identity_ok&&r.nrc==0x78&&!x.group&&x.acks==1&&x.close==1;break;
        case 67:
            ok=ok&&r.status==VR_OK&&r.restored&&r.group15_ok&&r.group15[2]==38&&r.group15[8]==8&&x.group==1&&x.close==1;break;
        case 68:case 69:case 70:case 75:
            ok=ok&&r.status==VR_STOP&&!r.baseline&&!x.setup&&!x.raw&&!x.group;break;
        case 71:case 72:case 73:case 74:case 76:
            ok=ok&&r.status==VR_INVALID&&r.restored&&!r.group15_ok&&x.group==1&&x.close==1;break;
        }
        if(x.setup)ok=ok&&r.quiet_ms>=15000;
        if(!r.group15_ok){for(unsigned i=0;i<sizeof r.group15;i++)ok=ok&&!r.group15[i];}
        if(!ok){printf("OCM_FOLLOW_SELFTEST_FAIL case=%u route=%d status=%d restored=%d setup=%u params=%u close=%u bad=%d\n",
            f,route,r.status,r.restored,x.setup,x.params,x.close,x.bad);failures++;}
    }
    /* Full positive route, including negotiated parameters and reported 7/6/1 byte replies. */
    follow_fake_t x={.t=1000,.alive=true};
    vlinker_raw_io_t io={&x,ft,fa,fc,NULL,fq,frt};
    vlinker_follow_result_t r=vlinker_follow_run(&io,true);
    if(x.bad||r.status!=VR_OK||!r.restored||!r.setup_reply||!r.parameters||!r.channel_closed||
       r.quiet_ms!=15000||r.tester_tx!=0x3cc||r.peer_t1_us!=100000||r.peer_t3_us!=5000||r.block_size!=15||
       x.setup!=1||x.params!=1||x.close!=1||!r.identity_ok||!r.group15_ok||x.ident!=1||x.group!=1||x.acks!=3){
        puts("OCM_FOLLOW_SELFTEST_FAIL positive route");failures++;
    }
    return failures+full_selftest();
}

#ifdef VLINKER_RAW_TEST_MAIN
int main(void){unsigned f=vlinker_raw_selftest()+vlinker_follow_selftest();printf("RAW_S3_SIM cases=139 failures=%u\n",f);return f?1:0;}
#endif
