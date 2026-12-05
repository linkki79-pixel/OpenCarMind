/* Included by test_rev_learn.c. Production parsers, fuel gate, learner and
 * checkpoint are executed with a deterministic synthetic adapter clock.
 * These are not measurements, and no BLE/ECU electrical simulation is implied. */
static diesel_read_t replay_pid(uint32_t *clock,uint32_t latency,uint8_t pid,int rc,const char *reply)
{
    diesel_read_t r={.start_ms=*clock};
    *clock+=latency;
    r.end_ms=*clock;r.state=rev_diesel_decode_pid(pid,rc,reply,&r.value);
    return r;
}

static diesel_cycle_t replay_standard(uint32_t start,unsigned latency,unsigned pre_delay,
                                     bool tail,const char *rate,int rc)
{
    diesel_cycle_t c={.active=true,.learning=true,.same_link=true,.pid_supported=true};
    uint32_t t=start;
    if(tail)t+=pre_delay;
    c.coolant=replay_pid(&t,latency,5,8,"410578");
    c.load=replay_pid(&t,latency,4,8,"410466");
    c.pedal=replay_pid(&t,latency,0x49,8,"414933");
    c.speed=replay_pid(&t,latency,0x0d,8,"410D3C");
    c.rpm=replay_pid(&t,latency,0x0c,8,"410C1F40");
    c.rate=replay_pid(&t,latency,0x5e,rc,rate);
    if(!tail)t+=pre_delay;
    c.now_ms=t;
    return c;
}

static float replay_pick(rev_diesel_t *m,const diesel_cycle_t *c,fuel_src_t *src)
{
    /* Poison legacy sources deliberately: they must never escape the diesel gate. */
    econ_in_t in={.model_ok=true,.model_lph=99,.maf_ok=true,.maf_gps=14.5f,
                   .lambda_ok=true,.lambda=1,.learned_ok=true,.learned_lph=88,
                   .phys_ok=true,.phys_maf_gps=12,.prefer=FUEL_LEARNED};
    rev_diesel_cycle(m,c,&in);
    return econ_fuel_pick(&in,src);
}

static void test_diesel_cycle_gate(void)
{
    static rev_diesel_t m;
    rev_diesel_init(&m);
    fuel_src_t src;
    unsigned early=0,tail=0;
    for(unsigned j=0;j<24;j++){
        diesel_cycle_t old=replay_standard(j*9000u,100,5000,false,"415E0050",8);
        early+=rev_diesel_read_fresh(&old.rpm,old.now_ms,2000)&&rev_diesel_read_fresh(&old.rate,old.now_ms,2000);
        diesel_cycle_t c=replay_standard(j*9000u,100,5000,true,"415E0050",8);
        tail+=rev_diesel_read_fresh(&c.rpm,c.now_ms,2000)&&rev_diesel_read_fresh(&c.rate,c.now_ms,2000);
        CHECK(replay_pick(&m,&c,&src)==4&&src==FUEL_PID);
    }
    CHECK(early==0&&tail==24&&m.labels==24&&rev_diesel_ready_cells(&m)==1);
    uint32_t now=24*9000u;
    diesel_cycle_t c=replay_standard(now,100,0,true,"NO DATA",7);
    CHECK(replay_pick(&m,&c,&src)==4&&src==FUEL_DIESEL_LEARNED);
    CHECK(m.labels==24); /* never learn from one's own prediction */
    c=replay_standard(now+2000,100,0,true,"NO DATA",-1);
    CHECK(replay_pick(&m,&c,&src)<0&&src==FUEL_NONE&&!m.latest_label_positive);
    c=replay_standard(now+4000,100,0,true,"NO DATA",7);
    CHECK(replay_pick(&m,&c,&src)<0&&src==FUEL_NONE);
    c=replay_standard(now+6000,100,0,true,"415E0050",8);
    CHECK(replay_pick(&m,&c,&src)==4&&m.latest_label_positive);
    c=replay_standard(now+8000,100,0,true,"415EFFFF",8);
    CHECK(c.rate.state==DIESEL_INVALID&&replay_pick(&m,&c,&src)<0);
    c=replay_standard(now+10000,100,0,true,"415E0050\n415E0050",16);
    CHECK(c.rate.state==DIESEL_INVALID&&replay_pick(&m,&c,&src)<0);
    c=replay_standard(now+12000,100,0,true,"415E0050",8);
    c.rate.start_ms=c.now_ms-2001;
    CHECK(replay_pick(&m,&c,&src)<0&&src==FUEL_NONE);
    c=replay_standard(now+14000,100,0,true,"415E0050",8);
    c.same_link=false;
    CHECK(replay_pick(&m,&c,&src)<0&&src==FUEL_NONE);
    c.same_link=true;c.active=false;
    unsigned labels=m.labels;
    CHECK(replay_pick(&m,&c,&src)==4&&src==FUEL_PID&&m.labels==labels);
    /* Unmatched legacy identity: no fuel proxy, fit or gasoline fallback,
       even with otherwise fresh data. Direct zero is still a valid reading. */
    diesel_cycle_t unmatched=c;
    unmatched.rate.state=DIESEL_NO_DATA;
    unmatched.proxy=(diesel_read_t){DIESEL_VALID,6,c.now_ms,c.now_ms};
    CHECK(replay_pick(&m,&unmatched,&src)<0&&src==FUEL_NONE&&m.labels==labels);
    unmatched.rate=(diesel_read_t){DIESEL_VALID,0,c.now_ms,c.now_ms};
    CHECK(replay_pick(&m,&unmatched,&src)==0&&src==FUEL_PID&&m.labels==labels);
    c.active=true;c.learning=false;
    CHECK(replay_pick(&m,&c,&src)==4&&m.labels==labels);
    c.learning=true;c.coolant.value=40;
    CHECK(replay_pick(&m,&c,&src)==4&&m.labels==labels);
    c.coolant.value=80;c.load.state=DIESEL_INVALID;
    CHECK(replay_pick(&m,&c,&src)==4&&m.labels==labels);
    c.load.state=DIESEL_VALID;c.rpm.start_ms=c.now_ms-2001;
    CHECK(replay_pick(&m,&c,&src)==4&&m.labels==labels);
    c=replay_standard(now+16000,100,0,true,"415E0000",8);
    c.load.state=DIESEL_INVALID;
    CHECK(replay_pick(&m,&c,&src)==0&&src==FUEL_PID&&!m.latest_label_positive);
    c=replay_standard(now+18000,100,0,true,"NO DATA",7);
    CHECK(replay_pick(&m,&c,&src)<0&&src==FUEL_NONE&&m.labels==labels);
    CHECK(rev_diesel_tail_pid(0x5e,true)&&rev_diesel_tail_pid(0x0d,true)&&!rev_diesel_tail_pid(0x5e,false));
    /* Long transaction, time wrap and reversed timestamps. */
    float v=-9;
    CHECK(rev_diesel_decode_pid(0x5e,8,"415E0050",&v)==DIESEL_VALID&&v==4);
    CHECK(rev_diesel_decode_pid(0x5e,-1,"NO DATA",&v)==DIESEL_INVALID);
    CHECK(rev_diesel_decode_pid(0x5e,7,"NO DATA",&v)==DIESEL_NO_DATA);
    CHECK(rev_diesel_decode_pid(0x5e,8,"415EFFFF",&v)==DIESEL_INVALID);
    CHECK(rev_diesel_decode_pid(0x0c,8,"410C1F40",&v)==DIESEL_VALID&&v==2000);
    diesel_read_t r={DIESEL_VALID,4,UINT32_MAX-200,100};
    CHECK(rev_diesel_read_fresh(&r,200,2000));
    CHECK(!rev_diesel_read_fresh(&r,99,2000));
    r.start_ms=300;r.end_ms=200;CHECK(!rev_diesel_read_fresh(&r,400,2000));
    printf("synthetic 5 s diagnostic delay: fresh RPM/rate pairs early=%u/24 tail=%u/24\n",early,tail);
}

/* Independent synthetic KWP payload generator, followed by the same strict
   ELM parser and configured formula/pattern decoder used in firmware. */
static diesel_read_t replay_custom(const custom_pid_t *pid,unsigned rpm,unsigned injection_cmg,unsigned fuel_clph,
                                    uint32_t start,uint32_t duration,bool malformed,bool clipped)
{
    diesel_read_t r={DIESEL_INVALID,0,start,start+duration};
    uint8_t bytes[26]={0x61,0};
    static const uint8_t g1[]={1,105,0,39,70,0,100,69,0,5,9,0,49,200,0,18,255,0,18,255,0,33,255,0};
    static const uint8_t g15[]={1,105,0,52,122,0,35,20,0,52,122,0,37,0,0,37,0,0,37,0,0,37,0,0};
    bool first=!strcmp(pid->cmd,"2101");
    bytes[1]=first?1:15;memcpy(bytes+2,first?g1:g15,24);
    bytes[4]=(uint8_t)(rpm*480u/10000u);
    unsigned q=first?injection_cmg*370u/10000u:fuel_clph*510u/10000u;
    bytes[first?7:10]=(uint8_t)(clipped||q>=255?255:q);
    if(malformed)bytes[3]^=1;
    char reply[256]="01A\n0:";
    size_t pos=strlen(reply);
    for(unsigned j=0;j<26;j++){
        if(j==6||j==13||j==20)pos+=(size_t)snprintf(reply+pos,sizeof reply-pos,"\n%u:",j==6?1:j==13?2:3);
        pos+=(size_t)snprintf(reply+pos,sizeof reply-pos," %02X",bytes[j]);
    }
    uint8_t b[24];
    if(elm_reply_data(reply,pid->prefix,pid->reply_bytes,b,sizeof b)==24&&
       custom_pid_decode(pid,b,sizeof b,&r.value))r.state=DIESEL_VALID;
    return r;
}

static diesel_cycle_t replay_proxy(const custom_pid_t *pids,uint32_t start,unsigned latency,unsigned rpm,
                                    unsigned iq,unsigned fuel,bool no_data)
{
    uint32_t t=start;
    diesel_cycle_t c={.active=true,.learning=true,.same_link=true,.pid_supported=false};
    c.request=replay_custom(&pids[2],rpm,iq,fuel,t,latency*3,false,false);t+=latency*3;
    c.proxy=replay_custom(&pids[0],rpm,iq,fuel,t,latency*3,false,false);t+=latency*3;
    if(no_data)c.proxy.state=DIESEL_NO_DATA;
    c.coolant=replay_pid(&t,latency,5,8,"410578");
    c.load=replay_pid(&t,latency,4,8,"410466");
    c.pedal=replay_pid(&t,latency,0x49,8,"414933");
    c.speed=replay_pid(&t,latency,0x0d,8,"410D3C");
    char reply[9];snprintf(reply,sizeof reply,"410C%04X",rpm*4);
    c.rpm=replay_pid(&t,latency,0x0c,8,reply);
    c.now_ms=t;
    return c;
}

static void test_diesel_cycle_drive(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n=custom_pids_load("../../examples/crafter-ba5176.diesel-learning.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n==3);if(n!=3)return;
    static rev_diesel_t m,reloaded;
    rev_diesel_init(&m);
    fuel_src_t src;
    uint32_t t=0;
    unsigned used=0,estimated=0,missing=0;
    double ae=0;
    econ_trip_t trip;econ_reset(&trip);
    diesel_trip_sample_t previous={0};
    /* Twenty-four chronological labels per each of three operating cells.
       Inject explicit no-data only after the fit is eligible. */
    for(unsigned j=0;j<96;j++,t+=3000){
        unsigned cell=j%3;
        unsigned rpm=1500+cell*500,iq=800+cell*600,fuel=300+cell*400;
        bool absent=j>=72;
        diesel_cycle_t c=replay_proxy(pids,t,80,rpm,iq,fuel,absent);
        float rate=replay_pick(&m,&c,&src);
        if(src==FUEL_DIESEL_ECU)used++;
        else if(src==FUEL_DIESEL_LEARNED){estimated++;ae+=fabs(rate-fuel*0.01);}
        else missing++;
        if(j<72)CHECK(src==FUEL_DIESEL_ECU);
        else CHECK(src==FUEL_DIESEL_LEARNED);
        rev_diesel_trip_step(&previous,&trip,c.now_ms,true,c.speed.value,rate);
    }
    CHECK(used==72&&estimated==24&&missing==0&&m.labels==72&&rev_diesel_ready_cells(&m)==3);
    CHECK(ae/estimated<0.11&&trip.km>0&&trip.litres>0);
    /* 260 ms adapter latency makes the paired acquisition too old: no labels. */
    diesel_cycle_t slow=replay_proxy(pids,t,260,2000,1400,700,false);
    unsigned before=m.labels;
    CHECK(replay_pick(&m,&slow,&src)<0&&m.labels==before);
    t+=5000;
    diesel_cycle_t bad=replay_proxy(pids,t,80,2000,1400,700,false);
    bad.proxy=replay_custom(&pids[0],2000,1400,700,t,100,true,false);
    CHECK(bad.proxy.state==DIESEL_INVALID&&replay_pick(&m,&bad,&src)<0&&m.labels==before);
    bad=replay_proxy(pids,t+3000,80,2000,1400,700,false);
    bad.proxy=replay_custom(&pids[0],2000,1400,700,t+3000,100,false,true);
    CHECK(bad.proxy.state==DIESEL_INVALID&&replay_pick(&m,&bad,&src)<0&&m.labels==before);
    /* Save/load exact profile-bound state, not synthetic weights in a firmware file. */
    rev_diesel_store_key_t base,key;
    CHECK(memory_key(&base));
    uint8_t bitmap[32];memcpy(bitmap,base.supported,32);bitmap[0x5e/8]=0;
    CHECK(rev_diesel_store_key_make(&key,base.vin,base.calids,base.cvns,base.count,'6',"7E0",4,
           REV_DIESEL_LABEL_ECU_PROXY,bitmap,&pids[0],&pids[2]));
    char dir[]="/tmp/ocm_cycle_XXXXXX";
    if(!mkdtemp(dir)){CHECK(false);return;}
    char path[REV_DIESEL_PATH_MAX],a[160],b[160];
    CHECK(rev_diesel_store_path(path,sizeof path,dir,&key));
    static rev_diesel_store_scratch_t disk;
    uint32_t generation=0,g=0;
    CHECK(rev_diesel_store_save(path,&key,&m,&disk,&generation)&&generation==1);
    CHECK(rev_diesel_store_load(path,&key,&reloaded,&disk,&g)==REV_DIESEL_STORE_LOADED&&g==1&&reloaded.labels==72);
    CHECK(rev_diesel_ready_cells(&reloaded)==0);
    t=1000;
    for(unsigned j=0;j<8;j++,t+=6000){
        diesel_cycle_t missing_row=replay_proxy(pids,t,80,2000,1400,700,true);
        CHECK(replay_pick(&reloaded,&missing_row,&src)<0&&src==FUEL_NONE);
        diesel_cycle_t good=replay_proxy(pids,t+3000,80,2000,1400,700,false);
        CHECK(replay_pick(&reloaded,&good,&src)>0&&src==FUEL_DIESEL_ECU);
    }
    diesel_cycle_t good=replay_proxy(pids,t,80,2000,1400,700,true);
    CHECK(replay_pick(&reloaded,&good,&src)>0&&src==FUEL_DIESEL_LEARNED);
    CHECK(reloaded.labels==80&&rev_diesel_ready_cells(&reloaded)==1);
    CHECK(rev_diesel_store_save(path,&key,&reloaded,&disk,&g)&&g==2);
    snprintf(a,sizeof a,"%s.a",path);snprintf(b,sizeof b,"%s.b",path);
    unlink(a);unlink(b);rmdir(dir);
    printf("synthetic proxy drive: %u direct ECU proxy, %u held-out fit, %u missing, fit MAE %.3f L/h; reloaded 72 labels, 8 fresh checks\n",
           used,estimated,missing,ae/estimated);
}

/* BA/5176 static support list: 51 and 5E absent, but 04,05,0C,0D,49
 * available. A manufacturer proxy/request pair is due only every fifth
 * cycle in this synthetic schedule. That is a cadence fixture, not a
 * claimed real adapter rate. The other cycles have only standard features. */
static void test_diesel_ba_poll_cadence(void)
{
    custom_pid_t pids[CUSTOM_PID_MAX];
    size_t n=custom_pids_load("../../examples/crafter-ba5176.diesel-learning.custom_pids.example.csv",pids,CUSTOM_PID_MAX);
    CHECK(n==3);if(n!=3)return;
    const char *replies[]={"4100983B8019","412030000001","4140008A0000"};
    const char *prefix[]={"4100","4120","4140"};
    uint8_t mask[32]={0};
    for(unsigned j=0;j<3;j++){
        uint8_t b[4];int k=elm_reply_data(replies[j],prefix[j],6,b,sizeof b);
        CHECK(k==4);if(k!=4)return;
        for(unsigned i=0;i<32;i++)if((b[i/8]>>(7-i%8))&1u){
            unsigned pid=32*j+1+i;mask[pid/8]|=(uint8_t)(1u<<(7-pid%8));
        }
    }
#define SUP(pid) ((mask[(pid)/8]>>(7-(pid)%8))&1u)
    CHECK(SUP(4)&&SUP(5)&&SUP(12)&&SUP(13)&&SUP(0x49)&&!SUP(0x51)&&!SUP(0x5E));
    rev_diesel_identity_t id;
    rev_diesel_identity_init(&id,custom_pid_diesel_profile(pids,n),SUP(0x51));
    CHECK(rev_diesel_identity_active(&id)&&rev_diesel_identity_suppressed(&id));
    static rev_diesel_t m;
    rev_diesel_init(&m);
    unsigned direct=0,fit=0,missing=0;
    for(unsigned j=0;j<140;j++){
        bool due=j%5==0;
        diesel_cycle_t c;
        if(due)c=replay_proxy(pids,j*3000,80,2000,1400,700,false);
        else{
            c=replay_standard(j*3000,80,0,true,"NO DATA",7);
            c.rate=(diesel_read_t){0}; /* unsupported, not an actual query */
        }
        c.active=rev_diesel_identity_active(&id);c.pid_supported=SUP(0x5E);
        unsigned labels=m.labels;fuel_src_t src;float rate=replay_pick(&m,&c,&src);
        if(due){CHECK(src==FUEL_DIESEL_ECU&&rate>0&&m.labels==labels+1);direct++;}
        else if(j>=(REV_DIESEL_TRAIN+REV_DIESEL_CHECK-1)*5){
            CHECK(src==FUEL_DIESEL_LEARNED&&fabsf(rate-7)<0.11f&&m.labels==labels);
            fit+=src==FUEL_DIESEL_LEARNED;
        }else{CHECK(src==FUEL_NONE&&m.labels==labels);missing+=src==FUEL_NONE;}
    }
    CHECK(direct==28&&fit==20&&missing==92&&m.labels==28&&rev_diesel_ready_cells(&m)==1);
    /* Preserve the alternative injection-only path on a car lacking load/pedal.
       Separate feature keys, no double training or invented features. */
    rev_diesel_init(&m);
    for(unsigned j=0;j<24;j++){
        diesel_cycle_t c=replay_proxy(pids,j*3000,80,2000,1400,700,false);
        c.load.state=c.pedal.state=DIESEL_UNREAD;
        fuel_src_t src;CHECK(replay_pick(&m,&c,&src)>0&&src==FUEL_DIESEL_ECU);
    }
    diesel_cycle_t c=replay_proxy(pids,72000,80,2000,1400,700,true);
    c.load.state=c.pedal.state=DIESEL_UNREAD;
    fuel_src_t src;CHECK(replay_pick(&m,&c,&src)>0&&src==FUEL_DIESEL_LEARNED);
    c.request.state=DIESEL_UNREAD;
    CHECK(replay_pick(&m,&c,&src)<0&&src==FUEL_NONE);
    printf("synthetic BA cadence: %u proxy, %u fit, %u pre-validation missing rows\n",direct,fit,missing);
#undef SUP
}

/* A learned cell is tied to the source even before the first label from
 * a newly selected source arrives. Missing data must not borrow a fit. */
static void test_diesel_source_transition(void)
{
    static rev_diesel_t m;
    rev_diesel_init(&m);
    fuel_src_t src;
    for(unsigned j=0;j<24;j++){
        diesel_cycle_t c=replay_standard(j*3000,100,0,true,"415E0050",8);
        CHECK(replay_pick(&m,&c,&src)==4&&src==FUEL_PID);
    }
    CHECK(m.source==REV_DIESEL_LABEL_PID&&rev_diesel_ready_cells(&m)==1);
    diesel_cycle_t c=replay_standard(72000,100,0,true,"NO DATA",7);
    CHECK(replay_pick(&m,&c,&src)==4&&src==FUEL_DIESEL_LEARNED);
    unsigned labels=m.labels;
    c=replay_standard(75000,100,0,true,"NO DATA",7);
    c.pid_supported=false;c.rate=(diesel_read_t){0};
    CHECK(replay_pick(&m,&c,&src)<0&&src==FUEL_NONE&&m.labels==labels);
    c=replay_standard(78000,100,0,true,"NO DATA",7);
    CHECK(replay_pick(&m,&c,&src)<0&&src==FUEL_NONE&&m.labels==labels);
    /* A real label from the newly selected source replaces the old
       cells; the old PID mean cannot answer its next missing sample. */
    c=replay_standard(81000,100,0,true,"NO DATA",7);
    c.pid_supported=false;c.rate=(diesel_read_t){0};
    c.proxy=(diesel_read_t){DIESEL_VALID,7,c.now_ms-100,c.now_ms};
    CHECK(replay_pick(&m,&c,&src)==7&&src==FUEL_DIESEL_ECU);
    CHECK(m.source==REV_DIESEL_LABEL_ECU_PROXY&&m.source_changes==1&&
          m.labels==labels+1&&rev_diesel_ready_cells(&m)==0);
    c=replay_standard(84000,100,0,true,"NO DATA",7);
    c.pid_supported=false;c.rate=(diesel_read_t){0};
    CHECK(replay_pick(&m,&c,&src)<0&&src==FUEL_NONE&&m.labels==labels+1);
}

static void test_diesel_trip_barriers(void)
{
    diesel_trip_sample_t p={0};
    econ_trip_t t;econ_reset(&t);
    rev_diesel_trip_step(&p,&t,0,true,60,4);
    rev_diesel_trip_step(&p,&t,1000,true,60,8);
    CHECK(fabs(t.km-60.0/3600)<1e-8&&fabs(t.litres-6.0/3600)<1e-8);
    double km=t.km,l=t.litres;
    rev_diesel_trip_step(&p,&t,2000,true,60,-1);
    rev_diesel_trip_step(&p,&t,3000,true,60,4);
    CHECK(t.km==km&&t.litres==l);
    rev_diesel_trip_step(&p,&t,15000,true,60,4);
    CHECK(t.km==km&&t.litres==l);
    rev_diesel_trip_step(&p,&t,16000,false,60,4);
    rev_diesel_trip_step(&p,&t,17000,true,60,4);
    CHECK(t.km==km&&t.litres==l);
    rev_diesel_trip_step(&p,&t,18000,true,60,4);
    CHECK(t.km>km&&t.litres>l);
}

static void test_diesel_cycle_stress(void)
{
    static rev_diesel_t m;
    rev_diesel_init(&m);
    unsigned direct=0,fit=0,missing=0,bad=0;
    uint32_t clock=UINT32_MAX-90000u;
    /* Deterministic cycling through known stationary conditions, diagnostic
       delays, short/no/invalid replies and explicit loss of link. */
    for(unsigned j=0;j<2400;j++){
        unsigned fault=j%100;
        uint32_t delay=j%11==0?5000:0;
        diesel_cycle_t c=replay_standard(clock,90,delay,true,"415E0050",8);
        if(fault>=80&&fault<88)c.rate.state=DIESEL_NO_DATA;
        if(fault==88)c.rate.state=DIESEL_INVALID;
        if(fault==89)c.rate.start_ms=c.now_ms-2001;
        if(fault==90)c.same_link=false;
        if(fault==91)c.active=false;
        if(fault==92)c.coolant.value=35;
        if(fault==93)c.rate.value=0;
        if(fault==94){c.rate.state=DIESEL_NO_DATA;c.load.state=DIESEL_INVALID;}
        if(fault==95){c.rate.state=DIESEL_NO_DATA;c.rpm.start_ms=c.now_ms-2001;}
        unsigned labels=m.labels;
        fuel_src_t src;float rate=replay_pick(&m,&c,&src);
        if(src==FUEL_PID)direct++;
        else if(src==FUEL_DIESEL_LEARNED)fit++;
        else if(src==FUEL_NONE)missing++;
        else bad++;
        if(src==FUEL_DIESEL_LEARNED){
            if(!(c.active&&c.same_link&&c.rate.state==DIESEL_NO_DATA&&
                 rev_diesel_read_fresh(&c.load,c.now_ms,2000)&&
                 rev_diesel_read_fresh(&c.rpm,c.now_ms,2000)&&
                 rate>0&&fabsf(rate-4)<0.02f&&m.labels==labels))bad++;
        }
        if(fault==88||fault==89||fault==90||fault==94||fault==95){
            if(src!=FUEL_NONE||m.labels!=labels)bad++;
        }
        if(fault==91||fault==92||fault==93){
            if(src!=FUEL_PID||(fault==93?rate!=0:rate!=4))bad++;
            if(fault!=93&&m.labels!=labels)bad++;
        }
        clock=c.now_ms+2100u;
    }
    CHECK(!bad&&direct+fit+missing==2400&&fit>0&&missing>=120);
    printf("synthetic 2400-cycle stress: PID=%u fit=%u missing=%u invariant violations=%u\n",
           direct,fit,missing,bad);
}
