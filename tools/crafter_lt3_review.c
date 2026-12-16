/* Offline candidate discovery for LT3: never opens a device or CAN socket.
 * W906 reference routes from mcgyver78/WiCAN_W906/W906.en.md (2016).
 * No live route or selector is approved for the 2008 Crafter by this tool. */
#include "vag_diag_core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>

typedef struct { unsigned tx, rx; const char *label; } route_t;
static const route_t routes[] = {
    {0x4e0,0x5ff,"ignition"},{0x7e0,0x7e8,"engine_reference"},
    {0x7e1,0x7e9,"transmission"},{0x788,0x789,"selector"},
    {0x784,0x785,"stability"},{0x662,0x4e2,"body_electronics"},
    {0x778,0x779,"fuel_pump"},{0x730,0x4f0,"trailer"},
    {0x792,0x793,"steering_column"},{0x667,0x4e7,"roof_console"},
    {0x6a5,0x4e5,"upper_panel"},{0x65e,0x48b,"collision_assist"},
    {0x5d6,0x4f6,"radio"},{0x633,0x4c6,"navigation"},
    {0x796,0x797,"instruments"},{0x791,0x4f1,"climate"},
    {0x6bc,0x4fc,"restraint"},{0x6c8,0x4e8,"driver_door"}
};
#define COUNT (sizeof routes / sizeof routes[0])
typedef struct {
    bool active, assembling;
    uint64_t start;
    vag_read_spec_t spec;
    vag_rx_t rx;
} pending_t;

static int hx(char c) {
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    if(c>='A'&&c<='F')return c-'A'+10;
    return -1;
}
static bool number(const char *p,size_t n,unsigned *out) {
    unsigned v=0;
    for(size_t i=0;i<n;i++){int b=hx(p[i]);if(b<0)return false;v=(v<<4)|(unsigned)b;}
    *out=v;return true;
}
static bool route_id(const char *p,unsigned *v) {
    return strlen(p)==3 && number(p,3,v) && *v<=0x7ff;
}
static int frame(const char *line,const char *selected,uint64_t *ms,vag_can_frame_t *f) {
    char t[64],iface[64],b[128],extra;
    if(sscanf(line,"%63s %63s %127s %c",t,iface,b,&extra)!=3)return -1;
    if(strcmp(iface,selected))return 0;
    char *end;
    if(t[0]!='(')return -1;
    double x=strtod(t+1,&end);
    if(end==t+1||strcmp(end,")")||!isfinite(x)||x<0||x>9007199254740.0)return -1;
    *ms=(uint64_t)(x*1000.0+0.5);
    char *h=strchr(b,'#');
    if(!h)return -1;
    if(h-b==8||h[1]=='#'||h[1]=='R'||h[1]=='r')return 0;
    unsigned id;
    if(h-b!=3||!number(b,3,&id)||id>0x7ff)return -1;
    size_t n=strlen(h+1);
    if(!n||n>16||n%2)return -1;
    *f=(vag_can_frame_t){.can_id=id,.len=(uint8_t)(n/2)};
    for(size_t i=0;i<n/2;i++){unsigned v;if(!number(h+1+i*2,2,&v))return -1;f->bytes[i]=(uint8_t)v;}
    return 1;
}
static void print_result(const route_t *r,const pending_t *p,uint64_t now,const uint8_t *data,size_t n) {
    printf("{\"time_ms\":%llu,\"request_id\":\"%03X\",\"response_id\":\"%03X\","
           "\"reference_module\":\"%s\",\"service\":\"%02X\",\"selector\":\"%04X\","
           "\"candidate\":true,\"vehicle_verified\":false,\"data_hex\":\"",
           (unsigned long long)now,r->tx,r->rx,r->label,p->spec.service,p->spec.selector);
    for(size_t i=0;i<n;i++)printf("%02X",data[i]);
    puts("\"}");
}
int main(int argc,char **argv) {
    if(argc==2 && !strcmp(argv[1],"--list")){
        for(size_t i=0;i<COUNT;i++)printf("%03X %03X %s W906_2016_reference_only\n",routes[i].tx,routes[i].rx,routes[i].label);
        puts("PTS906 B2 parking_assist physical_route_unknown");
        return 0;
    }
    if(argc!=2 && argc!=4){fprintf(stderr,"Usage: %s interface [captured-PTS-request-id captured-PTS-response-id]\n",argv[0]);return 2;}
    route_t manual={0,0,"PTS906_manual_candidate"};
    if(argc==4){
        if(!route_id(argv[2],&manual.tx)||!route_id(argv[3],&manual.rx)||manual.tx==manual.rx)return 2;
        for(size_t i=0;i<COUNT;i++)if(manual.tx==routes[i].tx||manual.tx==routes[i].rx||manual.rx==routes[i].tx||manual.rx==routes[i].rx){fprintf(stderr,"ambiguous reference route\n");return 2;}
    }
    pending_t p[COUNT+1]={0};
    uint64_t last=0; bool seen=false; char line[512]; size_t results=0,bad=0;
    while(fgets(line,sizeof line,stdin)){
        if(!strchr(line,'\n')&&!feof(stdin)){int c;while((c=getchar())!=EOF&&c!='\n'){}bad++;memset(p,0,sizeof p);continue;}
        vag_can_frame_t f;uint64_t now=0;
        int rc=frame(line,argv[1],&now,&f);
        if(rc<0){bad++;memset(p,0,sizeof p);continue;}
        if(!rc)continue;
        if(seen&&now<last){bad++;memset(p,0,sizeof p);continue;}
        seen=true;last=now;
        for(size_t i=0;i<COUNT+(argc==4);i++){
            const route_t *r=i<COUNT?&routes[i]:&manual;
            pending_t *s=&p[i];
            if(s->active&&now-s->start>=2000)s->active=false;
            if(f.can_id==r->tx){
                if((f.bytes[0]>>4)==3)continue; /* captured flow control, not a new request */
                s->active=false;s->assembling=false;
                /* ReadData only, complete short request, no writes or extended sessions. */
                if(f.len>=3&&f.bytes[0]==2&&f.bytes[1]==0x21)
                    s->spec=(vag_read_spec_t){0x21,f.bytes[2],1,VAG_MESSAGE_MAX-2};
                else if(f.len>=4&&f.bytes[0]==3&&f.bytes[1]==0x22)
                    s->spec=(vag_read_spec_t){0x22,(uint16_t)((f.bytes[2]<<8)|f.bytes[3]),1,VAG_MESSAGE_MAX-3};
                else continue;
                s->active=true;s->start=now;
            }else if(f.can_id==r->rx&&s->active){
                if((f.bytes[0]>>4)==3)continue;
                if(!s->assembling){
                    if(!vag_rx_begin(&s->rx,VAG_ISOTP,r->rx,false,1,1,now,2000,1000)){s->active=false;continue;}
                    s->assembling=true;
                }
                vag_rx_result_t v=vag_rx_feed(&s->rx,&f,1,now);
                if(v==VAG_RX_INVALID){s->active=false;continue;}
                if(v!=VAG_RX_COMPLETE)continue;
                const uint8_t *msg,*data;size_t n,dn;uint8_t nrc=0;
                if(!vag_rx_payload(&s->rx,&msg,&n)){s->active=false;continue;}
                vag_read_result_t res=vag_read_reply(&s->spec,msg,n,&data,&dn,&nrc);
                s->assembling=false;
                if(res==VAG_READ_PENDING)continue;
                s->active=false;
                if(res!=VAG_READ_POSITIVE)continue;
                print_result(r,s,now,data,dn);results++;
            }
        }
    }
    fprintf(stderr,"candidate_pairs=%zu malformed=%zu; offline only\n",results,bad);
    return bad?2:0;
}
