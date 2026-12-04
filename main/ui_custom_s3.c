#include "ui_custom_s3.h"
#include "econ.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

_Static_assert(CUSTOM_PID_MAX==sizeof(((obd_values_t *)0)->custom)/sizeof(float),"custom display capacity");
_Static_assert(CUSTOM_PID_MAX==8,"172x320 screen layout capacity");

static lv_obj_t *line(lv_obj_t *parent,const lv_font_t *font,uint32_t colour,int x,int y,int width,int height)
{
    lv_obj_t *label=lv_label_create(parent);
    lv_obj_set_style_text_font(label,font,0);
    lv_obj_set_style_text_color(label,lv_color_hex(colour),0);
    lv_obj_set_size(label,width,height);
    lv_obj_set_pos(label,x,y);
    lv_label_set_long_mode(label,LV_LABEL_LONG_DOT);
    lv_label_set_text(label,"");
    return label;
}
static void set_text(lv_obj_t *o,const char *s)
{
    if(strcmp(lv_label_get_text(o),s))lv_label_set_text(o,s);
}
static void set_colour(lv_obj_t *o,uint32_t colour)
{
    lv_color_t c=lv_color_hex(colour);
    if(lv_color_to_u32(lv_obj_get_style_text_color(o,0))!=lv_color_to_u32(c))
        lv_obj_set_style_text_color(o,c,0);
}
static void show(lv_obj_t *o,bool visible)
{
    if(visible){if(lv_obj_has_flag(o,LV_OBJ_FLAG_HIDDEN))lv_obj_remove_flag(o,LV_OBJ_FLAG_HIDDEN);}
    else if(!lv_obj_has_flag(o,LV_OBJ_FLAG_HIDDEN))lv_obj_add_flag(o,LV_OBJ_FLAG_HIDDEN);
}

void ui_custom_s3_build(ui_custom_s3_t *v,lv_obj_t *screen,uint32_t accent,uint32_t muted,uint32_t text)
{
    v->title=line(screen,&lv_font_montserrat_14,accent,8,4,156,18);
    set_text(v->title,"Custom readings");
    for(unsigned j=0;j<CUSTOM_PID_MAX;j++){
        int y=24+33*(int)j;
        v->name[j]=line(screen,&lv_font_montserrat_12,muted,8,y,156,15);
        v->value[j]=line(screen,&lv_font_montserrat_16,text,8,y+15,156,18);
        lv_obj_set_style_text_align(v->value[j],LV_TEXT_ALIGN_RIGHT,0);
        show(v->name[j],false);show(v->value[j],false);
    }
    v->note=line(screen,&lv_font_montserrat_12,muted,8,291,156,16);
    set_text(v->note,"Fuel: --");
}

bool ui_custom_s3_fuel_fresh(const obd_values_t *o,bool live,uint32_t now)
{
    return live&&o->fuel_src!=FUEL_NONE&&isfinite(o->fuel_lph_calc)&&o->fuel_lph_calc>=0&&
           now-o->fuel_at_ms<=UI_CUSTOM_MAX_AGE_MS;
}
static const char *fuel_caption(fuel_src_t s)
{
    switch(s){
        case FUEL_PID:return "Fuel: ECU PID";
        case FUEL_MAF:return "Fuel: MAF calc";
        case FUEL_MODEL:return "Fuel: model est";
        case FUEL_PHYS:return "Fuel: physics est";
        case FUEL_LEARNED:return "Fuel: learned est";
        case FUEL_INJECTION:return "Fuel: injection est";
        case FUEL_DIESEL_ECU:return "Fuel: ECU est";
        case FUEL_DIESEL_LEARNED:return "Fuel: diesel fit";
        default:return "Fuel: --";
    }
}
void ui_custom_s3_refresh(ui_custom_s3_t *v,const obd_values_t *o,bool live,uint32_t now,
                          uint32_t muted,uint32_t text,uint32_t estimate)
{
    for(unsigned j=0;j<CUSTOM_PID_MAX;j++){
        bool visible=j<o->custom_count;
        show(v->name[j],visible);show(v->value[j],visible);
        if(!visible)continue;
        char name[sizeof o->custom_name[0]+1];
        snprintf(name,sizeof name,"%.15s",o->custom_name[j]);
        set_text(v->name[j],name[0]?name:"Custom PID");
        bool valid=live&&(o->custom_valid&(1u<<j))&&isfinite(o->custom[j])&&
                   now-o->custom_at_ms[j]<=UI_CUSTOM_MAX_AGE_MS;
        char value[40];
        if(valid)snprintf(value,sizeof value,"%.4g%s%.7s",(double)o->custom[j],o->custom_unit[j][0]?" ":"",o->custom_unit[j]);
        else snprintf(value,sizeof value,"--");
        set_text(v->value[j],value);
        /* Candidate profile labels retain 'est'/'approx'; never infer a physical
           measurement merely from framing. Diesel custom values are amber. */
        set_colour(v->value[j],valid?(o->diesel_fuel?estimate:text):muted);
    }
    bool fresh=ui_custom_s3_fuel_fresh(o,live,now);
    set_text(v->note,fresh?fuel_caption((fuel_src_t)o->fuel_src):"Fuel: --");
    set_colour(v->note,fresh&&econ_src_is_estimate((fuel_src_t)o->fuel_src)?estimate:muted);
}
