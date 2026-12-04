#include "rev_diesel_store.h"
#include "rev_state.h"
#include "econ.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <math.h>
#include <stddef.h>
#include <ctype.h>

/* All persistent integers and IEEE floats use the little-endian host/ESP
 * representation. Assert layout and store format explicitly; bump version on
 * changes to cell semantics or bin/validation rules. */
_Static_assert(sizeof(float)==4 && sizeof(uint32_t)==4,"diesel checkpoint scalar format");
_Static_assert(sizeof(rev_diesel_saved_cell_t)==36,"diesel cell layout");
_Static_assert(sizeof(rev_diesel_checkpoint_t)==2328,"diesel checkpoint layout");
_Static_assert(sizeof(rev_diesel_role_key_t)==239,"diesel role key layout");
_Static_assert(sizeof(rev_diesel_store_key_t)==614,"diesel identity layout");
_Static_assert(offsetof(rev_diesel_store_record_t,checkpoint)==632,"diesel record layout");
_Static_assert(sizeof(rev_diesel_store_record_t)==2960,"diesel record size");

static bool vin_valid(const uint8_t vin[17])
{
    bool varied=false;
    for(unsigned j=0;j<17;j++){
        unsigned c=vin[j];
        if(!((c>='0'&&c<='9')||(c>='A'&&c<='Z'&&c!='I'&&c!='O'&&c!='Q')))return false;
        if(c!=vin[0])varied=true;
    }
    return varied;
}
static bool calid_valid(const uint8_t *p)
{
    bool alnum=false,ended=false;
    for(unsigned j=0;j<16;j++){
        unsigned c=p[j];
        if(c==0){ended=true;continue;}
        if(ended || c<32 || c>126)return false;
        if((c>='0'&&c<='9')||(c>='A'&&c<='Z')||(c>='a'&&c<='z'))alnum=true;
    }
    return alnum;
}
static bool cvn_valid(const uint8_t *p)
{
    bool nonzero=false,nonff=false;
    for(unsigned j=0;j<4;j++){nonzero|=p[j]!=0;nonff|=p[j]!=255;}
    return nonzero&&nonff;
}
static bool zero_bytes(const void *p,size_t n)
{
    const uint8_t *b=p;
    while(n--)if(*b++)return false;
    return true;
}
static bool supported(const uint8_t *p,unsigned pid){return (p[pid/8]>>(7-pid%8))&1u;}

static bool text_copy(char *out,size_t cap,const char *in,size_t input_cap)
{
    const char *end=memchr(in,0,input_cap);
    if(!end || (size_t)(end-in)>=cap)return false;
    memcpy(out,in,(size_t)(end-in));
    return true; /* all destination bytes pre-zeroed */
}
static bool role_key(rev_diesel_role_key_t *out,const custom_pid_t *in,custom_diesel_role_t role)
{
    memset(out,0,sizeof *out);
    if(!in)return true;
    if(in->diesel_role!=role||in->diesel_cylinders||!in->reply_bytes||!in->reply_header[0]||
       !in->reply_pattern[0])return false;
#define COPY(f) if(!text_copy(out->f,sizeof out->f,in->f,sizeof in->f))return false
    COPY(cmd);COPY(prefix);COPY(unit);COPY(formula);COPY(header);COPY(reply_pattern);COPY(reply_header);
#undef COPY
    out->reply_bytes=in->reply_bytes;out->role=(uint8_t)role;
    return true;
}
static bool role_valid(const rev_diesel_role_key_t *r,unsigned role,const uint8_t header[3])
{
    if(!r->role)return zero_bytes(r,sizeof *r);
    if(r->role!=role)return false;
    const char *fields[]={r->cmd,r->prefix,r->unit,r->formula,r->header,r->reply_pattern,r->reply_header};
    const size_t caps[]={sizeof r->cmd,sizeof r->prefix,sizeof r->unit,sizeof r->formula,
        sizeof r->header,sizeof r->reply_pattern,sizeof r->reply_header};
    for(unsigned j=0;j<sizeof caps/sizeof caps[0];j++){
        const char *end=memchr(fields[j],0,caps[j]);
        if(!end||end==fields[j]||!zero_bytes(end,caps[j]-(size_t)(end-fields[j])))return false;
    }
    size_t n=strlen(r->cmd);
    if(!((n==4&&!memcmp(r->cmd,"21",2))||(n==6&&!memcmp(r->cmd,"22",2)))||
       strlen(r->prefix)!=n||memcmp(r->prefix+2,r->cmd+2,n-2)||
       memcmp(r->prefix,n==4?"61":"62",2))return false;
    for(size_t j=0;j<n;j++)if(!isxdigit((unsigned char)r->cmd[j]))return false;
    if(strcmp(r->unit,role==CUSTOM_DIESEL_FUEL_PROXY?"L/h":"mg/cyc"))return false;
    if(strlen(r->header)!=3||memcmp(r->header,header,3)||strlen(r->reply_header)!=3||
       r->reply_header[0]!='7'||r->reply_header[1]!='E')return false;
    char expected=(char)('8'+(header[2]-'0'));
    if(expected>'9')expected=(char)('A'+expected-'9'-1);
    if(r->reply_header[2]!=expected)return false;
    return r->reply_bytes>n/2 && custom_pid_pattern_valid(r->reply_pattern,r->reply_bytes-n/2);
}

bool rev_diesel_store_key_valid(const rev_diesel_store_key_t *k)
{
    if(!k || !vin_valid(k->vin)||k->count<1||k->count>REV_DIESEL_ID_ITEMS ||
       (k->protocol!='6'&&k->protocol!='8')||k->header[0]!='7'||k->header[1]!='E'||
       k->header[2]<'0'||k->header[2]>'7'||
       (k->fuel_type!=0&&!econ_is_diesel(k->fuel_type)))return false;
    for(unsigned j=0;j<k->count;j++)
        if(!calid_valid(k->calids+16*j)||!cvn_valid(k->cvns+4*j))return false;
    if(!zero_bytes(k->calids+16*k->count,sizeof k->calids-16*k->count)||
       !zero_bytes(k->cvns+4*k->count,sizeof k->cvns-4*k->count))return false;
    if(!supported(k->supported,0x0C))return false;
    if(k->source==REV_DIESEL_LABEL_PID){
        if(!supported(k->supported,0x5E))return false;
    }else if(k->source==REV_DIESEL_LABEL_ECU_PROXY){
        if(supported(k->supported,0x5E)||k->proxy.role!=CUSTOM_DIESEL_FUEL_PROXY)return false;
    }else return false;
    return role_valid(&k->proxy,CUSTOM_DIESEL_FUEL_PROXY,k->header)&&
           role_valid(&k->request,CUSTOM_DIESEL_INJ_REQUEST,k->header);
}

bool rev_diesel_store_key_make(rev_diesel_store_key_t *out,const uint8_t vin[17],
    const uint8_t *calids,const uint8_t *cvns,unsigned count,char protocol,
    const char *header,int fuel_type,rev_diesel_label_t source,const uint8_t bitmap[32],
    const custom_pid_t *proxy,const custom_pid_t *request)
{
    if(!out||!vin||!calids||!cvns||count<1||count>REV_DIESEL_ID_ITEMS||!header||
       strlen(header)!=3||!bitmap||fuel_type<0||fuel_type>255)return false;
    memset(out,0,sizeof *out);
    memcpy(out->vin,vin,17);memcpy(out->calids,calids,16*count);memcpy(out->cvns,cvns,4*count);
    out->count=(uint8_t)count;out->protocol=(uint8_t)protocol;memcpy(out->header,header,3);
    out->fuel_type=(uint8_t)fuel_type;out->source=(uint8_t)source;memcpy(out->supported,bitmap,32);
    return role_key(&out->proxy,proxy,CUSTOM_DIESEL_FUEL_PROXY)&&
           role_key(&out->request,request,CUSTOM_DIESEL_INJ_REQUEST)&&rev_diesel_store_key_valid(out);
}

bool rev_diesel_store_path(char *out,size_t cap,const char *directory,const rev_diesel_store_key_t *key)
{
    if(!out||!cap||!directory||!rev_diesel_store_key_valid(key))return false;
    int n=snprintf(out,cap,"%s/rev_d_%.17s_%08lx",directory,(const char*)key->vin,
                   (unsigned long)rev_crc32(0,key,sizeof *key));
    return n>0&&(size_t)n<cap&&(size_t)n+3<REV_DIESEL_PATH_MAX;
}

typedef enum { SLOT_MISSING,SLOT_BAD,SLOT_VALID,SLOT_FOREIGN,SLOT_IO } slot_state_t;
typedef struct { slot_state_t status;uint32_t generation; } slot_info_t;
static bool slot_path(char *out,size_t cap,const char *base,int slot)
{
    if(!base||!base[0])return false;
    int n=snprintf(out,cap,"%s.%c",base,'a'+slot);
    return n>0&&(size_t)n<cap;
}
static slot_info_t read_slot(const char *path,const rev_diesel_store_key_t *key,rev_diesel_store_record_t *r)
{
    slot_info_t s={SLOT_BAD,0};
    FILE *f=fopen(path,"rb");
    if(!f){s.status=errno==ENOENT?SLOT_MISSING:SLOT_IO;return s;}
    /* A recognizable but different version is preserved, not treated as an
       ordinary torn write. A complete foreign identity is likewise preserved. */
    uint8_t first[8];
    size_t n=fread(first,1,sizeof first,f);
    if(n==sizeof first && !memcmp(first,"DSLM",4)){
        uint32_t v;memcpy(&v,first+4,4);
        if(v!=REV_DIESEL_STORE_VERSION){fclose(f);s.status=SLOT_FOREIGN;return s;}
    }
    if(fseek(f,0,SEEK_SET)!=0){fclose(f);s.status=SLOT_IO;return s;}
    uint32_t stored=0;
    bool ok=fread(r,1,sizeof *r,f)==sizeof *r && fread(&stored,1,4,f)==4 && fgetc(f)==EOF;
    if(ferror(f)){fclose(f);s.status=SLOT_IO;return s;}
    if(fclose(f)!=0){s.status=SLOT_IO;return s;}
    if(!ok||memcmp(r->magic,"DSLM",4)||r->version!=REV_DIESEL_STORE_VERSION||
       r->payload_size!=sizeof r->checkpoint||!r->generation||
       stored!=rev_crc32(0,r,sizeof *r))return s;
    if(memcmp(&r->key,key,sizeof *key)){s.status=SLOT_FOREIGN;return s;}
    if(!zero_bytes(r->reserved,sizeof r->reserved)||r->checkpoint.source!=key->source||
       !rev_diesel_checkpoint_valid(&r->checkpoint))return s;
    s.status=SLOT_VALID;s.generation=r->generation;return s;
}

static bool scan(const char *base,const rev_diesel_store_key_t *key,rev_diesel_store_scratch_t *scratch,
                 slot_info_t slots[2],char paths[2][REV_DIESEL_PATH_MAX])
{
    if(!scratch||!rev_diesel_store_key_valid(key))return false;
    for(int j=0;j<2;j++){
        if(!slot_path(paths[j],sizeof paths[j],base,j))return false;
        slots[j]=read_slot(paths[j],key,&scratch->slot);
    }
    return true;
}
static int newest(const slot_info_t s[2])
{
    if(s[0].status==SLOT_VALID && s[1].status==SLOT_VALID){
        if(s[0].generation==s[1].generation)return -2; /* ambiguous history */
        return s[0].generation>s[1].generation?0:1;
    }
    if(s[0].status==SLOT_VALID)return 0;
    if(s[1].status==SLOT_VALID)return 1;
    return -1;
}

rev_diesel_store_result_t rev_diesel_store_load(const char *base,const rev_diesel_store_key_t *key,
    rev_diesel_t *model,rev_diesel_store_scratch_t *scratch,uint32_t *generation)
{
    slot_info_t slots[2];char paths[2][REV_DIESEL_PATH_MAX];
    if(!model||!generation||!scan(base,key,scratch,slots,paths))return REV_DIESEL_STORE_BLOCKED;
    if(slots[0].status==SLOT_FOREIGN||slots[1].status==SLOT_FOREIGN)return REV_DIESEL_STORE_BLOCKED;
    if(slots[0].status==SLOT_IO||slots[1].status==SLOT_IO)return REV_DIESEL_STORE_IO;
    int best=newest(slots);
    if(best==-2)return REV_DIESEL_STORE_BLOCKED;
    if(best<0){
        /* Interrupted first write: an empty second slot is still available.
           Keep the bad record until a complete new checkpoint exists. */
        return slots[0].status==SLOT_MISSING||slots[1].status==SLOT_MISSING?
               REV_DIESEL_STORE_EMPTY:REV_DIESEL_STORE_BLOCKED;
    }
    slot_info_t verified=read_slot(paths[best],key,&scratch->slot);
    if(verified.status!=SLOT_VALID||verified.generation!=slots[best].generation||
       !rev_diesel_checkpoint_restore(model,&scratch->slot.checkpoint))return REV_DIESEL_STORE_BLOCKED;
    *generation=verified.generation;
    return slots[1-best].status==SLOT_BAD?REV_DIESEL_STORE_RECOVERED:REV_DIESEL_STORE_LOADED;
}

bool rev_diesel_store_save(const char *base,const rev_diesel_store_key_t *key,const rev_diesel_t *model,
    rev_diesel_store_scratch_t *scratch,uint32_t *generation)
{
    slot_info_t slots[2];char paths[2][REV_DIESEL_PATH_MAX];
    if(!model||!generation||!scan(base,key,scratch,slots,paths)||model->source!=key->source)return false;
    if(slots[0].status==SLOT_FOREIGN||slots[1].status==SLOT_FOREIGN||
       slots[0].status==SLOT_IO||slots[1].status==SLOT_IO)return false;
    int best=newest(slots);
    if(best==-2 || (best<0&&slots[0].status!=SLOT_MISSING&&slots[1].status!=SLOT_MISSING))return false;
    uint32_t prev=best<0?0:slots[best].generation;
    if(prev!=*generation || prev==UINT32_MAX)return false; /* stale writer or exhausted sequence */
    rev_diesel_store_record_t *r=&scratch->slot;
    memset(r,0,sizeof *r);memcpy(r->magic,"DSLM",4);
    r->version=REV_DIESEL_STORE_VERSION;r->payload_size=sizeof r->checkpoint;
    r->generation=prev+1;r->key=*key;
    if(!rev_diesel_checkpoint_export(model,&r->checkpoint))return false;
    uint32_t crc=rev_crc32(0,r,sizeof *r);
    int target=best<0?(slots[0].status==SLOT_MISSING?0:1):1-best;
    FILE *f=fopen(paths[target],"wb");
    if(!f)return false;
    bool ok=fwrite(r,1,sizeof *r,f)==sizeof *r&&fwrite(&crc,1,4,f)==4;
    if(fflush(f)!=0)ok=false;
    if(fsync(fileno(f))!=0)ok=false;
    if(fclose(f)!=0)ok=false;
    if(!ok)return false; /* never delete or touch the other slot */
    slot_info_t verified=read_slot(paths[target],key,r);
    if(verified.status!=SLOT_VALID||verified.generation!=prev+1||
       rev_crc32(0,r,sizeof *r)!=crc)return false;
    *generation=verified.generation;return true;
}
