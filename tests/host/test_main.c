/* Host unit tests for the pure-C modules: formula evaluator, custom PID loader, DTC decoding, fault engine.
 * Build and run:  make -C tests/host   (needs clang or gcc). */
#include "ecu_select.h"
#include "elm_reply.h"
#include "legacy_identity_file.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include "custom_pids.h"
#include "fault_engine.h"
#include "pattern.h"
#include "events.h"
#include <stdarg.h>

/* Host replacement for the firmware event log (main/events.c needs FreeRTOS), so custom_pids.c links. */
void sys_event(event_level_t level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "event[%d]: ", (int)level);
    vfprintf(stderr, fmt, ap);
    fputc(10, stderr);
    va_end(ap);
}

static int fails, checks;
#include "adapter_match.h"
#include "obd_fresh.h"
#include "econ.h"
#include "crafter_can.h"
#include "harden.h"
#include "power_state.h"
#define CHECK(cond) do { checks++; if (!(cond)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define NEAR(a, b) (fabsf((a) - (b)) < 1e-3f)

static void test_formula(void)
{
    const uint8_t b[4] = {0x1A, 0xF8, 0x80, 0x05};
    float v;
    CHECK(custom_pid_eval("((A*256)+B)/4", b, 4, &v) && NEAR(v, 1726.0f));
    CHECK(custom_pid_eval("A-40", b, 4, &v) && NEAR(v, -14.0f));
    CHECK(custom_pid_eval("(C-128)*100/128", b, 4, &v) && NEAR(v, 0.0f));
    CHECK(custom_pid_eval("{D:0}", b, 4, &v) && NEAR(v, 1.0f));
    CHECK(custom_pid_eval("{D:1}", b, 4, &v) && NEAR(v, 0.0f));
    CHECK(custom_pid_eval("-A + 2*B", b, 4, &v) && NEAR(v, -26.0f + 496.0f));
    CHECK(custom_pid_eval("A/0", b, 4, &v) && NEAR(v, 0.0f));          /* legacy display behavior */
    CHECK(custom_pid_eval_strict("((A*256)+B)/4", b, 4, &v) && NEAR(v, 1726.0f));
    CHECK(!custom_pid_eval_strict("A/0", b, 4, &v));
    CHECK(!custom_pid_eval_strict("A/(B-B)", b, 4, &v));
    CHECK(!custom_pid_eval_strict("1e100", b, 4, &v));
    CHECK(!custom_pid_eval_strict("{A:-1}", b, 4, &v));
    CHECK(!custom_pid_eval_strict("{A:8}", b, 4, &v));
    CHECK(!custom_pid_eval_strict("{A:}", b, 4, &v));
    CHECK(!custom_pid_eval_strict("E", b, 4, &v));
    CHECK(!custom_pid_eval("E", b, 4, &v));                               /* missing byte */
    CHECK(!custom_pid_eval("A+", b, 4, &v));                              /* syntax error */
    CHECK(custom_pid_eval("AA", b, 4, &v) == false);                      /* index 26 out of range */
}

static void test_custom_csv(void)
{
    const char *path = "/tmp/carmind_test_pids.csv";
    FILE *f = fopen(path, "w");
    fputs("ModePID,Description,Min,Max,Units,Formula,Header\n"
          "0133,Baro,0,255,kPa,A,0\n"
          "# comment\n"
          "222813,Tyre FL,0,5,bar,(A*256+B)/1000,7E0\n"
          "bad\n", f);
    fclose(f);
    custom_pid_t out[8];
    size_t n = custom_pids_load(path, out, 8);
    CHECK(n == 2);
    CHECK(strcmp(out[0].cmd, "0133") == 0 && strcmp(out[0].prefix, "4133") == 0 && out[0].header[0] == 0);
    CHECK(strcmp(out[1].cmd, "222813") == 0 && strcmp(out[1].prefix, "622813") == 0 && strcmp(out[1].header, "7E0") == 0);
    CHECK(strcmp(out[1].name, "Tyre FL") == 0 && strcmp(out[1].unit, "bar") == 0);
    CHECK(out[0].diesel_cylinders == 0 && out[1].diesel_cylinders == 0);
    CHECK(custom_pid_injection_index(out, n) == -1);

    /* Synthetic IDs and scaling: parser tests, not vehicle definitions. */
    f = fopen(path, "w");
    fputs("ModePID,Description,Min,Max,Units,Formula,Header,DieselCylinders\n"
          "0133,Baro,0,255,kPa,A\n"
          "221234,Quantity,0,100,mg/cyc,(A*256+B)/10,7E0,5\n"
          "221235,BadUnit,0,100,mg/s,A,7E0,5\n"
          "221236,BadCount,0,100,mg/cyc,A,7E0,0\n"
          "221237,BadCount,0,100,mg/cyc,A,7E0,17\n"
          "221238,BadCount,0,100,mg/cyc,A,7E0,5x\n"
          "0902,BadMode,0,100,mg/cyc,A,7E0,5\n"
          "2E1234,Write,0,100,mg/cyc,A,7E0,5\n"
          "221239,Extra,0,100,mg/cyc,A,7E0,5,4,0\n"
          "0105,Coolant,0,100,degC,A-40,0,\n", f);
    fclose(f);
    n = custom_pids_load(path, out, 8);
    CHECK(n == 3 && out[0].diesel_cylinders == 0 && out[1].diesel_cylinders == 5 && out[2].diesel_cylinders == 0);
    CHECK(custom_pid_injection_index(out, n) == 1);
    CHECK(!strcmp(out[1].unit, "mg/cyc") && !strcmp(out[1].header, "7E0"));
    out[2].diesel_cylinders = 4;
    CHECK(custom_pid_injection_index(out, n) == -1);
    f = fopen(path, "w");
    fputs("ModePID,Description,Min,Max,Units,Formula,Header,DieselCylinders,ReplyBytes\n"
          "2144,Ash,0,255,g,F,7E0,,26\n"
          "2144,TooShort,0,255,g,F,7E0,,2\n"
          "2144,TooLong,0,255,g,F,7E0,,67\n"
          "2144,Invalid,0,255,g,F,7E0,,26x\n"
          "2144,Functional,0,255,g,F,7DF,,26\n"
          "2144,NoHeader,0,255,g,F,0,,26\n"
          "2144,InvalidHeader,0,255,g,F,800,,26\n"
          "2144,Extra,0,255,g,F,7E0,,26,0\n"
          "0133,Legacy,0,255,kPa,A,0\n", f);
    fclose(f);
    n = custom_pids_load(path, out, 8);
    CHECK(n == 2);
    CHECK(out[0].reply_bytes == 26 && out[0].diesel_cylinders == 0);
    CHECK(out[1].reply_bytes == 0 && out[1].diesel_cylinders == 0);
    unlink(path);
    unlink("/tmp/carmind_test_pids.example.csv");
}

static void test_vehicle_info(void)
{
    uint8_t out[68];
    memset(out,0xa5,sizeof out);
    const char *vin="4902015756575A5A5A30305A3030303030303031";
    CHECK(elm_vehicle_info(vin,2,17,out,sizeof out,1)==1);
    CHECK(!memcmp(out,"WVWZZZ00Z00000001",17)&&out[17]==0xa5);
    const char *cal="49040243414C5F544553545F4130303030303143414C5F544553545F42303030303032";
    CHECK(elm_vehicle_info(cal,4,16,out,sizeof out,4)==2);
    CHECK(!memcmp(out,"CAL_TEST_A000001CAL_TEST_B000002",32));
    const char *cvn="490602123456789ABCDEF0";
    CHECK(elm_vehicle_info(cvn,6,4,out,sizeof out,4)==2);
    CHECK(!memcmp(out,(uint8_t[]){0x12,0x34,0x56,0x78,0x9a,0xbc,0xde,0xf0},8));
    CHECK(elm_vehicle_info("00B\n0:490602123456\n1:789ABCDEF0",6,4,out,sizeof out,4)==2);
    uint8_t old[68];memcpy(old,out,sizeof old);
    const char *bad[]={"490600","49060512345678","4906011234","49060212345678","490601123456789A",
        "49040112345678","49060112345678\n49060112345678","7F0912","NO DATA","490602123456789ABCDE",
        "00B\n0:490602123456\n2:789ABCDEF0"};
    for(size_t j=0;j<sizeof bad/sizeof bad[0];j++){
        CHECK(elm_vehicle_info(bad[j],6,4,out,sizeof out,4)<0);
        CHECK(!memcmp(out,old,sizeof out));
    }
    CHECK(elm_vehicle_info(cvn,6,4,out,7,4)<0);
    CHECK(elm_vehicle_info(cvn,6,4,out,sizeof out,1)<0);
    CHECK(elm_vehicle_info(cvn,6,5,out,sizeof out,4)<0);
    CHECK(elm_vehicle_info(vin,2,17,out,sizeof out,2)<0);
}

/* Simulated Mode 09 adapter, including filter setup/restoration on
   every request. Assert the exact queries: an unsupported CVN is never sent. */
typedef struct {const char *cmd,*reply;int rc;} identity_tx_t;
static const identity_tx_t *identity_plan;
static size_t identity_n,identity_at;
static int identity_stop,identity_link_stop=-1;
static int identity_tx(const char *cmd,char *reply,size_t cap,uint32_t timeout)
{
    (void)timeout;
    if(identity_at>=identity_n){CHECK(false);return -1;}
    const identity_tx_t *step=&identity_plan[identity_at++];
    if(strcmp(cmd,step->cmd)){CHECK(false);return -1;}
    if(step->reply)snprintf(reply,cap,"%s",step->reply);
    return step->rc;
}
static bool identity_same_link(void){return identity_link_stop<0||(int)identity_at<identity_link_stop;}
static bool identity_active(void){return identity_same_link()&&(identity_stop<0||(int)identity_at<identity_stop);}
#define ID_STEP(cmd,data) {"ATCRA7E8","OK",2},{cmd,data,1},{"ATCRA","OK",2}
#define TEST_VIN "4902015756575A5A5A30305A3030303030303031"
#define TEST_CAL "49040143414C5F544553545F41303030303031"
#define TEST_CVN "49060112345678"
static void check_identity(const identity_tx_t *plan,size_t n,int stop,const char *vin,
    elm_identity_result_t expected,elm_vehicle_identity_t *out)
{
    identity_plan=plan;identity_n=n;identity_at=0;identity_stop=stop;
    CHECK(elm_read_vehicle_identity(identity_tx,identity_active,identity_same_link,"7E8",vin,100,out)==expected);
    CHECK(identity_at==n);
}
#define PLAN(p) p,sizeof(p)/sizeof(p[0])
static bool legacy_test_write(const char *path,const char *text,size_t len)
{
    FILE *f=fopen(path,"wb");
    if(!f)return false;
    bool ok=fwrite(text,1,len,f)==len;
    return fclose(f)==0&&ok;
}
static bool legacy_test_read(const char *path,const char *text,size_t len)
{
    char record[ELM_LEGACY_PIN_MAX];
    FILE *f=fopen(path,"rb");
    if(!f)return false;
    size_t n=fread(record,1,sizeof record,f);
    bool ok=n==len&&feof(f)&&!ferror(f)&&!memcmp(record,text,len);
    return fclose(f)==0&&ok;
}
static void test_legacy_identity_capture(void)
{
    elm_vehicle_identity_t id;
    static const identity_tx_t ba[]={ID_STEP("0900","49000150000000"),
        ID_STEP("0902",TEST_VIN),ID_STEP("0904",TEST_CAL)};
    check_identity(PLAN(ba),-1,"",ELM_IDENT_CVN_UNSUPPORTED,&id);
    const char pin[]="OCM-LEGACY-1 6 7E0 WVWZZZ00Z00000001 43414C5F544553545F41303030303031";
    char formatted[ELM_LEGACY_PIN_MAX];
    CHECK(elm_legacy_identity_format(&id,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",formatted,sizeof formatted)==strlen(pin));
    CHECK(!strcmp(formatted,pin));
    CHECK(elm_legacy_identity_format(&id,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",formatted,strlen(pin))<0);
    CHECK(elm_legacy_identity_format(&id,ELM_IDENT_CVN_UNAVAILABLE,'6',"7E0",formatted,sizeof formatted)<0);
    char dir[]="/tmp/ocm-legacy-id-XXXXXX";
    if(!mkdtemp(dir)){CHECK(false);return;}
    char active[128],marker[128],candidate[128];
    snprintf(active,sizeof active,"%s/diesel_legacy_id.txt",dir);
    snprintf(marker,sizeof marker,"%s/diesel_legacy_capture.txt",dir);
    snprintf(candidate,sizeof candidate,"%s/diesel_legacy_candidate.txt",dir);
#define CAPTURE() legacy_identity_file(dir,&id,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0")
    CHECK(CAPTURE()==LEGACY_ID_NO_MATCH);
    CHECK(access(active,F_OK)!=0&&access(candidate,F_OK)!=0);
    CHECK(legacy_test_write(marker,"wrong",5));
    CHECK(CAPTURE()==LEGACY_ID_NO_MATCH&&access(candidate,F_OK)!=0);
    static const char consent[]="OCM-LEGACY-CAPTURE-1\r\n";
    CHECK(legacy_test_write(marker,consent,sizeof consent-1));
    CHECK(legacy_identity_file(dir,&id,ELM_IDENT_CVN_UNAVAILABLE,'6',"7E0")==LEGACY_ID_NO_MATCH);
    CHECK(access(candidate,F_OK)!=0);
    CHECK(CAPTURE()==LEGACY_ID_CANDIDATE_WRITTEN);
    snprintf(formatted,sizeof formatted,"%s\n",pin);
    CHECK(legacy_test_read(candidate,formatted,strlen(formatted)));
    CHECK(access(active,F_OK)!=0);
    CHECK(CAPTURE()==LEGACY_ID_CANDIDATE_PRESENT);
    elm_vehicle_identity_t other=id;other.vin[16]='2';
    CHECK(legacy_identity_file(dir,&other,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0")==LEGACY_ID_CANDIDATE_PRESENT);
    CHECK(legacy_test_read(candidate,formatted,strlen(formatted)));
    /* Only the separately named, explicitly approved record activates. */
    CHECK(legacy_test_write(active,formatted,strlen(formatted)));
    CHECK(CAPTURE()==LEGACY_ID_MATCH);
    CHECK(legacy_identity_file(dir,&other,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0")==LEGACY_ID_NO_MATCH);
    CHECK(legacy_test_read(active,formatted,strlen(formatted)));
    CHECK(legacy_test_write(active,"truncated",9));
    CHECK(CAPTURE()==LEGACY_ID_NO_MATCH);
    CHECK(legacy_test_read(active,"truncated",9));
    CHECK(unlink(active)==0&&unlink(candidate)==0);
    CHECK(legacy_test_write(candidate,"torn",4));
    CHECK(CAPTURE()==LEGACY_ID_CANDIDATE_PRESENT);
    CHECK(legacy_test_read(candidate,"torn",4)&&access(active,F_OK)!=0);
    CHECK(unlink(candidate)==0&&unlink(marker)==0);
    CHECK(CAPTURE()==LEGACY_ID_NO_MATCH);
    CHECK(rmdir(dir)==0);
#undef CAPTURE
}
static void test_identity_scan(void)
{
    elm_vehicle_identity_t out;
    static const identity_tx_t ba[]={ID_STEP("0900","49000150000000"),
        ID_STEP("0902",TEST_VIN),ID_STEP("0904",TEST_CAL)};
    check_identity(PLAN(ba),-1,"",ELM_IDENT_CVN_UNSUPPORTED,&out);
    CHECK(out.bitmap_known&&out.bitmap[0]==0x50&&out.vin_read&&out.calid_count==1&&!out.cvn_count);
    CHECK(!strcmp(elm_identity_result_name(ELM_IDENT_CVN_UNSUPPORTED),"cvn_not_supported"));
    /* Synthetic local pin: never invent a CVN or accept a partial/wrong ID. */
    const char pin[]="OCM-LEGACY-1 6 7E0 WVWZZZ00Z00000001 43414C5F544553545F41303030303031";
#define MATCH(id,r,p,h,t,n) elm_legacy_identity_matches(id,r,p,h,t,n)
    CHECK(MATCH(&out,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,strlen(pin)));
    CHECK(!elm_identity_verified(&out,ELM_IDENT_CVN_UNSUPPORTED));
    CHECK(!MATCH(&out,ELM_IDENT_CVN_UNAVAILABLE,'6',"7E0",pin,strlen(pin)));
    CHECK(!MATCH(&out,ELM_IDENT_LINK_CHANGED,'6',"7E0",pin,strlen(pin)));
    CHECK(!MATCH(&out,ELM_IDENT_VIN_CONFLICT,'6',"7E0",pin,strlen(pin)));
    CHECK(!MATCH(&out,ELM_IDENT_COMPLETE,'6',"7E0",pin,strlen(pin)));
    CHECK(!MATCH(&out,ELM_IDENT_CVN_UNSUPPORTED,'8',"7E0",pin,strlen(pin)));
    CHECK(!MATCH(&out,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E1",pin,strlen(pin)));
    CHECK(!MATCH(&out,ELM_IDENT_CVN_UNSUPPORTED,'6',"7DF",pin,strlen(pin)));
    CHECK(!MATCH(&out,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,strlen(pin)-1));
    CHECK(!MATCH(&out,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,sizeof pin)); /* embedded NUL */
    CHECK(!MATCH(&out,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",NULL,0));
    CHECK(!MATCH(NULL,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,strlen(pin)));
    char line[180];snprintf(line,sizeof line,"%s\r\n",pin);
    CHECK(MATCH(&out,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",line,strlen(line)));
    snprintf(line,sizeof line,"%s\n\n",pin);
    CHECK(!MATCH(&out,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",line,strlen(line)));
    elm_vehicle_identity_t bad=out;
    bad.vin[16]='2';
    CHECK(!MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,strlen(pin)));
    bad=out;bad.calids[5]='X';
    CHECK(!MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,strlen(pin)));
    bad=out;bad.vin_read=false;
    CHECK(!MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,strlen(pin)));
    bad=out;bad.bitmap_known=false;
    CHECK(!MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,strlen(pin)));
    bad=out;bad.bitmap[0]|=0x04;
    CHECK(!MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,strlen(pin)));
    bad=out;bad.cvn_count=1;
    CHECK(!MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,strlen(pin)));
    bad=out;bad.calid_count=2;memcpy(bad.calids+16,bad.calids,16);
    CHECK(!MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",pin,strlen(pin)));
    snprintf(line,sizeof line,"%s%s",pin,"43414C5F544553545F41303030303031");
    CHECK(MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",line,strlen(line)));
    bad.calid_count=4;memcpy(bad.calids+32,bad.calids,32);
    snprintf(line,sizeof line,"%s%s%s%s",pin,"43414C5F544553545F41303030303031",
        "43414C5F544553545F41303030303031","43414C5F544553545F41303030303031");
    CHECK(MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",line,strlen(line)));
    bad.calid_count=5;
    CHECK(!MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",line,strlen(line)));
    bad=out;memset(bad.calids,'0',16);
    snprintf(line,sizeof line,"OCM-LEGACY-1 6 7E0 WVWZZZ00Z00000001 30303030303030303030303030303030");
    CHECK(!MATCH(&bad,ELM_IDENT_CVN_UNSUPPORTED,'6',"7E0",line,strlen(line)));
#undef MATCH

    static const identity_tx_t full[]={ID_STEP("0900","49000154000000"),
        ID_STEP("0902",TEST_VIN),ID_STEP("0904",TEST_CAL),ID_STEP("0906",TEST_CVN)};
    check_identity(PLAN(full),-1,"WVWZZZ00Z00000001",ELM_IDENT_COMPLETE,&out);
    CHECK(out.bitmap_known&&out.vin_read&&out.calid_count==1&&out.cvn_count==1);
    CHECK(!memcmp(out.cvns,"\x12\x34\x56\x78",4));
    CHECK(elm_identity_verified(&out,ELM_IDENT_COMPLETE));
    bad=out;memset(bad.cvns,0,4);CHECK(!elm_identity_verified(&bad,ELM_IDENT_COMPLETE));
    bad=out;memset(bad.cvns,255,4);CHECK(!elm_identity_verified(&bad,ELM_IDENT_COMPLETE));
    bad=out;bad.calid_count=2;CHECK(!elm_identity_verified(&bad,ELM_IDENT_COMPLETE));
    bad=out;bad.vin[0]='I';CHECK(!elm_identity_verified(&bad,ELM_IDENT_COMPLETE));
    bad=out;bad.calids[0]=0;CHECK(!elm_identity_verified(&bad,ELM_IDENT_COMPLETE));

    static const identity_tx_t no_bitmap[]={ID_STEP("0900","NO DATA"),
        ID_STEP("0902",TEST_VIN),ID_STEP("0904",TEST_CAL),ID_STEP("0906",TEST_CVN)};
    check_identity(PLAN(no_bitmap),-1,"",ELM_IDENT_COMPLETE,&out);
    CHECK(!out.bitmap_known&&out.cvn_count==1);
    static const identity_tx_t missing_vin[]={ID_STEP("0900","49000114000000")};
    check_identity(PLAN(missing_vin),-1,"",ELM_IDENT_VIN_UNSUPPORTED,&out);
    static const identity_tx_t missing_cal[]={ID_STEP("0900","49000144000000")};
    check_identity(PLAN(missing_cal),-1,"",ELM_IDENT_CALID_UNSUPPORTED,&out);
    static const identity_tx_t bad_mask[]={ID_STEP("0900","49000254000000")};
    check_identity(PLAN(bad_mask),-1,"",ELM_IDENT_BITMAP_INVALID,&out);
    static const identity_tx_t multiple[]={ID_STEP("0900","49000154000000\n49000150000000")};
    check_identity(PLAN(multiple),-1,"",ELM_IDENT_BITMAP_INVALID,&out);
    static const identity_tx_t no_prompt[]={{"ATCRA7E8","OK",2},{"0900","NO DATA",-1},{"ATCRA","OK",2}};
    check_identity(PLAN(no_prompt),-1,"",ELM_IDENT_BITMAP_INVALID,&out);
    static const identity_tx_t conflict[]={ID_STEP("0900","49000154000000"),ID_STEP("0902",TEST_VIN)};
    check_identity(PLAN(conflict),-1,"WVWZZZ00Z00000002",ELM_IDENT_VIN_CONFLICT,&out);
    static const identity_tx_t no_vin[]={ID_STEP("0900","49000154000000"),ID_STEP("0902","NO DATA")};
    check_identity(PLAN(no_vin),-1,"",ELM_IDENT_VIN_UNAVAILABLE,&out);
    static const identity_tx_t no_cal[]={ID_STEP("0900","49000154000000"),ID_STEP("0902",TEST_VIN),ID_STEP("0904","490401FF")};
    check_identity(PLAN(no_cal),-1,"",ELM_IDENT_CALID_UNAVAILABLE,&out);
    static const identity_tx_t no_cvn[]={ID_STEP("0900","49000154000000"),ID_STEP("0902",TEST_VIN),ID_STEP("0904",TEST_CAL),ID_STEP("0906","NO DATA")};
    check_identity(PLAN(no_cvn),-1,"",ELM_IDENT_CVN_UNAVAILABLE,&out);
    static const identity_tx_t mismatched[]={ID_STEP("0900","49000154000000"),ID_STEP("0902",TEST_VIN),ID_STEP("0904",TEST_CAL),ID_STEP("0906","490602123456789ABCDEF0")};
    check_identity(PLAN(mismatched),-1,"",ELM_IDENT_COUNT_MISMATCH,&out);
    static const identity_tx_t unsupported[]={{"ATCRA7E8","?",1},{"ATCRA","OK",2}};
    check_identity(PLAN(unsupported),-1,"",ELM_IDENT_FILTER_UNSUPPORTED,&out);
    static const identity_tx_t restore_failed[]={{"ATCRA7E8","OK",2},{"0900","49000150000000",1},{"ATCRA","?",1}};
    check_identity(PLAN(restore_failed),-1,"",ELM_IDENT_FILTER_REINIT,&out);
    static const identity_tx_t drop[]={ID_STEP("0900","49000154000000"),ID_STEP("0902",TEST_VIN)};
    check_identity(PLAN(drop),6,"",ELM_IDENT_LINK_CHANGED,&out);
    CHECK(!out.vin_read&&!out.calid_count&&!out.cvn_count);
    /* Drop after each phase of a four-query scan. The transaction plan
       contains only commands that may reach the old connection. */
    for(int phase=0;phase<=12;phase++){
        identity_link_stop=phase;
        check_identity(full,(size_t)phase,-1,"",ELM_IDENT_LINK_CHANGED,&out);
        CHECK(out.cvn_count==0); /* final restore must also complete on old link */
    }
    identity_link_stop=-1;
}
#undef PLAN
#undef ID_STEP
#undef TEST_VIN
#undef TEST_CAL
#undef TEST_CVN

static void test_elm_reply(void)
{
    uint8_t bytes[64], old[64];
    memset(bytes, 0xA5, sizeof bytes);
    memset(old, 0xA5, sizeof old);
    const char *flat = "614417657F080A50176530250000250000250000250000250000";
    const char *multiline = "01A\n0:614417657F08\n1:0A501765302500\n2:00250000250000\n3:250000250000";
    CHECK(elm_reply_data(flat, "6144", 26, bytes, sizeof bytes) == 24);
    CHECK(bytes[0] == 0x17 && bytes[2] == 0x7F && bytes[5] == 0x50 && bytes[23] == 0);
    memcpy(old,bytes,sizeof old);
    CHECK(elm_reply_data(multiline, "6144", 26, bytes, sizeof bytes) == 24 && !memcmp(old,bytes,24));
    CHECK(elm_reply_data(" \r\n01a\r\n0: 61 44 17 65 7f 08\r\n1: 0a 50 17 65 30 25 00\r\n"
                         "2: 00 25 00 00 25 00 00\r\n3: 25 00 00 25 00 00\r\n", "6144", 26, bytes, sizeof bytes) == 24);
    CHECK(elm_reply_data("410C1AF8", "410C", 4, bytes, sizeof bytes) == 2 && bytes[0]==0x1A && bytes[1]==0xF8);
    CHECK(elm_reply_data("6228131234", "622813", 0, bytes, sizeof bytes) == 2);
    memcpy(old,bytes,sizeof old);
    const char *bad[] = {
        "", "NO DATA", "7F2111", "7F2178", "6261441700", "A6144170",
        "614417", "6144", "6144GG", "6144176",
        "019\n0:614417657F08\n1:0A501765302500\n2:00250000250000\n3:250000250000",
        "01A\n0:614417657F08\n2:00250000250000\n3:250000250000",
        "01A\n0:614417657F08\n0:0A501765302500\n2:00250000250000\n3:250000250000",
        "01A\n0:614417657F08\n1:0A501765302500\n2:00250000250000",
        "01A\n0:614417657F08\n1:0A501765302500\n2:00250000250000\n3:25000025000000",
        "01A\n0:614417657F08\n1:0A501765302500\n2:00250000250000\n3:250000250000\n614400",
        "0:614417657F08\n1:0A501765302500",
        "614417\n614417",
        "000\n0:6144",
        "FFF\n0:6144"
    };
    for (size_t j=0;j<sizeof bad/sizeof bad[0];j++) {
        CHECK(elm_reply_data(bad[j], "6144", 26, bytes, sizeof bytes) < 0);
        CHECK(!memcmp(bytes,old,sizeof bytes));
    }
    CHECK(elm_reply_data(flat, "6149", 26, bytes, sizeof bytes) < 0);
    CHECK(elm_reply_data(flat, "6144", 26, bytes, 23) < 0);
    CHECK(elm_reply_data("001A\n0:6144", "6144", 0, bytes, sizeof bytes) < 0);
    CHECK(elm_reply_data("614417\n614417", "6144", 0, bytes, sizeof bytes) < 0);
}

static const char *filter_cmds[4], *filter_replies[4];
static int filter_calls, filter_plan_n, filter_stop_at,filter_link_stop=-1;
static int filter_tx(const char *cmd, char *reply, size_t cap, uint32_t timeout)
{
    (void)timeout;
    int n = filter_calls++;
    if (n >= filter_plan_n || strcmp(cmd, filter_cmds[n])) { CHECK(false); return -1; }
    if (!filter_replies[n]) return -1;
    snprintf(reply,cap,"%s",filter_replies[n]);
    return (int)strlen(reply);
}
static bool filter_same_link(void) { return filter_link_stop<0||filter_calls<filter_link_stop; }
static bool filter_active(void) { return filter_same_link()&&(filter_stop_at < 0 || filter_calls < filter_stop_at); }
static void filter_plan(const char *set, const char *data, const char *restore, bool read, int stop_at)
{
    filter_calls=0; filter_plan_n=read ? 3 : 2; filter_stop_at=stop_at;
    filter_cmds[0]="ATCRA7E8"; filter_replies[0]=set;
    if (read) { filter_cmds[1]="2144"; filter_replies[1]=data; }
    filter_cmds[filter_plan_n-1]="ATCRA"; filter_replies[filter_plan_n-1]=restore;
}
static void test_elm_filter(void)
{
    char reply[256]; int n;
    filter_plan("OK","614400","OK",true,-1);
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","2144",reply,sizeof reply,100,&n)==ELM_FILTER_OK);
    CHECK(filter_calls==3 && n==6 && !strcmp(reply,"614400"));
    filter_plan("?",NULL,"OK",false,-1);
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","2144",reply,sizeof reply,100,&n)==ELM_FILTER_UNSUPPORTED);
    CHECK(filter_calls==2 && n==-1);
    filter_plan(NULL,NULL,NULL,false,-1);
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","2144",reply,sizeof reply,100,&n)==ELM_FILTER_REINIT);
    CHECK(filter_calls==2 && n==-1);
    filter_plan("OK",NULL,"OK",true,-1);
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","2144",reply,sizeof reply,100,&n)==ELM_FILTER_READ_FAILED);
    CHECK(filter_calls==3 && n==-1);
    filter_plan("OK","614400","?",true,-1);
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","2144",reply,sizeof reply,100,&n)==ELM_FILTER_REINIT);
    CHECK(filter_calls==3);
    filter_plan("OK",NULL,"OK",false,1);
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","2144",reply,sizeof reply,100,&n)==ELM_FILTER_READ_FAILED);
    CHECK(filter_calls==2 && n==-1);
    filter_plan("OK",NULL,"OK",false,0);
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","2144",reply,sizeof reply,100,&n)==ELM_FILTER_READ_FAILED);
    CHECK(filter_calls==0);
    filter_plan("OK",NULL,"OK",false,-1);
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7EX","2144",reply,sizeof reply,100,&n)==ELM_FILTER_READ_FAILED);
    CHECK(filter_calls==0);
    for(int phase=0;phase<=3;phase++){
        filter_plan("OK","614400","OK",true,-1);
        filter_link_stop=phase;
        filter_plan_n=phase;
        CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","2144",reply,sizeof reply,100,&n)==ELM_FILTER_LINK_CHANGED);
        CHECK(filter_calls==phase&&n==-1);
    }
    filter_link_stop=-1;
}

static void test_crafter_profile(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n = custom_pids_load("../../examples/crafter-ba5176.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n==8);
    if (n!=8) return;
    unsigned groups=0;
    for (size_t j=0;j<n;j++) {
        uint8_t mask=custom_pid_query_mask(pids,n,j);
        if (!(mask & ((1u<<j)-1))) groups++;
        CHECK(mask == (j<3?0x07:j<5?0x18:0xE0));
        CHECK(pids[j].reply_bytes==26 && !pids[j].diesel_cylinders);
        CHECK(!strcmp(pids[j].header,"7E0") && !strcmp(pids[j].reply_header,"7E8"));
        CHECK(custom_pid_pattern_valid(pids[j].reply_pattern,24));
    }
    CHECK(groups==3 && custom_pid_query_mask(pids,n,n)==0);
    custom_pid_t other=pids[0]; other.diesel_cylinders=5;
    CHECK(custom_pid_query_mask(&other,1,0)==1);
    CHECK(custom_pid_pattern_matches("aB??**++",(uint8_t[]){0xAB,255,0,254},4));
    CHECK(!custom_pid_pattern_matches("AB??**++",(uint8_t[]){0xAB,255,255,254},4));
    CHECK(!custom_pid_pattern_matches("AB??**++",(uint8_t[]){0xAB,255,0,0},4));
    CHECK(!custom_pid_pattern_valid("A?",1));
    CHECK(!custom_pid_pattern_valid("??",2));
    CHECK(!custom_pid_pattern_valid("??",0));
    CHECK(!custom_pid_pattern_valid("G0",1));

    uint8_t data[24]; float value;
    const char *reply68="614417657F080A50176530250000250000250000250000250000";
    CHECK(elm_reply_data(reply68,"6144",26,data,sizeof data)==24);
    CHECK(custom_pid_decode(&pids[0],data,24,&value) && NEAR(value,50));
    CHECK(custom_pid_decode(&pids[1],data,24,&value) && NEAR(value,80.45f));
    CHECK(custom_pid_decode(&pids[2],data,24,&value));
    data[2]=255;
    CHECK(!custom_pid_decode(&pids[0],data,24,&value));
    CHECK(custom_pid_decode(&pids[1],data,24,&value)); /* independent saturated field */
    data[4]=0x0B;
    for (size_t j=0;j<3;j++) CHECK(!custom_pid_decode(&pids[j],data,24,&value));
    CHECK(!custom_pid_decode(&pids[0],data,23,&value));

    const char *reply67="6143053C00053C0071FF8171FF7F016900274600076400050900";
    CHECK(elm_reply_data(reply67,"6143",26,data,sizeof data)==24);
    CHECK(custom_pid_decode(&pids[3],data,24,&value) && NEAR(value,2.5f));
    CHECK(custom_pid_decode(&pids[4],data,24,&value) && NEAR(value,-2.5f));
    data[8]=0;
    CHECK(!custom_pid_decode(&pids[3],data,24,&value));
    CHECK(custom_pid_decode(&pids[4],data,24,&value));

    const char *reply73="6149131B105C0A0C087805176500250000250000250000250000";
    CHECK(elm_reply_data(reply73,"6149",26,data,sizeof data)==24);
    CHECK(custom_pid_decode(&pids[5],data,24,&value) && NEAR(value,16.5f*10/37));
    CHECK(custom_pid_decode(&pids[6],data,24,&value) && NEAR(value,125));
    CHECK(custom_pid_decode(&pids[7],data,24,&value) && NEAR(value,5.5f*10000/14/60));
    data[23]=1;
    for(size_t j=5;j<8;j++) CHECK(!custom_pid_decode(&pids[j],data,24,&value));
    pids[1].reply_header[2]='9';
    CHECK(custom_pid_query_mask(pids,n,0)==5 && custom_pid_query_mask(pids,n,1)==2);

    const char *path="/tmp/carmind_test_profile.csv";
    FILE *f=fopen(path,"w");
    fputs("2144,MissingLength,0,255,g,A,7E0,,,080A**,7E8\n"
          "2144,MissingPattern,0,255,g,A,7E0,,5,,7E8\n"
          "2144,BadPattern,0,255,g,A,7E0,,5,080A?F,7E8\n"
          "2144,ShortPattern,0,255,g,A,7E0,,5,080A,7E8\n"
          "2144,BadReceive,0,255,g,A,7E0,,5,080A**,7EX\n"
          "2144,BroadcastRx,0,255,g,A,7E0,,5,080A**,7DF\n"
          "2144,SameRx,0,255,g,A,7E0,,5,080A**,7E0\n"
          "2144,Good,0,255,g,C,7E0,,5,080A**,7E8\n",f);
    fclose(f);
    n=custom_pids_load(path,pids,CUSTOM_PID_MAX);
    CHECK(n==1 && !strcmp(pids[0].name,"Good"));
    unlink(path);
}

static void test_crafter_regen_profile(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n = custom_pids_load("../../examples/crafter-ba5176.regen.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n == 8);
    if (n != 8) return;
    unsigned queries = 0;
    for (size_t j=0;j<n;j++) {
        uint8_t mask=custom_pid_query_mask(pids,n,j);
        if (!(mask & ((1u<<j)-1))) queries++;
        CHECK(mask == (j<2?0x03:j<4?0x0C:j==4?0x10:0xE0));
        CHECK(pids[j].reply_bytes==26 && !pids[j].diesel_cylinders);
        CHECK(!strcmp(pids[j].header,"7E0") && !strcmp(pids[j].reply_header,"7E8"));
        CHECK(custom_pid_pattern_valid(pids[j].reply_pattern,24));
    }
    CHECK(queries==4);
    uint8_t body[24];
    float low,shifted;
    const char *response="614510FF8010FF3410FF0210FF01250000250000250000250000";
    CHECK(elm_reply_data(response,"6145",26,body,sizeof body)==24);
    CHECK(custom_pid_decode(&pids[0],body,24,&low) && low==1);
    CHECK(custom_pid_decode(&pids[1],body,24,&shifted) && shifted==2);
    /* All possible bytes are valid bit masks, including FF. Never call
       numerical saturation on a bitfield. Both masks are independent. */
    for (unsigned v=0;v<256;v++) {
        body[11]=(uint8_t)v;
        body[8]=(uint8_t)(255-v);
        CHECK(custom_pid_decode(&pids[0],body,24,&low) && low==(v&3));
        CHECK(custom_pid_decode(&pids[1],body,24,&shifted) && shifted==((255-v)&3));
    }
    body[6]=0x25; /* cannot treat unavailable or changed format as zero */
    CHECK(!custom_pid_decode(&pids[0],body,24,&low));
    CHECK(!custom_pid_decode(&pids[1],body,24,&shifted));
    CHECK(!custom_pid_decode(&pids[0],body,23,&low));
}

static void test_crafter_thermal_profile(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n = custom_pids_load("../../examples/crafter-ba5176.thermal.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n == 8);
    if (n != 8) return;
    unsigned queries=0;
    for (size_t j=0;j<n;j++) {
        uint8_t mask=custom_pid_query_mask(pids,n,j);
        if (!(mask & ((1u<<j)-1))) queries++;
        CHECK(mask==(j<2?0x03:j<6?0x3C:j==6?0x40:0x80));
        CHECK(pids[j].reply_bytes==26 && !pids[j].diesel_cylinders);
        CHECK(!strcmp(pids[j].header,"7E0") && !strcmp(pids[j].reply_header,"7E8"));
        CHECK(custom_pid_pattern_valid(pids[j].reply_pattern,24));
    }
    CHECK(queries==4);
    uint8_t body[24];
    float v;
    const char *response="614B053CD8053CC8176540053CCE250000250000250000250000";
    CHECK(elm_reply_data(response,"614B",26,body,sizeof body)==24);
    CHECK(custom_pid_decode(&pids[2],body,24,&v) && NEAR(v,696));
    CHECK(custom_pid_decode(&pids[3],body,24,&v) && NEAR(v,600));
    CHECK(custom_pid_decode(&pids[4],body,24,&v) && NEAR(v,636));
    CHECK(custom_pid_decode(&pids[5],body,24,&v) && NEAR(v,64.5f*100/255));
    /* All temperature codes, including subzero displayed values, except clipped endpoints. */
    for(unsigned code=0;code<256;code++) {
        body[2]=body[5]=body[11]=(uint8_t)code;
        for(size_t j=2;j<5;j++) {
            bool ok=custom_pid_decode(&pids[j],body,24,&v);
            CHECK(ok==(code>0 && code<255));
            if(ok) CHECK(NEAR(v,6.0f*((float)code-100)));
        }
    }
    body[2]=255;body[5]=200;body[11]=206;
    CHECK(!custom_pid_decode(&pids[2],body,24,&v));
    CHECK(custom_pid_decode(&pids[3],body,24,&v) && NEAR(v,600));
    CHECK(custom_pid_decode(&pids[4],body,24,&v) && NEAR(v,636));
    body[3]=0x25;
    for(size_t j=2;j<6;j++) CHECK(!custom_pid_decode(&pids[j],body,24,&v));
}

static void test_crafter_capture_profile(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n=custom_pids_load("../../examples/crafter-ba5176.capture.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n==8);
    if(n!=8) return;
    unsigned groups=0;
    for(size_t j=0;j<n;j++){
        uint8_t mask=custom_pid_query_mask(pids,n,j);
        if(!(mask&((1u<<j)-1))) groups++;
        CHECK(mask==(j<2?3:j==2?4:j<6?0x38:j==6?0x40:0x80));
        CHECK(pids[j].reply_capture && !pids[j].diesel_cylinders);
        CHECK(pids[j].reply_bytes==26 && !strcmp(pids[j].reply_header,"7E8"));
    }
    CHECK(groups==5);
    const char *path="/tmp/carmind_test_capture.csv";
    FILE *f=fopen(path,"w");
    fputs("2144,NoCapture,0,255,g,C,7E0,,5,080A**,7E8,\n"
          "2144,Good,0,255,g,C,7E0,,5,080A**,7E8,1\n"
          "2144,Invalid,0,255,g,C,7E0,,5,080A**,7E8,2\n"
          "2144,NoFilter,0,255,g,C,7E0,,5,080A**,,1\n"
          "0105,OtherMode,0,255,g,C,7E0,,5,080A**,7E8,1\n"
          "214400,WrongLength,0,255,g,C,7E0,,6,080A**,7E8,1\n"
          "2144,Injection,0,255,mg/cyc,C,7E0,5,5,080A**,7E8,1\n",f);
    fclose(f);
    n=custom_pids_load(path,pids,CUSTOM_PID_MAX);
    CHECK(n==2 && !pids[0].reply_capture && pids[1].reply_capture);
    CHECK(custom_pid_query_mask(pids,n,0)==3);
    unlink(path);

    char buf[ELM_CAPTURE_LINE_MAX];
    const char *expected="150,C1:2145:7E0:7E8:framing_ok:100,363134353130464630300A\n";
    int len=elm_capture_line(buf,sizeof buf,100,150,"2145","7E0","7E8",ELM_CAPTURE_FRAMING_OK,"614510FF00\n");
    CHECK(len==(int)strlen(expected) && !strcmp(buf,expected));
    CHECK(elm_capture_line(buf,sizeof buf,200,200,"2144","7E0","7E8",ELM_CAPTURE_SKIPPED,"")>0 &&
          !strcmp(buf,"200,C1:2144:7E0:7E8:skipped:200,\n"));
    CHECK(elm_capture_line(buf,sizeof buf,200,210,"2144","7E0","7E8",ELM_CAPTURE_READ_FAILED,"NO DATA\r\n?,")>0 &&
          strstr(buf,",4E4F20444154410D0A3F2C\n"));
    CHECK(elm_capture_line(buf,sizeof buf,100,99,"2145","7E0","7E8",ELM_CAPTURE_SKIPPED,"")<0);
    CHECK(elm_capture_line(buf,sizeof buf,100,150,"2145","7E0","7E8",ELM_CAPTURE_FRAMING_OK,"")<0);
    CHECK(elm_capture_line(buf,sizeof buf,100,150,"3101","7E0","7E8",ELM_CAPTURE_SKIPPED,"")<0);
    CHECK(elm_capture_line(buf,sizeof buf,100,150,"2145","7E0","8E8",ELM_CAPTURE_SKIPPED,"")<0);
    CHECK(elm_capture_line(buf,8,100,150,"2145","7E0","7E8",ELM_CAPTURE_FRAMING_OK,"6145")<0);
    char maximum[257]; memset(maximum,'x',sizeof maximum);
    maximum[255]=0;
    CHECK(elm_capture_line(buf,sizeof buf,INT64_MAX-1,INT64_MAX,"2145","7E0","7E8",ELM_CAPTURE_FRAMING_OK,maximum)>0);
    maximum[255]='x';maximum[256]=0;
    CHECK(elm_capture_line(buf,sizeof buf,100,150,"2145","7E0","7E8",ELM_CAPTURE_FRAMING_OK,maximum)<0);
}

static void test_crafter_dpf_fuel_profile(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n=custom_pids_load("../../examples/crafter-ba5176.dpf-fuel.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n==8);
    if(n!=8)return;
    unsigned groups=0;
    for(size_t j=0;j<n;j++){
        uint8_t mask=custom_pid_query_mask(pids,n,j);
        if(!(mask&((1u<<j)-1)))groups++;
        CHECK(mask==(j<2?3:j==2?4:j<5?24:1u<<j));
        CHECK(pids[j].reply_capture&&!pids[j].diesel_cylinders);
        CHECK(pids[j].reply_bytes==26&&!strcmp(pids[j].header,"7E0")&&!strcmp(pids[j].reply_header,"7E8"));
    }
    CHECK(groups==6&&custom_pid_diesel_profile(pids,n));
    CHECK(custom_pid_diesel_role_index(pids,n,CUSTOM_DIESEL_FUEL_PROXY)<0);
    CHECK(custom_pid_diesel_role_index(pids,n,CUSTOM_DIESEL_INJ_REQUEST)<0);
    CHECK(custom_pid_injection_index(pids,n)<0);
    CHECK(!strcmp(pids[7].cmd,"210F")&&!strcmp(pids[7].unit,"L/h"));
    uint8_t body[24]={1,105,96,52,122,80,35,20,20,52,122,91,37,0,0,37,0,0,37,0,0,37,0,0};
    float val;
    CHECK(custom_pid_decode(&pids[7],body,sizeof body,&val)&&NEAR(val,20.5f*100/510));
    body[8]=255;
    CHECK(!custom_pid_decode(&pids[7],body,sizeof body,&val));
    body[8]=20;body[6]=0x24;
    CHECK(!custom_pid_decode(&pids[7],body,sizeof body,&val));
}

/* Host-only simulated ELM/ECU: construct the independent wire encodings
   from fixed integer internal values. No real adapter or CAN device. */
static void engine_sim_reply(char *out, size_t cap, uint8_t group, unsigned rpm,
                             unsigned injection_cmg, unsigned fuel_clph, bool segmented)
{
    uint8_t b[26]={0x61,group};
    const uint8_t g1[24]={1,105,0,39,70,0,100,69,0,5,9,0,49,200,0,18,255,0,18,255,0,33,255,0};
    const uint8_t g15[24]={1,105,0,52,122,0,35,20,0,52,122,0,37,0,0,37,0,0,37,0,0,37,0,0};
    memcpy(b+2,group==1?g1:g15,24);
    unsigned q=rpm*480u/10000u;
    b[4]=(uint8_t)(q>255?255:q);
    q=group==1?injection_cmg*370u/10000u:fuel_clph*510u/10000u;
    b[group==1?7:10]=(uint8_t)(q>255?255:q);
    size_t pos=0;
    if(segmented) pos+=(size_t)snprintf(out+pos,cap-pos,"01A\n0:");
    for(size_t j=0;j<sizeof b;j++){
        if(segmented && (j==6||j==13||j==20))
            pos+=(size_t)snprintf(out+pos,cap-pos,"\n%u:",(unsigned)(j==6?1:j==13?2:3));
        pos+=(size_t)snprintf(out+pos,cap-pos,segmented?" %02X":"%02X",b[j]);
        if(pos>=cap){CHECK(false);return;}
    }
}

static void test_crafter_engine_sim(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n=custom_pids_load("../../examples/crafter-ba5176.engine.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n==3);
    if(n!=3)return;
    for(size_t j=0;j<n;j++){
        CHECK(pids[j].reply_bytes==26 && !pids[j].diesel_cylinders && !pids[j].reply_capture);
        CHECK(custom_pid_query_mask(pids,n,j)==(j<2?3:4));
        CHECK(!strcmp(pids[j].header,"7E0") && !strcmp(pids[j].reply_header,"7E8"));
    }
    char simulated[256],reply[256];
    uint8_t body[24];float fuel,rpm,request;int len;
    const unsigned samples[][3]={{800,500,72},{2000,1000,361},{3000,3500,2000},{1800,0,0}};
    for(size_t j=0;j<sizeof samples/sizeof samples[0];j++){
        unsigned r=samples[j][0],q=samples[j][1],f=samples[j][2];
        engine_sim_reply(simulated,sizeof simulated,15,r,q,f,(j&1)!=0);
        filter_plan("OK",simulated,"OK",true,-1);
        filter_cmds[1]="210F";
        CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","210F",reply,sizeof reply,100,&len)==ELM_FILTER_OK);
        CHECK(filter_calls==3);
        CHECK(elm_reply_data(reply,"610F",26,body,sizeof body)==24);
        CHECK(custom_pid_decode(&pids[0],body,24,&fuel) && fabsf(fuel-f*0.01f)<=0.101f);
        CHECK(custom_pid_decode(&pids[1],body,24,&rpm) && fabsf(rpm-r)<=10.5f);
        engine_sim_reply(simulated,sizeof simulated,1,r,q,f,(j&1)==0);
        filter_plan("OK",simulated,"OK",true,-1);
        filter_cmds[1]="2101";
        CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","2101",reply,sizeof reply,100,&len)==ELM_FILTER_OK);
        CHECK(elm_reply_data(reply,"6101",26,body,sizeof body)==24);
        CHECK(custom_pid_decode(&pids[2],body,24,&request) && fabsf(request-q*0.01f)<=0.137f);
        /* These are display candidates, not an enabled injection fuel input. */
        CHECK(custom_pid_injection_index(pids,n)==-1);
    }
    engine_sim_reply(simulated,sizeof simulated,15,2000,1000,361,false);
    CHECK(elm_reply_data(simulated,"610F",26,body,sizeof body)==24);
    CHECK(elm_reply_data(simulated,"6101",26,body,sizeof body)<0);
    body[7]=0x15; /* wrong scale parameter of fuel field */
    CHECK(!custom_pid_decode(&pids[0],body,24,&fuel));
    CHECK(!custom_pid_decode(&pids[1],body,24,&rpm));
    engine_sim_reply(simulated,sizeof simulated,15,2000,1000,6000,true);
    CHECK(elm_reply_data(simulated,"610F",26,body,sizeof body)==24);
    CHECK(!custom_pid_decode(&pids[0],body,24,&fuel));
    CHECK(custom_pid_decode(&pids[1],body,24,&rpm));
    simulated[strlen(simulated)-1]=0;
    CHECK(elm_reply_data(simulated,"610F",26,body,sizeof body)<0);
    filter_plan("OK","7F2111","OK",true,-1); filter_cmds[1]="210F";
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","210F",reply,sizeof reply,100,&len)==ELM_FILTER_OK);
    CHECK(elm_reply_data(reply,"610F",26,body,sizeof body)<0);
    filter_plan("OK",NULL,"OK",true,-1); filter_cmds[1]="210F";
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","210F",reply,sizeof reply,100,&len)==ELM_FILTER_READ_FAILED);
    filter_plan("OK",simulated,"?",true,-1); filter_cmds[1]="210F";
    CHECK(elm_filtered_read(filter_tx,filter_active,filter_same_link,"7E8","210F",reply,sizeof reply,100,&len)==ELM_FILTER_REINIT);
}

static void test_crafter_engine_load_profile(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n=custom_pids_load("../../examples/crafter-ba5176.engine-load.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n==8);
    if(n!=8)return;
    const uint8_t raw[4][24]={
        {1,105,96,52,122,132,35,20,18,52,122,152,37,0,0,37,0,0,37,0,0,37,0,0},
        {1,105,96,18,255,180,18,255,176,23,101,140,37,0,0,37,0,0,37,0,0,37,0,0},
        {1,105,96,100,69,147,100,69,150,23,101,140,37,0,0,37,0,0,37,0,0,37,0,0},
        {1,105,96,27,31,150,22,10,75,100,69,150,8,10,0,39,70,37,37,0,0,5,9,180}
    };
    const char *cmds[]={"210F","210B","2116","2104"};
    const unsigned indices[]={5,11,5,8,5,8,5,8};
    for(size_t j=0;j<n;j++){
        CHECK(pids[j].reply_bytes==26 && !pids[j].diesel_cylinders && !pids[j].reply_capture);
        CHECK(custom_pid_query_mask(pids,n,j)==(3u<<(2*(j/2))));
        CHECK(!strcmp(pids[j].cmd,cmds[j/2]));
        CHECK(!strcmp(pids[j].header,"7E0") && !strcmp(pids[j].reply_header,"7E8"));
        uint8_t body[24];memcpy(body,raw[j/2],24);
        for(unsigned code=0;code<256;code++){
            body[indices[j]]=(uint8_t)code;
            float v=0,expected=0;
            bool signed_field=j<2 || j==6;
            bool valid=code!=255 && (!signed_field || code!=0);
            bool ok=custom_pid_decode(&pids[j],body,24,&v);
            CHECK(ok==valid);
            if(!ok)continue;
            if(j<2)expected=((float)code-50)*1000/410;
            else if(j<4)expected=((float)code+0.5f)*10000/980;
            else if(j<6)expected=((float)code+0.5f)*1000/147;
            else if(j==6)expected=((float)code-128)*10000*3/769/128;
            else expected=((float)code+0.5f)*10;
            CHECK(fabsf(v-expected)<0.002f);
        }
        memcpy(body,raw[j/2],24);
        body[0]^=1; /* wrong signature even in an unselected cell */
        float v;
        CHECK(!custom_pid_decode(&pids[j],body,24,&v));
        CHECK(!custom_pid_decode(&pids[j],body,23,&v));
    }
    CHECK(custom_pid_injection_index(pids,n)==-1);
}

/* Group 24 provides both pressures in a single 26-byte read. Verify
   the actual dashboard CSV through the production parser/formula evaluator. */
static void test_crafter_dashboard_boost(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n=custom_pids_load("../../examples/crafter-ba5176.dashboard.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n==8);if(n!=8)return;
    const custom_pid_t *p=&pids[6];
    CHECK(!strcmp(p->name,"Boost rel est")&&!strcmp(p->unit,"bar")&&
          !strcmp(p->cmd,"2118")&&!strcmp(p->prefix,"6118")&&p->reply_bytes==26);
    CHECK(!strcmp(p->header,"7E0")&&!strcmp(p->reply_header,"7E8"));
    CHECK(!p->reply_capture&&!p->diesel_cylinders&&p->diesel_role==CUSTOM_DIESEL_NONE);
    CHECK(custom_pid_injection_index(pids,n)==-1&&
          custom_pid_diesel_role_index(pids,n,CUSTOM_DIESEL_FUEL_PROXY)==-1);
    /* Two different ambient pressures at the same boost pressure produce
       different gauge pressures. Equal codes produce zero; preserve vacuum. */
    const uint8_t sample[]={1,105,96,18,255,98,18,255,96,18,255,176,
                            16,2,0,16,31,0,37,0,0,37,0,0};
    uint8_t body[24];memcpy(body,sample,sizeof body);
    char reply[64];memcpy(reply,"6118",4);
    for(unsigned j=0;j<24;j++)snprintf(reply+4+2*j,3,"%02X",sample[j]);
    uint8_t decoded[24];
    CHECK(elm_reply_data(reply,p->prefix,p->reply_bytes,decoded,sizeof decoded)==24);
    float v=-99;
    CHECK(custom_pid_decode(p,decoded,24,&v)&&fabsf(v-78.0f/98.0f)<1e-6f);
    unsigned accepted=0,rejected=0;
    for(unsigned ambient=0;ambient<256;ambient++)for(unsigned boost=0;boost<256;boost++){
        body[5]=(uint8_t)ambient;body[11]=(uint8_t)boost;
        float actual=-99;
        bool ok=custom_pid_decode(p,body,24,&actual);
        bool valid=ambient>0&&ambient<255&&boost>0&&boost<255;
        CHECK(ok==valid);
        if(ok){
            accepted++;
            CHECK(fabsf(actual-((float)boost-(float)ambient)/98.0f)<1e-6f);
        }else{rejected++;CHECK(actual==-99);}
    }
    CHECK(accepted==64516&&rejected==1020);
    /* Every fixed byte, including the unselected field signatures and
       unused placeholders, must be checked, not just pressure bytes. */
    for(unsigned j=0;j<24;j++){
        if(j==2||j==5||j==8||j==11||j==14||j==17)continue;
        memcpy(body,sample,24);body[j]^=1;
        CHECK(!custom_pid_decode(p,body,24,&v));
    }
    CHECK(!custom_pid_decode(p,sample,23,&v));
    CHECK(elm_reply_data("610B01696012FF6212FF6012FFB0100200101F00250000250000",
                         p->prefix,p->reply_bytes,decoded,sizeof decoded)<0);
    printf("dashboard gauge boost: %u accepted pressure pairs, %u clipped pairs rejected\n",accepted,rejected);
}

static void test_crafter_diesel_roles(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n=custom_pids_load("../../examples/crafter-ba5176.diesel-learning.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n==3);
    if(n!=3)return;
    CHECK(custom_pid_diesel_profile(pids,n));
    CHECK(custom_pid_diesel_role_index(pids,n,CUSTOM_DIESEL_FUEL_PROXY)==0);
    CHECK(custom_pid_diesel_role_index(pids,n,CUSTOM_DIESEL_INJ_REQUEST)==2);
    CHECK(custom_pid_injection_index(pids,n)==-1 && pids[0].reply_capture && pids[2].reply_capture);
    CHECK(custom_pid_query_mask(pids,n,0)==3);
    CHECK(custom_pid_query_mask(pids,n,2)==4);
    CHECK(!strcmp(custom_pid_diesel_role_name(pids[0].diesel_role),"fuel_proxy"));
    pids[1].diesel_role=CUSTOM_DIESEL_FUEL_PROXY;
    CHECK(custom_pid_diesel_role_index(pids,n,CUSTOM_DIESEL_FUEL_PROXY)==-1);
    n=custom_pids_load("../../examples/crafter-ba5176.engine.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n==3 && custom_pid_diesel_profile(pids,n));
    CHECK(custom_pid_diesel_role_index(pids,n,CUSTOM_DIESEL_FUEL_PROXY)==-1);
    CHECK(custom_pid_diesel_role_index(pids,n,CUSTOM_DIESEL_INJ_REQUEST)==-1);
    const char *path="/tmp/carmind_test_diesel_roles.csv";
    FILE *f=fopen(path,"w");
    fputs("210F,Proxy,0,50,L/h,C,7E0,,5,2314**,7E8,,fuel_proxy\n"
          "2101,Request,0,69,mg/cyc,C,7E0,,5,2746**,7E8,,injection_request\n"
          "210F,WrongUnit,0,50,g,C,7E0,,5,2314**,7E8,,fuel_proxy\n"
          "210F,NoFilter,0,50,L/h,C,7E0,,5,2314**,,,fuel_proxy\n"
          "2101,NotTotal,0,69,mg/cyc,C,7E0,5,5,2746**,7E8,,injection_request\n"
          "210F,Unknown,0,50,L/h,C,7E0,,5,2314**,7E8,,auto\n"
          "210F,Extra,0,50,L/h,C,7E0,,5,2314**,7E8,,fuel_proxy,x\n",f);
    fclose(f);
    n=custom_pids_load(path,pids,CUSTOM_PID_MAX);
    CHECK(n==2 && custom_pid_diesel_role_index(pids,n,CUSTOM_DIESEL_FUEL_PROXY)==0 &&
          custom_pid_diesel_role_index(pids,n,CUSTOM_DIESEL_INJ_REQUEST)==1);
    unlink(path);
}

static void test_dtc_decode(void)
{
    const uint8_t raw[] = {0x03, 0x00, 0x01, 0x71, 0x42, 0x02, 0xC1, 0x23, 0x00, 0x00};
    char s[64];
    int n = dtc_bytes_to_string(raw, sizeof raw, s, sizeof s);
    CHECK(n == 4);
    CHECK(strcmp(s, "P0300 P0171 C0202 U0123") == 0);
}

static void test_fault_engine(void)
{
    fault_report_t r;
    fault_engine_reset();

    fault_engine_analyse("", "", "", false, &r);
    CHECK(r.n == 0 && r.max_severity == 0);

    /* lean both banks + a misfire pair + evap: expect misfire group first (critical), lean group, evap group */
    fault_engine_analyse("P0171 P0174 P0301 P0303 P0455 P0442", "P0420", "", true, &r);
    CHECK(r.n == 7);
    CHECK(r.mil_on);
    CHECK(r.max_severity == SEV_CRITICAL);
    CHECK(strcmp(r.faults[0].code, "P0301") == 0 || strcmp(r.faults[0].code, "P0303") == 0);
    CHECK(r.faults[0].severity == SEV_CRITICAL && r.faults[0].group >= 0);
    CHECK(strcmp(r.faults[0].desc, "Cylinder 1 misfire detected") == 0 || strcmp(r.faults[0].desc, "Cylinder 3 misfire detected") == 0);
    CHECK(r.ngroups == 3);
    int lean = -1, evap = -1;
    for (int i = 0; i < r.n; i++) {
        if (strcmp(r.faults[i].code, "P0171") == 0) lean = r.faults[i].group;
        if (strcmp(r.faults[i].code, "P0455") == 0) evap = r.faults[i].group;
        if (strcmp(r.faults[i].code, "P0420") == 0) CHECK(r.faults[i].sources == DTC_PENDING);
    }
    CHECK(lean >= 0 && strcmp(r.groups[lean].title, "Lean on both banks") == 0);
    CHECK(evap >= 0 && strcmp(r.groups[evap].cause, "Check the fuel cap first") == 0);
    CHECK(r.new_serious == 2);                 /* the two misfires are new and >= HIGH */
    CHECK(strstr(r.insight, "3 shared causes") != NULL);

    /* second analysis: nothing new, one more pending code appears */
    fault_engine_analyse("P0171 P0174 P0301 P0303 P0455 P0442", "P0420 P0562", "", true, &r);
    CHECK(r.new_serious == 1);                 /* P0562 is HIGH and new */
    for (int i = 0; i < r.n; i++) if (strcmp(r.faults[i].code, "P0301") == 0) CHECK(!r.faults[i].is_new);

    /* fallbacks: manufacturer, chassis, unknown generic range */
    fault_engine_analyse("P1234 C0035 P0612 P0A93", NULL, NULL, false, &r);
    CHECK(r.n == 4);
    for (int i = 0; i < r.n; i++) {
        if (strcmp(r.faults[i].code, "C0035") == 0) CHECK(r.faults[i].severity == SEV_HIGH && strcmp(r.faults[i].subsystem, "chassis") == 0);
        if (strcmp(r.faults[i].code, "P1234") == 0) CHECK(strcmp(r.faults[i].subsystem, "powertrain") == 0);
        if (strcmp(r.faults[i].code, "P0612") == 0) CHECK(strcmp(r.faults[i].subsystem, "ecu") == 0);
        if (strcmp(r.faults[i].code, "P0A93") == 0) CHECK(strcmp(r.faults[i].subsystem, "hybrid") == 0);
    }

    /* verification-agent traps: decimal cylinder/coil numbers, reserved codes, P2 generic, P0524 */
    fault_engine_analyse("P0310 P030A P0362 P2187 P0524", NULL, NULL, false, &r);
    for (int i = 0; i < r.n; i++) {
        if (strcmp(r.faults[i].code, "P0310") == 0) CHECK(strcmp(r.faults[i].desc, "Cylinder 10 misfire detected") == 0);
        if (strcmp(r.faults[i].code, "P030A") == 0) CHECK(strstr(r.faults[i].desc, "Cylinder") == NULL);
        if (strcmp(r.faults[i].code, "P0362") == 0) CHECK(strcmp(r.faults[i].desc, "Ignition coil L circuit") == 0);
        if (strcmp(r.faults[i].code, "P2187") == 0) CHECK(strstr(r.faults[i].desc, "generic") != NULL);
        if (strcmp(r.faults[i].code, "P0524") == 0) CHECK(r.faults[i].severity == SEV_CRITICAL);
    }
    /* single misfire with MIL on becomes critical */
    fault_engine_analyse("P0302", NULL, NULL, true, &r);
    CHECK(r.n == 1 && r.faults[0].severity == SEV_CRITICAL);
    fault_engine_analyse("P0302", NULL, NULL, false, &r);
    CHECK(r.n == 1 && r.faults[0].severity == SEV_HIGH);

    /* low voltage with many codes groups everything */
    fault_engine_analyse("P0562 P0135 P0141 P0500 P0700", NULL, NULL, true, &r);
    CHECK(r.ngroups >= 1 && strcmp(r.groups[0].title, "Low voltage, many codes") == 0);
    CHECK(strcmp(r.faults[0].severity >= SEV_HIGH ? "ok" : "bad", "ok") == 0);
}

static void test_pattern(void)
{
    pattern_model_t m;
    pattern_init(&m);
    pattern_result_t r;
    int closed = 0, spawned = 0;
    (void)spawned;
    int64_t t = 1000;
    /* 40 windows: alternate "idle" and "cruise" regimes, 20 samples per 10 s window */
    for (int wdx = 0; wdx < 40; wdx++) {
        bool cruise = (wdx / 2) % 2;
        for (int i = 0; i < 20; i++) {
            float sig[PATTERN_SIGNALS] = {cruise ? 2500 + i * 5 : 800, cruise ? 90 : 0, cruise ? 35 : 12, cruise ? 18 : 3,
                                          cruise ? 20 : 8, -2, 1, 88, 25, cruise ? 60 : 30};
            t += 520;
            if (pattern_feed(&m, t, sig, 0x3FF, &r)) { closed++; spawned += r.spawned; }
        }
    }
    CHECK(closed >= 38);
    CHECK(m.used >= 2 && m.used <= 6);           /* two regimes should not explode into 24 centroids */
    CHECK(strlen(r.sax_rpm) == PATTERN_SAX_LEN);
    CHECK(r.window_seq == (uint32_t)closed);
    CHECK(r.pattern_id >= 0 && r.pattern_id < m.used);
    CHECK(r.novelty < 1.5f);                     /* a repeated regime is not novel */

    /* round-trip the model through JSON */
    static char buf[12288];
    int n = pattern_model_to_json(&m, buf, sizeof buf);
    CHECK(n > 100);
    pattern_model_t m2;
    CHECK(pattern_model_from_json(&m2, buf));
    CHECK(m2.used == m.used && m2.n_windows == m.n_windows);
    CHECK(fabsf(m2.centroid[0][0] - m.centroid[0][0]) < 1e-3f);
    CHECK(!pattern_model_from_json(&m2, "{\"used\":99}"));

    /* the ESP-Mosaico in-place loader (field fix 2.1.1) gives exactly the model pattern_model_from_json gives */
    static pattern_model_t m3;
    CHECK(pattern_model_load_json(&m3, buf));
    CHECK(memcmp(&m3, &m2, sizeof m2) == 0);
    /* a full model, 24 centroids as in the field file: every centroid and count survives the in-place parse */
    static pattern_model_t full, back;
    pattern_init(&full);
    full.used = PATTERN_K;
    full.n_windows = 156;
    for (int k = 0; k < PATTERN_K; k++) {
        full.count[k] = (uint32_t)(k + 1);
        for (int f = 0; f < PATTERN_FEATURES; f++) full.centroid[k][f] = (f % 3 == 2) ? 0.0f : (float)(k - f) / 16.0f;
    }
    for (int f = 0; f < PATTERN_FEATURES; f++) { full.mean[f] = f; full.m2[f] = f * 10.0; }
    CHECK(pattern_model_to_json(&full, buf, sizeof buf) > 0);
    CHECK(pattern_model_load_json(&back, buf));
    CHECK(back.used == PATTERN_K && back.n_windows == 156 && back.count[PATTERN_K - 1] == PATTERN_K);
    CHECK(fabsf(back.centroid[PATTERN_K - 1][PATTERN_FEATURES - 2] - full.centroid[PATTERN_K - 1][PATTERN_FEATURES - 2]) < 1e-3f);
    CHECK(pattern_model_from_json(&m2, buf) && memcmp(&m2, &back, sizeof back) == 0);
    /* a broken file: false, and the model is reset to a fresh one (not left half filled) */
    CHECK(!pattern_model_load_json(&back, "{\"used\":3,\"n_windows\":7,\"mean\":[1,2]}"));
    CHECK(back.used == 0 && back.n_windows == 0 && fabsf(back.spawn_threshold - 2.5f) < 1e-6f);
    CHECK(!pattern_model_load_json(&back, "{\"used\":99}"));
}

static void test_adapter_names(void)
{
    const char *list = "OBDBLE,OBDII,OBD2,OBDLink,ELM327,VEEPEAK,vLinker,V-LINK,IOS-Vlink,Vgate,iCar,Viecar,KONNWEI";
    const char *yes[] = {"OBDBLE", "obdii", "OBD2", "OBDLink MX+", "OBDLink CX", "ELM327 v1.5", "Veepeak OBDCheck BLE",
                         "vLinker MC-IOS", "V-LINK", "IOS-Vlink", "Vgate iCar Pro", "iCar Pro", "Viecar", "KONNWEI KW902"};
    for (size_t i = 0; i < sizeof yes / sizeof *yes; i++) CHECK(adapter_name_matches(yes[i], strlen(yes[i]), list));
    const char *no[] = {"JBL Flip 5", "Galaxy Watch", "Mi Band 6", "", "OB", "LELink"};
    for (size_t i = 0; i < sizeof no / sizeof *no; i++) CHECK(!adapter_name_matches(no[i], strlen(no[i]), list));
    CHECK(adapter_name_matches("OBDIIXYZ", 5, " OBDII "));              /* entries are trimmed */
    CHECK(!adapter_name_matches("OBDIIXYZ", 3, "OBDII"));               /* only `len` bytes of the name count */
    CHECK(adapter_name_matches("abc", 3, ",,  ,abc,"));                 /* empty entries are skipped */
    CHECK(!adapter_name_matches("abc", 3, ""));
    CHECK(!adapter_name_matches(NULL, 0, list));
    CHECK(!adapter_name_matches("abc", 3, NULL));

    const char *obd[] = {"OBDBLE", "OBDLink CX", "Veepeak OBDCheck BLE+", "IOS-Vlink", "vLinker MC-IOS", "Carista",
                         "KIWI 3", "LELink2", "Android-Vlink", "KW902", "my ELM327 v2.1", "Viecar VP11"};
    for (size_t i = 0; i < sizeof obd / sizeof *obd; i++) CHECK(adapter_name_looks_obd(obd[i], strlen(obd[i])));
    const char *other[] = {"JBL Flip 5", "Galaxy Watch", "Mi Band 6", "", "HMSoft"};
    for (size_t i = 0; i < sizeof other / sizeof *other; i++) CHECK(!adapter_name_looks_obd(other[i], strlen(other[i])));
    CHECK(!adapter_name_looks_obd("xxOBD", 3));                          /* only `len` bytes count */
    CHECK(!adapter_name_looks_obd(NULL, 0));
}

static adapter_chr_t chr_of(const char *svc, const char *chr, uint8_t props)
{
    adapter_chr_t c;
    CHECK(adapter_uuid_parse(svc, &c.svc));
    CHECK(adapter_uuid_parse(chr, &c.chr));
    c.props = props;
    return c;
}

static void test_adapter_profiles(void)
{
    adapter_uuid_t a, b;
    CHECK(adapter_uuid_parse("fff0", &a));
    b = adapter_uuid16(0xFFF0);
    CHECK(adapter_uuid_eq(&a, &b));
    CHECK(adapter_uuid_parse("0000FFF0-0000-1000-8000-00805F9B34FB", &a) && adapter_uuid_eq(&a, &b));
    CHECK(!adapter_uuid_parse("FFF", &a));
    CHECK(!adapter_uuid_parse("FFFG", &a));
    CHECK(adapter_uuid_parse("E7810A71-73AE-499D-8C15-FAA9AEF0C3F2", &a) && a.b[0] == 0xE7 && a.b[15] == 0xF2);

    /* which advertised services count as an OBD serial line */
    const char *adv_yes[] = {"FFF0", "18F0", "BEEF", "E7810A71-73AE-499D-8C15-FAA9AEF0C3F2"};
    for (size_t i = 0; i < sizeof adv_yes / sizeof *adv_yes; i++) CHECK(adapter_uuid_parse(adv_yes[i], &a) && adapter_service_is_obd(&a));
    const char *adv_no[] = {"FFE0", "180F", "1800", "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"};
    for (size_t i = 0; i < sizeof adv_no / sizeof *adv_no; i++) CHECK(adapter_uuid_parse(adv_no[i], &a) && !adapter_service_is_obd(&a));

    const uint8_t N = ADAPTER_PROP_NOTIFY, I = ADAPTER_PROP_INDICATE, W = ADAPTER_PROP_WRITE, WN = ADAPTER_PROP_WRITE_NR,
                  R = 0x02;
    int ni, wi, prof;

    /* Veepeak / OBDLink CX / Carista: FFF1 notify, FFF2 write */
    adapter_chr_t fff[] = {chr_of("180A", "2A29", R), chr_of("FFF0", "FFF1", N), chr_of("FFF0", "FFF2", W | WN)};
    CHECK(adapter_choose(fff, 3, "FFE0", "FFE1", "FFE1", &ni, &wi, &prof) && ni == 1 && wi == 2);
    CHECK(strcmp(adapter_profile_name(prof), "FFF0") == 0);

    /* LELink: one characteristic does both; the configured profile wins */
    adapter_chr_t ffe[] = {chr_of("FFE0", "FFE1", N | W | WN)};
    CHECK(adapter_choose(ffe, 1, "FFE0", "FFE1", "FFE1", &ni, &wi, &prof) && ni == 0 && wi == 0 && prof == -2);

    /* Deep OBD: FFE1 notify, FFE2 write */
    adapter_chr_t deep[] = {chr_of("FFE0", "FFE1", N), chr_of("FFE0", "FFE2", W)};
    CHECK(adapter_choose(deep, 2, "", "", "", &ni, &wi, &prof) && ni == 0 && wi == 1);
    CHECK(strcmp(adapter_profile_name(prof), "FFE0 split") == 0);

    /* Vgate vLinker: one 128-bit characteristic */
    adapter_chr_t vl[] = {chr_of("1801", "2A05", I), chr_of("E7810A71-73AE-499D-8C15-FAA9AEF0C3F2",
                                                           "BEF8D6C9-9C21-4C9E-B632-BD58C1009F9F", N | W)};
    CHECK(adapter_choose(vl, 2, "FFE0", "FFE1", "FFE1", &ni, &wi, &prof) && ni == 1 && wi == 1);
    CHECK(strcmp(adapter_profile_name(prof), "Vgate E7810A71") == 0);

    /* Vgate iCar Pro BLE: 18F0 must not be mistaken for a SIG service */
    adapter_chr_t icar[] = {chr_of("18F0", "2AF0", N), chr_of("18F0", "2AF1", WN)};
    CHECK(adapter_choose(icar, 2, "FFE0", "FFE1", "FFE1", &ni, &wi, &prof) && ni == 0 && wi == 1);

    /* unknown vendor service with indicate only: generic fallback, standard services skipped */
    adapter_chr_t gen[] = {chr_of("180F", "2A19", N | R), chr_of("1801", "2A05", I),
                           chr_of("49535343-FE7D-4AE5-8FA9-9FAFD205E455", "49535343-1E4D-4BD9-BA61-23C647249616", I),
                           chr_of("49535343-FE7D-4AE5-8FA9-9FAFD205E455", "49535343-8841-43F4-A8D4-ECBE34729BB3", W)};
    CHECK(adapter_choose(gen, 4, "FFE0", "FFE1", "FFE1", &ni, &wi, &prof) && ni == 2 && wi == 3 && prof == -1);

    /* BEEF is preferred over another vendor service that comes first */
    adapter_chr_t beef[] = {chr_of("AE30", "AE01", W), chr_of("AE30", "AE02", N),
                            chr_of("BEEF", "BEE1", N), chr_of("BEEF", "BEE2", W)};
    CHECK(adapter_choose(beef, 4, "", "", "", &ni, &wi, &prof) && ni == 2 && wi == 3);

    /* a known profile whose notify characteristic lost its CCCD (props cleared) falls through */
    adapter_chr_t nocccd[] = {chr_of("FFF0", "FFF1", 0), chr_of("FFF0", "FFF2", W)};
    CHECK(!adapter_choose(nocccd, 2, "", "", "", &ni, &wi, &prof));

    /* nothing usable */
    adapter_chr_t none[] = {chr_of("180A", "2A29", R), chr_of("180F", "2A19", N)};
    CHECK(!adapter_choose(none, 2, "FFE0", "FFE1", "FFE1", &ni, &wi, &prof));
    CHECK(!adapter_choose(NULL, 0, "", "", "", &ni, &wi, &prof));
}


static bool near(double a, double b, double tol) { return a > b - tol && a < b + tol; }

static void test_crafter_can(void)
{
    crafter_can_sample_t out;
    uint8_t data[8] = {0, 0x07, 0xD0, 0, 0, 0, 0, 0};
    CHECK(crafter_ba_can_decode(0x308, false, false, data, 8, &out));
    CHECK(out.kind == CRAFTER_CAN_RPM && out.valid_mask == 1 && out.candidate_mask == 0 && out.value[0] == 2000);
    data[1] = 0xFF; data[2] = 0xFF;
    CHECK(crafter_ba_can_decode(0x308, false, false, data, 8, &out) && out.valid_mask == 0);
    CHECK(!crafter_ba_can_decode(0x308, true, false, data, 8, &out) && out.kind == CRAFTER_CAN_NONE);
    CHECK(!crafter_ba_can_decode(0x308, false, true, data, 8, &out));
    CHECK(!crafter_ba_can_decode(0x308, false, false, data, 7, &out));
    CHECK(!crafter_ba_can_decode(0x308, false, false, data, 9, &out));
    CHECK(!crafter_ba_can_decode(0x308, false, false, NULL, 8, &out));
    CHECK(!crafter_ba_can_decode(0x308, false, false, data, 8, NULL));
    CHECK(!crafter_ba_can_decode(0x8308, false, false, data, 8, &out));
    CHECK(!crafter_ba_can_decode(0x123, false, false, data, 8, &out));
    /* Torque: 0x0C80 = 300 Nm; ignore upper flags. Ceiling and unavailable are invalid. */
    const uint8_t torque[8] = {0xEC, 0x80, 0x07, 0xD0, 0x1F, 0xFE, 0xFF, 0xFF};
    CHECK(crafter_ba_can_decode(0x312, false, false, torque, 8, &out));
    CHECK(out.kind == CRAFTER_CAN_TORQUE && out.valid_mask == 3 && out.candidate_mask == 0);
    CHECK(out.raw[0] == 0xEC80 && NEAR(out.value[0], 300.0f) && NEAR(out.value[1], 0.0f));
    /* All possible fuel words, compared to an independently generated forward table. */
    static int32_t expected[65536];
    for (unsigned i = 0; i < 65536; i++) expected[i] = -1;
    unsigned encoded = 0;
    for (unsigned x = 0; x <= 32767; x++) {
        unsigned w = x * 694u / 217u;
        if (w >= 65534u) break;
        expected[w] = (int32_t)x;
        encoded++;
    }
    bool complete = true;
    for (unsigned w = 0; w <= 65535u; w++) {
        data[5] = (uint8_t)(w >> 8); data[6] = (uint8_t)w;
        bool ok = crafter_ba_can_decode(0x608, false, false, data, 8, &out);
        bool valid = expected[w] >= 0;
        if (!ok || out.kind != CRAFTER_CAN_FUEL || out.raw[0] != w ||
            out.valid_mask != valid || out.candidate_mask != valid ||
            (valid && fabsf(out.value[0] - expected[w] / 100.0f) > 0.0001f)) {
            complete = false;
            break;
        }
    }
    CHECK(complete && encoded > 20000 && encoded < 21000);
    /* 4.00 L/h produces 1279 counts in the BA candidate transform. */
    memset(data, 0, sizeof data); data[5] = 0x04; data[6] = 0xFF;
    CHECK(crafter_ba_can_decode(0x608, false, false, data, 8, &out) && out.valid_mask == 1 && NEAR(out.value[0], 4.0f));
    /* All D7 values, even with no usable fuel word. Do not treat either bit as regeneration. */
    data[5] = data[6] = 0xFF;
    for (unsigned v = 0; v < 256; v++) {
        data[7] = (uint8_t)v;
        bool layout = (v & 0x40) == 0;
        CHECK(crafter_ba_can_decode(0x608, false, false, data, 8, &out) &&
              out.valid_mask == 0 && out.status_raw == v && out.status_matches_ba_layout == layout &&
              out.dpf_text_bit == (layout && (v & 0x20) != 0) &&
              out.heater_request_bit == (layout && (v & 0x10) != 0));
    }
    CHECK(crafter_ba_can_decode(0x308, false, false, data, 8, &out) &&
          !out.status_matches_ba_layout && !out.dpf_text_bit && !out.heater_request_bit);
}

static void test_crafter_shiftmatic_can(void)
{
    crafter_can_sample_t out;
    uint8_t data[8]={0};
    /* Exhaustive request words with both parity bit values. */
    bool complete=true;
    for(unsigned w=0;w<65536;w++){
        unsigned ones=0;
        for(unsigned j=0;j<16;j++)if(w&(1u<<j))ones++;
        for(unsigned p=0;p<2;p++){
            data[0]=(uint8_t)(w>>8);data[1]=(uint8_t)w;data[5]=(uint8_t)(p<<7);
            bool min=(w&0x4000)!=0,max=(w&0x2000)!=0,parity=((ones+p)%2)==0;
            unsigned v=w&0x1FFF;
            crafter_request_state_t expected=!min&&!max?CRAFTER_REQUEST_NONE:
                !parity?CRAFTER_REQUEST_BAD_PARITY:v==0x1FFF?CRAFTER_REQUEST_UNAVAILABLE:
                min&&max?CRAFTER_REQUEST_CONFLICT:v==0x1FFE?CRAFTER_REQUEST_CEILING:
                min?CRAFTER_REQUEST_MIN:CRAFTER_REQUEST_MAX;
            bool valid=expected==CRAFTER_REQUEST_MIN||expected==CRAFTER_REQUEST_MAX;
            bool ok=crafter_ba_can_decode(0x218,false,false,data,8,&out);
            if(!ok||out.kind!=CRAFTER_CAN_SHIFT_REQUEST||out.raw[0]!=w||
                out.torque_min_flag!=min||out.torque_max_flag!=max||out.torque_toggle!=((w&0x8000)!=0)||
                out.torque_parity_ok!=parity||out.request_state!=expected||
                out.valid_mask!=(valid?3:0)||out.candidate_mask!=(valid?3:0)||
                (valid && (fabsf(out.value[0]-(v*0.25f-500))>0.0001f||
                fabsf(out.value[1]-((int)(v*25u/10u)-5000)*0.1f)>0.0001f)))complete=false;
        }
    }
    CHECK(complete);
    /* All gear bytes and all clutch/shift bytes, independent of torque parity. */
    const uint8_t clutch_map[]={0x80,0x10,0x01,0x80,0x04,0x08,0x02,0x80};
    memset(data,0,sizeof data);
    for(unsigned v=0;v<256;v++){
        data[2]=(uint8_t)v;data[3]=(uint8_t)v;
        CHECK(crafter_ba_can_decode(0x218,false,false,data,8,&out)&&
              out.target_gear_raw==(v>>4)&&out.actual_gear_raw==(v&15)&&
              out.clutch_mask_raw==(v&0xE0)&&out.clutch_ecu_state==clutch_map[v>>5]&&
              out.shift_bit_candidate==((v&2)!=0)&&out.manual_bit_candidate==((v&1)!=0));
        data[4]=(uint8_t)v;
        CHECK(crafter_ba_can_decode(0x418,false,false,data,8,&out)&&
              out.kind==CRAFTER_CAN_SHIFT_STATUS&&out.target_gear_raw==(v>>4)&&out.actual_gear_raw==(v&15)&&
              out.shift_bit_candidate==((v&0x20)!=0)&&out.gearbox_temp_raw==v&&
              out.valid_mask==(v==255?0:1)&&out.candidate_mask==(v==255?0:1)&&
              (v==255||out.value[0]==(float)((int)v-50)));
    }
    /* 212 three independent words and acknowledgement flags. */
    const uint8_t engine[]={0x07,0xD0,0x2A,0xF0,0x0C,0x80,0x67,0xD0};
    CHECK(crafter_ba_can_decode(0x212,false,false,engine,8,&out)&&
          out.kind==CRAFTER_CAN_ENGINE_REQUESTS&&out.raw[3]==2000&&
          out.valid_mask==7&&out.candidate_mask==7&&
          out.value[0]==200&&out.value[1]==300&&out.value[2]==0&&out.egs_ack_bit&&out.egs_enable_bit);
    memcpy(data,engine,8);data[6]=0xFF;data[7]=0xFF;
    CHECK(crafter_ba_can_decode(0x212,false,false,data,8,&out)&&out.valid_mask==3&&
          out.egs_ack_bit&&out.egs_enable_bit);
    for(unsigned j=0;j<3;j++){
        const unsigned id[]={0x212,0x218,0x418};
        CHECK(!crafter_ba_can_decode(id[j],false,false,data,7,&out)&&out.kind==CRAFTER_CAN_NONE);
        CHECK(!crafter_ba_can_decode(id[j],true,false,data,8,&out)&&out.kind==CRAFTER_CAN_NONE);
        CHECK(!crafter_ba_can_decode(id[j],false,true,data,8,&out)&&out.kind==CRAFTER_CAN_NONE);
    }
    CHECK(crafter_ba_can_decode(0x308,false,false,data,8,&out)&&
          !out.egs_ack_bit&&!out.egs_enable_bit&&!out.clutch_mask_raw&&!out.gearbox_temp_raw);
}

static void test_econ(void)
{
    /* units from where the board is: Wi-Fi country first, time zone only for the unambiguous UK */
    CHECK(units_from_country("US") == UNITS_US);
    CHECK(units_from_country("us") == UNITS_US);
    CHECK(units_from_country("PR") == UNITS_US);
    CHECK(units_from_country("GB") == UNITS_UK);
    CHECK(units_from_country("DE") == UNITS_METRIC);
    CHECK(units_from_country("CA") == UNITS_METRIC);
    CHECK(units_from_country("01") == -1);                 /* world-safe code: says nothing */
    CHECK(units_from_country("") == -1);
    CHECK(units_from_country(NULL) == -1);
    CHECK(units_from_timezone("GMT0BST,M3.5.0/1,M10.5.0") == UNITS_UK);
    CHECK(units_from_timezone("EST5EDT,M3.2.0,M11.1.0") == -1);   /* shared by the US and Canada */
    CHECK(units_from_timezone("") == -1);
    CHECK(units_parse("us") == UNITS_US && units_parse("metric") == UNITS_METRIC && units_parse("uk") == UNITS_UK);
    CHECK(units_parse("auto") == -1 && units_parse(NULL) == -1);
    CHECK(!strcmp(units_econ_label(UNITS_METRIC), "km/L") && !strcmp(units_econ_label(UNITS_US), "mpg"));
    CHECK(!strcmp(units_dist_label(UNITS_UK), "mi"));

    /* fuel rate: car PID, then MAF with the commanded ratio, then the model, then nothing */
    fuel_src_t src;
    CHECK(near(econ_fuel_lph(true, 2.5f, true, 9.0f, true, 1.0f, 1, true, 3.0f, &src), 2.5, 1e-6) && src == FUEL_PID);
    CHECK(near(econ_fuel_lph(false, 0, true, 4.44f, true, 1.0f, 1, true, 3.0f, &src), 1.4595, 0.001) && src == FUEL_MAF);
    CHECK(near(econ_fuel_lph(false, 0, true, 4.44f, false, 0, 0, false, 0, &src), 1.4595, 0.001) && src == FUEL_MAF);
    CHECK(econ_fuel_lph(false, 0, true, 4.44f, true, 0.0f, 1, false, 0, &src) == 0 && src == FUEL_MAF);   /* fuel cut */
    CHECK(near(econ_fuel_lph(false, 0, true, 4.44f, true, 0.912f, 1, false, 0, &src), 1.4595 / 0.912, 0.002));   /* enriched */
    CHECK(near(econ_fuel_lph(false, 0, true, 4.44f, true, 7.0f, 1, false, 0, &src), 1.4595, 0.001));   /* nonsense ratio: 1.0 */
    /* PID 44 is commanded, not measured lambda. Even a plausible ratio cannot label diesel fuel. */
    CHECK(econ_fuel_lph(false,0,true,14.5f,true,1.5f,4,false,0,&src)<0 && src==FUEL_NONE);
    CHECK(econ_fuel_lph(false,0,true,14.5f,true,3.0f,4,false,0,&src)<0 && src==FUEL_NONE);
    CHECK(econ_fuel_lph(false, 0, true, 14.5f, true, 9.0f, 4, false, 0, &src) < 0 && src == FUEL_NONE);   /* invalid diesel ratio */
    CHECK(near(econ_fuel_lph(false, 0, true, 14.7f, true, 3.0f, 1, false, 0, &src), 3600.0 / 745.0, 0.001));   /* petrol at 3: 1.0 */
    /* a stale fuel cut is passed as lambda unknown by the caller: stoichiometric, not zero */
    CHECK(near(econ_fuel_lph(false, 0, true, 14.7f, false, 0.0f, 1, false, 0, &src), 3600.0 / 745.0, 0.001));
    /* Diesel airflow alone cannot determine fuel mass. Never make a stoichiometric training label. */
    const int diesel_types[] = {4, 19, 23};
    for (size_t i = 0; i < sizeof diesel_types / sizeof *diesel_types; i++) {
        int fuel = diesel_types[i];
        CHECK(econ_maf_lph(10.0f, false, 0, fuel) < 0);
        CHECK(econ_fuel_lph(false, 0, true, 10.0f, false, 0, fuel, false, 0, &src) < 0 && src == FUEL_NONE);
        CHECK(econ_fuel_lph(false, 0, true, 10.0f, true, 0.2f, fuel, false, 0, &src) < 0 && src == FUEL_NONE);
        CHECK(econ_fuel_lph(false, 0, true, 10.0f, true, -1.0f, fuel, false, 0, &src) < 0 && src == FUEL_NONE);
        CHECK(econ_fuel_lph(false, 0, true, 10.0f, true, 0.0f, fuel, false, 0, &src) < 0 && src == FUEL_NONE);
        CHECK(econ_fuel_lph(true, 2.5f, true, 10.0f, false, 0, fuel, true, 3.0f, &src) == 2.5f && src == FUEL_PID);
        CHECK(econ_fuel_lph(false, 0, true, 10.0f, false, 0, fuel, true, 3.0f, &src) < 0 && src == FUEL_NONE);
        econ_in_t diesel_in = {.fuel_type = fuel, .phys_ok = true, .phys_maf_gps = 10.0f, .learned_ok = true,
                               .learned_lph = 2.0f, .prefer = FUEL_PHYS};
        CHECK(econ_fuel_pick(&diesel_in,&src)<0 && src==FUEL_NONE);
        diesel_in.diesel_learned_ok=true;diesel_in.diesel_learned_lph=4;
        CHECK(econ_fuel_pick(&diesel_in,&src)==4 && src==FUEL_DIESEL_LEARNED);
        diesel_in.diesel_learned_ok=false;
        diesel_in.learned_ok = false;
        CHECK(econ_fuel_pick(&diesel_in, &src) < 0 && src == FUEL_NONE);
    }
    CHECK(near(econ_fuel_lph(false, 0, false, 0, false, 0, 0, true, 1.3f, &src), 1.3, 1e-6) && src == FUEL_MODEL);
    CHECK(econ_fuel_lph(false, 0, false, 0, false, 0, 0, false, 0, &src) < 0 && src == FUEL_NONE);   /* old car, no MAF */
    CHECK(econ_fuel_lph(true, -1, false, 0, false, 0, 0, false, 0, &src) < 0 && src == FUEL_NONE);
    CHECK(econ_fuel_lph(false, 0, false, 0, false, 0, 0, true, 250.0f, &src) < 0);                    /* absurd model value */
    CHECK(!strcmp(fuel_src_name(FUEL_MAF), "maf") && !strcmp(fuel_src_name(FUEL_NONE), ""));

    /* Four-stroke engine: five cylinders, 2000 rpm and 10 mg per cylinder cycle = 3 kg/h. */
    CHECK(near(econ_diesel_injection_lph(10, 2000, 5), 3000.0 / 832, 0.0001));
    CHECK(near(econ_diesel_injection_lph(25, 2500, 4), 7500.0 / 832, 0.0001));
    CHECK(econ_diesel_injection_lph(0, 2000, 5) == 0);
    CHECK(econ_diesel_injection_lph(10, 0, 5) == 0);
    CHECK(econ_diesel_injection_lph(-1, 2000, 5) < 0);
    CHECK(econ_diesel_injection_lph(NAN, 2000, 5) < 0);
    CHECK(econ_diesel_injection_lph(10, INFINITY, 5) < 0);
    CHECK(econ_diesel_injection_lph(301, 2000, 5) < 0);
    CHECK(econ_diesel_injection_lph(10, 12001, 5) < 0);
    CHECK(econ_diesel_injection_lph(10, 2000, 0) < 0);
    CHECK(econ_diesel_injection_lph(10, 2000, 17) < 0);
    CHECK(econ_injection_pair_fresh(true, true, 1000, 1200, 3000));
    CHECK(!econ_injection_pair_fresh(true, true, 1000, 1200, 3001));
    CHECK(!econ_injection_pair_fresh(false, true, 1000, 1200, 1300));
    CHECK(!econ_injection_pair_fresh(true, false, 1000, 1200, 1300));
    CHECK(econ_injection_pair_fresh(true, true, UINT32_MAX-100, UINT32_MAX-50, 100));
    econ_in_t inj = {.fuel_type = 4, .injection_ok = true, .injection_lph = 3.6f,
                    .maf_ok = true, .maf_gps = 14.5f, .lambda_ok = true, .lambda = 1.0f,
                    .model_ok = true, .model_lph = 2.0f, .prefer = FUEL_MODEL};
    CHECK(econ_fuel_pick(&inj, &src) == 3.6f && src == FUEL_INJECTION);
    inj.rate_ok = true; inj.rate_lph = 2.5f;
    CHECK(econ_fuel_pick(&inj, &src) == 2.5f && src == FUEL_PID);
    inj.rate_ok = false; inj.injection_ok = false;
    CHECK(econ_fuel_pick(&inj,&src)<0 && src==FUEL_NONE);
    inj.injection_ok = true; inj.injection_lph = NAN; inj.lambda_ok = false;
    CHECK(econ_fuel_pick(&inj,&src)<0 && src==FUEL_NONE);
    inj.diesel_ecu_ok=true;inj.diesel_ecu_lph=3.5f;
    inj.diesel_learned_ok=true;inj.diesel_learned_lph=4.0f;
    CHECK(econ_fuel_pick(&inj,&src)==3.5f && src==FUEL_DIESEL_ECU);
    inj.diesel_ecu_lph=NAN;
    CHECK(econ_fuel_pick(&inj,&src)==4.0f && src==FUEL_DIESEL_LEARNED);
    inj.diesel_learned_lph=0;
    CHECK(econ_fuel_pick(&inj,&src)<0 && src==FUEL_NONE);
    inj.diesel_ecu_ok=false;inj.diesel_learned_ok=false;
    inj.injection_lph = 3.6f; inj.fuel_type = 1;
    CHECK(econ_fuel_pick(&inj, &src) > 0 && src == FUEL_MAF);
    CHECK(econ_src_is_estimate(FUEL_INJECTION) && !strcmp(fuel_src_name(FUEL_INJECTION), "inj"));
    CHECK(FUEL_NONE == 0 && FUEL_PID == 1 && FUEL_MAF == 2 && FUEL_MODEL == 3 && FUEL_PHYS == 4 && FUEL_LEARNED == 5);
    CHECK(FUEL_INJECTION==6 && FUEL_DIESEL_ECU==7 && FUEL_DIESEL_LEARNED==8);
    CHECK(econ_src_is_estimate(FUEL_DIESEL_ECU) && econ_src_is_estimate(FUEL_DIESEL_LEARNED));
    CHECK(!strcmp(fuel_src_name(FUEL_DIESEL_ECU),"diesel_ecu") &&
          !strcmp(fuel_src_name(FUEL_DIESEL_LEARNED),"diesel_fit"));
    /* trip: 30 km/h for an hour at 2.5 L/h is 30 km on 2.5 L = 12 km/L = 28.2 mpg US = 33.9 mpg UK */
    econ_trip_t t; econ_reset(&t);
    CHECK(econ_trip_kpl(&t) < 0);
    for (int i = 0; i < 3600; i++) econ_step(&t, 30, 2.5f, 1.0f);
    CHECK(near(t.km, 30, 1e-6) && near(t.litres, 2.5, 1e-6));
    CHECK(near(econ_trip_kpl(&t), 12, 1e-4));
    CHECK(near(econ_to_unit(12, UNITS_US), 28.225, 0.01));
    CHECK(near(econ_to_unit(12, UNITS_UK), 33.896, 0.01));
    CHECK(near(econ_to_unit(12, UNITS_METRIC), 12, 1e-6));
    CHECK(econ_to_unit(-1, UNITS_US) < 0);
    CHECK(near(econ_dist_to_unit(16.09344, UNITS_US), 10, 1e-6));
    econ_step(&t, 30, -1, 1.0f);   CHECK(near(t.km, 30, 1e-6));   /* unknown fuel: the row does not count */
    econ_step(&t, 30, 2.5f, 60);   CHECK(near(t.km, 30, 1e-6));   /* a long gap is not driving */
    econ_step(&t, -1, 2.5f, 1);    CHECK(near(t.km, 30, 1e-6));

    /* instant economy */
    CHECK(econ_instant_kpl(0, 1.0f) < 0);
    CHECK(econ_instant_kpl(4, 1.0f) < 0);
    CHECK(near(econ_instant_kpl(50, 2.5f), 20, 1e-4));
    CHECK(near(econ_instant_kpl(50, 0.0f), 99.9, 1e-3));          /* coasting on fuel cut */
    CHECK(econ_instant_kpl(50, -1) < 0);
}

static void test_harden(void)
{
    {   /* HTTP Date (IMF-fixdate) for the HTTPS clock; expected values from Python's calendar.timegm */
        int64_t e = 0;
        CHECK(harden_http_date("Sun, 06 Nov 1994 08:49:37 GMT", &e) && e == 784111777LL);
        CHECK(harden_http_date("Thu, 05 Nov 2026 00:46:41 GMT", &e) && e == 1793839601LL);
        CHECK(harden_http_date("Tue, 29 Feb 2028 23:59:59 GMT", &e) && e == 1835481599LL);
        CHECK(harden_http_date("Fri, 31 Dec 2099 23:59:59 GMT", &e) && e == 4102444799LL);
        CHECK(!harden_http_date("Mon, 29 Feb 2027 12:00:00 GMT", &e));      /* not a leap year */
        CHECK(!harden_http_date("Sun, 06 Nov 1994 08:49:37 UTC", &e));
        CHECK(!harden_http_date("Sunday, 06-Nov-94 08:49:37 GMT", &e));     /* RFC 850 form */
        CHECK(!harden_http_date("Sun Nov  6 08:49:37 1994", &e));           /* asctime form */
        CHECK(!harden_http_date("Sun, 06 Foo 1994 08:49:37 GMT", &e));
        CHECK(!harden_http_date("Sun, 32 Nov 1994 08:49:37 GMT", &e));
        CHECK(!harden_http_date("Sun, 06 Nov 1994 24:00:00 GMT", &e));
        CHECK(!harden_http_date("Sun, 06 Nov 1994 08:49:3x GMT", &e));
        CHECK(!harden_http_date("", &e) && !harden_http_date(NULL, &e));
        CHECK(harden_hostname_ok("www.google.com") && harden_hostname_ok("my-broker.example.workers.dev"));
        CHECK(!harden_hostname_ok("localhost") && !harden_hostname_ok("192.168.1.10") && !harden_hostname_ok("a.b"));
        CHECK(!harden_hostname_ok("https://x.com") && !harden_hostname_ok("x.com:443") && !harden_hostname_ok("-x.com"));
        CHECK(!harden_hostname_ok("x-.com") && !harden_hostname_ok("x..com") && !harden_hostname_ok(".x.com") && !harden_hostname_ok("x.com."));
        CHECK(!harden_hostname_ok("ex ample.com") && !harden_hostname_ok(NULL));
    }
    CHECK(!harden_epoch_plausible(0));
    CHECK(!harden_epoch_plausible(1767225599LL));
    CHECK(harden_epoch_plausible(1767225600LL));
    CHECK(harden_epoch_plausible(1793438962LL));
    CHECK(!harden_epoch_plausible(4102444800LL));
    CHECK(!harden_epoch_plausible(-5));
    CHECK(harden_wifi_cred_ok("Home", ""));
    CHECK(harden_wifi_cred_ok("Home", "12345678"));
    CHECK(!harden_wifi_cred_ok("Home", "1234567"));
    CHECK(!harden_wifi_cred_ok("", "12345678"));
    CHECK(!harden_wifi_cred_ok("0123456789012345678901234567890123", "12345678"));
    CHECK(!harden_wifi_cred_ok("Ho\nme", "12345678"));
    CHECK(!harden_wifi_cred_ok("Home", "pass\rword1"));
    CHECK(!harden_wifi_cred_ok(NULL, ""));
    float a = 3.5f, b = 1e30f, c = -1e30f, d = NAN, e = INFINITY;
    CHECK(harden_model_input(&a) && a == 3.5f);
    CHECK(harden_model_input(&b) && b == 100.0f);
    CHECK(harden_model_input(&c) && c == -100.0f);
    CHECK(!harden_model_input(&d));
    CHECK(!harden_model_input(&e));
    CHECK(harden_timezone_ok("CST6CDT,M3.2.0,M11.1.0"));
    CHECK(harden_timezone_ok("<+06>-6"));
    CHECK(harden_timezone_ok("UTC0"));
    CHECK(!harden_timezone_ok("UT"));
    CHECK(!harden_timezone_ok("CST6;reboot"));
    CHECK(!harden_timezone_ok("CST 6"));
    CHECK(!harden_timezone_ok(NULL));
}

/* Simulates a drive from start to switch-off: the screen may say "Safe to turn off" only at the end. */
static void test_power_state(void)
{
    CHECK(power_state(false, true, 99999, false, false) == POWER_NO_CARD);
    CHECK(power_state(true, true, 99999, true, false) == POWER_LOGGING);          /* car link up */
    CHECK(power_state(true, true, 1200, false, false) == POWER_LOGGING);          /* rows still fresh, model still running */
    CHECK(power_state(true, true, 4999, false, false) == POWER_LOGGING);
    CHECK(power_state(true, false, 5000, false, false) == POWER_SAVING);          /* data stopped, last save pending */
    CHECK(power_state(true, true, 5000, false, true) == POWER_UPLOADING);
    CHECK(power_state(true, true, 5000, false, false) == POWER_SAFE);             /* stale data, saved, idle */
    CHECK(power_state(true, true, INT64_MAX, false, false) == POWER_SAFE);        /* parked since boot */
    /* a timeline: rows every 1.5 s, then the car stops at 30 s; saves every 10 s */
    int safe_at = -1;
    for (int ms = 0; ms <= 60000; ms += 500) {
        int64_t last_row = ms <= 30000 ? (ms / 1500) * 1500 : 30000;
        bool saved = (ms >= 40000);                                   /* first save after the last row */
        power_state_t s = power_state(true, saved, ms - last_row, ms <= 30000, false);
        if (s == POWER_SAFE && safe_at < 0) safe_at = ms;
        if (ms <= 30000) CHECK(s != POWER_SAFE);
    }
    CHECK(safe_at == 40000);
    for (int s = POWER_SAFE; s <= POWER_UPLOADING; s++) CHECK(strlen(power_state_text((power_state_t)s)) <= 18);   /* fits page 3 */
}

static void test_obd_fresh(void)
{
    /* field 0 fast (MAF-like), field 1 slow, field 70 fast in the second word */
    uint64_t fast[2] = {1ULL << 0, 1ULL << (70 - 64)};
    uint32_t t[128] = {0};
    uint64_t v[2] = {(1ULL << 0) | (1ULL << 1), 1ULL << (70 - 64)};
    t[0] = 10000; t[1] = 10000; t[70] = 10000;
    /* cycle 1.5 s: fast limit max(4 s, 4.5 s) = 4.5 s; slow list of 5 cycles: max(10 s, 22.5 s) = 22.5 s */
    CHECK(obd_fresh_expire(v, fast, t, 128, 14400, 1500, 5) == 0 && (v[0] & 3) == 3 && (v[1] >> 6 & 1));
    CHECK(obd_fresh_expire(v, fast, t, 128, 14600, 1500, 5) == 2 && (v[0] & 3) == 2 && !(v[1] >> 6 & 1));   /* fast ones go */
    CHECK(obd_fresh_expire(v, fast, t, 128, 32400, 1500, 5) == 0 && (v[0] & 2));                              /* slow one stays */
    CHECK(obd_fresh_expire(v, fast, t, 128, 32600, 1500, 5) == 1 && v[0] == 0);                               /* then goes too */
    /* minimums: a 0.5 s cycle still allows 4 s for fast and 10 s for slow fields */
    uint64_t w[2] = {3, 0};
    CHECK(obd_fresh_expire(w, fast, t, 128, 13900, 500, 1) == 0 && w[0] == 3);
    CHECK(obd_fresh_expire(w, fast, t, 128, 14100, 500, 1) == 1 && w[0] == 2);
    CHECK(obd_fresh_expire(w, fast, t, 128, 20100, 500, 1) == 1 && w[0] == 0);
    /* the millisecond clock wraps after 49 days: a read just before the wrap is 1 s old just after it */
    uint64_t x[2] = {1, 0};
    uint32_t tw[1] = {0xFFFFFE00u};
    CHECK(obd_fresh_expire(x, fast, tw, 1, 0x00000200u, 1500, 1) == 0 && x[0] == 1);
    /* a field never read is not touched */
    uint64_t y[2] = {0, 0};
    CHECK(obd_fresh_expire(y, fast, t, 128, 99999, 1500, 1) == 0 && y[0] == 0 && y[1] == 0);
}

/* Several computers answering one broadcast request: the engine must be picked whatever the reply order. The replies are
   in the format the adapter prints with headers on (ATH1 ATS0). */
static void test_ecu_select(void)
{
    ecu_t e[8];
    const char *orders[] = {"7E906410080000001\n7E8064100BE3EA813\n", "7E8064100BE3EA813\n7E906410080000001\n"};
    for (int k = 0; k < 2; k++) {
        int n = ecu_parse_replies(orders[k], false, e, 8);
        int i = ecu_pick_engine(e, n);
        CHECK(n == 2 && i >= 0 && strcmp(e[i].resp_id, "7E8") == 0 && strcmp(e[i].req_hdr, "7E0") == 0);
    }
    int n = ecu_parse_replies("7E8064100BE3EA813\n", false, e, 8);       /* one computer */
    CHECK(n == 1 && ecu_pick_engine(e, n) == 0);
    n = ecu_parse_replies("7E906410080000001\n", false, e, 8);           /* nobody lists RPM */
    CHECK(n == 1 && ecu_pick_engine(e, n) == -1);
    CHECK(ecu_pick_engine(e, 0) == -1);
    /* a transmission listing RPM and speed does not win over 7E8 */
    n = ecu_parse_replies("7E906410098188013\n7E8064100BE3EA813\n", false, e, 8);
    int i = ecu_pick_engine(e, n);
    CHECK(n == 2 && i >= 0 && strcmp(e[i].resp_id, "7E8") == 0);
    /* 7E8 wins even with a shorter list (a transmission on 7EA) */
    n = ecu_parse_replies("7E806410018000000\n7EA064100BE3EA813\n", false, e, 8);
    i = ecu_pick_engine(e, n);
    CHECK(n == 2 && i >= 0 && strcmp(e[i].resp_id, "7E8") == 0);
    /* no 7E8: the most PIDs among computers that list RPM */
    n = ecu_parse_replies("7E906410098188013\n7EA06410080000001\n", false, e, 8);
    i = ecu_pick_engine(e, n);
    CHECK(n == 2 && i >= 0 && strcmp(e[i].resp_id, "7E9") == 0 && strcmp(e[i].req_hdr, "7E1") == 0);
    /* 29-bit: engine 18DAF110 over a transmission at 18DAF11E */
    n = ecu_parse_replies("18DAF11E064100FFFFFFFE\n18DAF110064100BE3EA813\n", true, e, 8);
    i = ecu_pick_engine(e, n);
    CHECK(n == 2 && i >= 0 && strcmp(e[i].resp_id, "18DAF110") == 0 && strcmp(e[i].req_hdr, "18DA10F1") == 0);
    /* hybrid layout: engine 7E8, hybrid control 7EA, battery 7EB */
    n = ecu_parse_replies("7EA06410000180001\n7EB06410080000000\n7E8064100BE3EB813\n", false, e, 8);
    i = ecu_pick_engine(e, n);
    CHECK(n == 3 && i >= 0 && strcmp(e[i].resp_id, "7E8") == 0);
    /* junk, "NO DATA", wrong service and out-of-range ids are ignored */
    CHECK(ecu_parse_replies("SEARCHING...\nNO DATA\n7E8064900BE3EA813\n7DF064100BE3EA813\n", false, e, 8) == 0);
    /* summary line */
    bool ok[2] = {true, false};
    n = ecu_parse_replies("7E8064100BE3EA813\n7E906410098188013\n", false, e, 8);
    char s[64];
    ecu_search_summary("A6", e, ok, n, 0, s, sizeof s);
    CHECK(strcmp(s, "A6: 7E8 rpm, 7E9 -; use 7E0") == 0);
    ecu_search_summary("A3", e, ok, 0, -1, s, sizeof s);
    CHECK(strcmp(s, "A3: one computer; use all") == 0);
    char t[8];
    CHECK(ecu_search_summary("A6", e, ok, 2, 0, t, sizeof t) == 7 && t[7] == 0);
}

int main(void)
{
    test_power_state();
    test_harden();
    test_adapter_names();
    test_adapter_profiles();
    test_econ();
    test_crafter_can();
    test_crafter_shiftmatic_can();
    test_obd_fresh();
    test_pattern();
    test_formula();
    test_custom_csv();
    test_elm_reply();
    test_vehicle_info();
    test_identity_scan();
    test_legacy_identity_capture();
    test_elm_filter();
    test_crafter_profile();
    test_crafter_regen_profile();
    test_crafter_thermal_profile();
    test_crafter_capture_profile();
    test_crafter_dpf_fuel_profile();
    test_crafter_engine_sim();
    test_crafter_engine_load_profile();
    test_crafter_dashboard_boost();
    test_crafter_diesel_roles();
    test_dtc_decode();
    test_fault_engine();
    test_ecu_select();
    printf("%d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
