/* MIT. Keep line sizes small enough for a bounded USB console parser. */
#include "vlinker_collect_wire.h"
#include <stdio.h>
#include <string.h>

uint32_t vcu_record_crc(const uint8_t *p,size_t n){
    if(!p||n<4)return 0;
    p+=n-4;
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static uint32_t crc32(const uint8_t *p,size_t n){
    uint32_t c=UINT32_MAX;
    for(size_t i=0;i<n;i++){
        c^=p[i];for(unsigned b=0;b<8;b++)c=(c>>1)^(0xedb88320u&(0u-(c&1u)));
    }
    return ~c;
}
bool vcu_emit(const uint8_t *p,size_t n,uint64_t token,vcu_line_fn send,void *ctx){
    if(!p||!send||!token||n<VCS_RECORD_HEADER+VCS_RECORD_ROUND+4u||n>VCS_RECORD_MAX||
       memcmp(p,"OCG2",4)||p[4]>1||!p[5]||p[5]>VLINKER_COLLECT_MAX_ROUNDS||p[6]||p[7]||
       n!=VCS_RECORD_HEADER+VCS_RECORD_ROUND*p[5]+4u||crc32(p,n-4)!=vcu_record_crc(p,n))return false;
    char line[VCU_LINE_MAX];
    int k=snprintf(line,sizeof line,"OCM_COLLECT_BEGIN %016llx %zu %08lx",
        (unsigned long long)token,n,(unsigned long)vcu_record_crc(p,n));
    if(k<0||(size_t)k>=sizeof line||!send(ctx,line))return false;
    static const char hex[]="0123456789abcdef";
    for(size_t off=0;off<n;){
        size_t count=n-off;if(count>VCU_CHUNK)count=VCU_CHUNK;
        k=snprintf(line,sizeof line,"OCM_COLLECT_CHUNK %016llx %zu ",(unsigned long long)token,off);
        if(k<0||(size_t)k+count*2>=sizeof line)return false;
        size_t a=(size_t)k;
        for(size_t i=0;i<count;i++){line[a++]=hex[p[off+i]>>4];line[a++]=hex[p[off+i]&15u];}
        line[a]=0;if(!send(ctx,line))return false;off+=count;
    }
    k=snprintf(line,sizeof line,"OCM_COLLECT_END %016llx",(unsigned long long)token);
    return k>=0&&(size_t)k<sizeof line&&send(ctx,line);
}
static bool hexn(const char *p,unsigned n,uint64_t *v){
    uint64_t x=0;
    for(unsigned i=0;i<n;i++){
        unsigned char c=(unsigned char)p[i];unsigned d;
        if(c>='0'&&c<='9')d=c-'0';
        else if(c>='a'&&c<='f')d=c-'a'+10u;
        else return false;
        x=(x<<4)|d;
    }
    *v=x;return true;
}
vcu_ack_t vcu_parse_ack(const char *s,uint64_t token,uint32_t crc){
    if(!s||!token)return VCU_ACK_INVALID;
    vcu_ack_t result;size_t prefix,len=strlen(s);
    if(len==30&&!memcmp(s,"CACK ",5)){prefix=5;result=VCU_ACK_OK;}
    else if(len==31&&!memcmp(s,"CNACK ",6)){prefix=6;result=VCU_ACK_FAIL;}
    else return VCU_ACK_INVALID;
    uint64_t t,c;
    if(s[prefix+16]!=' '||!hexn(s+prefix,16,&t)||!hexn(s+prefix+17,8,&c)||t!=token||c!=crc)
        return VCU_ACK_INVALID;
    return result;
}
