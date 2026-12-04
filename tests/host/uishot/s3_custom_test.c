/* The actual S3 display source and custom view, running with LVGL on a host.
 * Only panel/transport/data dependencies are stubs. All readings synthetic. */
#include "sdkconfig.h"
#undef CONFIG_IDF_TARGET_ESP32S31
#define CONFIG_IDF_TARGET_ESP32S31 0
#define CONFIG_IDF_TARGET_ESP32S3 1
#undef CONFIG_OCM_NAND_LOGS
#define CONFIG_OCM_NAND_LOGS 0
#undef CARMIND_VERSION
#define CARMIND_VERSION "2.5.1b"
#undef CARMIND_VERSION_HAS_NAME
#define CARMIND_VERSION_HAS_NAME 0
#include "../../../main/display.c"
#include "src/misc/lv_text_private.h"
#include <stdlib.h>
#include <unistd.h>

static int checks,fails;
#define CHECK(x) do{checks++;if(!(x)){fails++;fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);}}while(0)
static app_status_t fixture;
static remote_config_t cfg={.backlight_pct=50,.theme_mode=1};
static uint32_t now_ms=20000;
static uint16_t frame[172*320],draw[172*24];

int64_t esp_timer_get_time(void){return (int64_t)now_ms*1000;}
void status_get(app_status_t *out){*out=fixture;}
const remote_config_t *remote_config_get(void){return &cfg;}
void rev_get_status(rev_status_t *out){memset(out,0,sizeof *out);out->cal=1;out->life_l=123.4;out->life_km=1000;}
void ml_get_stats(ml_stats_t *out){memset(out,0,sizeof *out);out->last_class=-1;}
int ml_get_last_probs(float *out,int max){(void)out;(void)max;return 0;}
int sched_get_stats(sched_stats_t *out,int max){(void)out;(void)max;return 0;}
void sched_get_system(sched_system_t *out){memset(out,0,sizeof *out);out->schedulable=true;}
bool sdlog_ok(void){return true;}
bool sdlog_saved(void){return true;}
int64_t sdlog_ms_since_write(void){return 999999;}
bool uploader_busy(void){return false;}
sys_mode_t sys_mode_get(void){return MODE_DRIVE;}
void sys_event(event_level_t level,const char *fmt,...){(void)level;(void)fmt;}
void vTaskDelay(TickType_t t){(void)t;}
esp_err_t spi_bus_initialize(spi_host_device_t h,const spi_bus_config_t *c,int d){(void)h;(void)c;(void)d;return ESP_OK;}
esp_err_t esp_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t b,const esp_lcd_panel_io_spi_config_t *c,esp_lcd_panel_io_handle_t *io)
{(void)b;(void)c;*io=NULL;return ESP_OK;}
esp_err_t esp_lcd_panel_reset(esp_lcd_panel_handle_t p){(void)p;return ESP_OK;}
esp_err_t esp_lcd_panel_init(esp_lcd_panel_handle_t p){(void)p;return ESP_OK;}
esp_err_t esp_lcd_panel_disp_on_off(esp_lcd_panel_handle_t p,bool on){(void)p;(void)on;return ESP_OK;}
esp_err_t lvgl_port_init(const lvgl_port_cfg_t *c){(void)c;return ESP_OK;}
bool lvgl_port_lock(uint32_t ms){(void)ms;return true;}
void lvgl_port_unlock(void){}
static void flush(lv_display_t *d,const lv_area_t *a,uint8_t *px)
{
    const uint16_t *p=(const uint16_t *)px;
    int w=lv_area_get_width(a);
    for(int y=a->y1;y<=a->y2;y++)for(int x=a->x1;x<=a->x2;x++)
        if(x>=0&&x<172&&y>=0&&y<320)frame[y*172+x]=p[(y-a->y1)*w+(x-a->x1)];
    lv_display_flush_ready(d);
}
void *lvgl_port_add_disp(const lvgl_port_display_cfg_t *c)
{
    CHECK(c->hres==172&&c->vres==320);
    lv_display_t *d=lv_display_create(c->hres,c->vres);
    lv_display_set_color_format(d,LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(d,draw,NULL,sizeof draw,LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d,flush);
    lv_display_set_theme(d,lv_theme_default_init(d,lv_color_hex(0x2196F3),lv_color_hex(0xF44336),false,&lv_font_montserrat_14));
    fprintf(stderr,"S3 host: display and theme created\n");
    return d;
}
static void render(void){lv_tick_inc(100);refresh_cb(NULL);lv_refr_now(NULL);}
static void page(int expected)
{
    display_next_page();render();
    CHECK(display_current_page()==expected);
    CHECK(lv_screen_active()==s_screens[expected]);
    for(int j=0;j<N_PAGES;j++){
        CHECK(lv_obj_has_flag(dots[j],LV_OBJ_FLAG_HIDDEN)==(j>=s_page_count));
        if(j>=s_page_count)continue;
        lv_obj_update_layout(lv_layer_top());
        lv_area_t r;lv_obj_get_coords(dots[j],&r);
        CHECK(r.x1==158-(s_page_count-1-j)*10&&r.y1==308&&r.x2==r.x1+5&&r.y2==313);
        CHECK(lv_color_to_u32(lv_obj_get_style_bg_color(dots[j],0))==
              lv_color_to_u32(lv_color_hex(j==expected?C_TEXT:C_BORDER)));
    }
}
static void check_line(lv_obj_t *o,const char *expected)
{
    lv_obj_update_layout(lv_screen_active());
    const char *s=lv_label_get_text(o);
    CHECK(!strcmp(s,expected));
    const lv_font_t *font=lv_obj_get_style_text_font(o,0);
    lv_text_attributes_t a;lv_text_attributes_init(&a);
    a.letter_space=lv_obj_get_style_text_letter_space(o,0);
    int w=lv_text_get_width(expected,strlen(expected),font,&a);
    if(w>lv_obj_get_content_width(o)||font->line_height>lv_obj_get_content_height(o))
        fprintf(stderr,"text fit '%s' width=%d/%d height=%d/%d\n",expected,w,(int)lv_obj_get_content_width(o),font->line_height,(int)lv_obj_get_content_height(o));
    CHECK(w<=lv_obj_get_content_width(o));
    CHECK(font->line_height<=lv_obj_get_content_height(o));
    lv_area_t r;lv_obj_get_coords(o,&r);
    CHECK(r.x1>=0&&r.x2<172&&r.y1>=0&&r.y2<308);
}
static void ppm(const char *path)
{
    FILE *f=fopen(path,"wb");if(!f){perror(path);exit(2);}
    fprintf(f,"P6\n172 320\n255\n");
    for(unsigned j=0;j<172u*320;j++){
        uint16_t c=frame[j];
        unsigned char rgb[]={((c>>11)&31)*255/31,((c>>5)&63)*255/63,(c&31)*255/31};
        fwrite(rgb,1,3,f);
    }
    fclose(f);
}
static void profile(const char *path,unsigned variant)
{
    static const float cases[]={-320,0,2550,0.005f,1735,930,-40,4.123f};
    custom_pid_t p[CUSTOM_PID_MAX];
    size_t n=custom_pids_load(path,p,CUSTOM_PID_MAX);
    CHECK(n>0&&n<=CUSTOM_PID_MAX);
    fixture.obd.custom_count=n;fixture.obd.custom_valid=(uint8_t)((1u<<n)-1);
    fixture.obd.diesel_fuel=true;
    for(unsigned j=0;j<n;j++){
        snprintf(fixture.obd.custom_name[j],16,"%s",p[j].name);
        snprintf(fixture.obd.custom_unit[j],8,"%s",p[j].unit);
        fixture.obd.custom[j]=cases[(j+variant)%8];fixture.obd.custom_at_ms[j]=now_ms;
    }
    render();
    CHECK(s_page_count==6);
    for(unsigned j=0;j<8;j++){
        bool visible=j<n;
        CHECK(lv_obj_has_flag(s_custom_view.name[j],LV_OBJ_FLAG_HIDDEN)!=visible);
        CHECK(lv_obj_has_flag(s_custom_view.value[j],LV_OBJ_FLAG_HIDDEN)!=visible);
        if(!visible)continue;
        char value[40];snprintf(value,sizeof value,"%.4g%s%s",(double)fixture.obd.custom[j],p[j].unit[0]?" ":"",p[j].unit);
        check_line(s_custom_view.name[j],p[j].name);
        check_line(s_custom_view.value[j],value);
        lv_area_t a,b;lv_obj_get_coords(s_custom_view.name[j],&a);lv_obj_get_coords(s_custom_view.value[j],&b);
        CHECK(a.y2<b.y1);
        if(j+1<n){lv_area_t c;lv_obj_get_coords(s_custom_view.name[j+1],&c);CHECK(b.y2<c.y1);}
    }
    check_line(s_custom_view.title,"Custom readings");
    check_line(s_custom_view.note,"Fuel: ECU est");
}
int main(int argc,char **argv)
{
    alarm(60);
    lv_init();
    fprintf(stderr,"S3 host: LVGL initialized\n");
    fixture.ble=BLE_ST_LOGGING;fixture.sd_mounted=true;fixture.obd.fuel_lph_calc=-1;
    fixture.obd.econ_inst_kpl=fixture.obd.econ_trip_kpl=-1;fixture.chip_temp_c=NAN;
    if(display_init()!=ESP_OK)return 2;
    fprintf(stderr,"S3 host: all screens built\n");
    render();
    fprintf(stderr,"S3 host: first frame rendered\n");
    CHECK(s_page_count==5);
    for(int j=1;j<=5;j++)page(j%5);
    fixture.obd.custom_count=8;fixture.obd.fuel_src=FUEL_DIESEL_ECU;
    fixture.obd.fuel_lph_calc=6.4f;fixture.obd.fuel_at_ms=now_ms;render();
    for(int j=1;j<=5;j++)page(j);
    const char *profiles[]={
        "../../examples/crafter-ba5176.custom_pids.example.csv",
        "../../examples/crafter-ba5176.capture.custom_pids.example.csv",
        "../../examples/crafter-ba5176.diesel-learning.custom_pids.example.csv",
        "../../examples/crafter-ba5176.engine-load.custom_pids.example.csv",
        "../../examples/crafter-ba5176.engine.custom_pids.example.csv",
        "../../examples/crafter-ba5176.regen.custom_pids.example.csv",
        "../../examples/crafter-ba5176.thermal.custom_pids.example.csv",
        "../../examples/crafter-ba5176.dashboard.custom_pids.example.csv"};
    for(int theme=1;theme<=2;theme++){
        cfg.theme_mode=theme;
        for(unsigned j=0;j<sizeof profiles/sizeof profiles[0];j++)
            for(unsigned k=0;k<8;k++)profile(profiles[j],k);
        if(argc>1){
            /* Synthetic dashboard preview: order from the display profile. */
            profile(profiles[7],0);
            float demo[]={43.2f,128.45f,18.75f,366,125,6.4f,0.796f,853.7f};
            memcpy(fixture.obd.custom,demo,sizeof demo);
            render();check_line(s_custom_view.name[6],"Boost rel est");check_line(s_custom_view.value[6],"0.796 bar");
            fixture.obd.fuel_src=FUEL_NONE;fixture.obd.fuel_lph_calc=-1;render();
            char path[256];snprintf(path,sizeof path,"%s/custom-s3-%s.ppm",argv[1],theme==1?"dark":"light");ppm(path);
            fixture.obd.fuel_src=FUEL_DIESEL_ECU;fixture.obd.fuel_lph_calc=6.4f;
        }
    }
    fixture.obd.custom_valid=0xff;fixture.obd.custom[0]=0;
    fixture.obd.custom[1]=NAN;fixture.obd.custom[2]=INFINITY;
    fixture.obd.custom_at_ms[3]=now_ms-UI_CUSTOM_MAX_AGE_MS-1;
    render();check_line(s_custom_view.value[0],"0 %");
    for(int j=1;j<=3;j++)check_line(s_custom_view.value[j],"--");
    fixture.obd.custom_valid&=~1u;render();check_line(s_custom_view.value[0],"--");
    fixture.obd.custom_valid=1;fixture.obd.custom_at_ms[0]=UINT32_MAX-100;
    fixture.obd.fuel_at_ms=UINT32_MAX-100;now_ms=100;render();
    check_line(s_custom_view.value[0],"0 %");check_line(s_custom_view.note,"Fuel: ECU est");
    fixture.obd.fuel_src=FUEL_DIESEL_LEARNED;render();check_line(s_custom_view.note,"Fuel: diesel fit");
    fixture.obd.fuel_src=FUEL_INJECTION;render();check_line(s_custom_view.note,"Fuel: injection est");
    fixture.obd.fuel_src=FUEL_PID;render();check_line(s_custom_view.note,"Fuel: ECU PID");
    now_ms=UI_CUSTOM_MAX_AGE_MS-101;render();check_line(s_custom_view.note,"Fuel: ECU PID");
    now_ms++;render();check_line(s_custom_view.note,"Fuel: --");
    fixture.obd.fuel_at_ms=now_ms;fixture.obd.custom_at_ms[0]=now_ms;
    fixture.ble=BLE_ST_ELM_INIT;render();
    for(int j=0;j<8;j++)check_line(s_custom_view.value[j],"--");
    check_line(s_custom_view.note,"Fuel: --");
    fixture.ble=BLE_ST_LOGGING;fixture.obd.custom_count=0;render();
    CHECK(s_page_count==5&&s_page==0&&lv_screen_active()==scr0);
    for(int j=1;j<=5;j++)page(j%5);
    lv_mem_monitor_t m;lv_mem_monitor(&m);
    printf("S3 custom UI: %d checks, %d failures; host LVGL pool %u/%u bytes used, max %u\n",checks,fails,
           (unsigned)(m.total_size-m.free_size),(unsigned)m.total_size,(unsigned)m.max_used);
    return fails?1:0;
}
