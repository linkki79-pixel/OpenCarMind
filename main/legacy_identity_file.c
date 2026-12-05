#include "legacy_identity_file.h"
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#define PATH_CAP 128
typedef enum { READ_MISSING, READ_OK, READ_ERROR } read_result_t;
static bool path_for(char out[PATH_CAP],const char *dir,const char *name)
{
    int n=snprintf(out,PATH_CAP,"%s/%s",dir,name);
    return n>0&&n<PATH_CAP;
}
static read_result_t read_record(const char *path,char *record,size_t cap,size_t *len)
{
    FILE *f=fopen(path,"rb");
    if(!f)return errno==ENOENT?READ_MISSING:READ_ERROR;
    *len=fread(record,1,cap,f);
    bool ok=*len<cap&&feof(f)&&!ferror(f);
    if(fclose(f)!=0)ok=false;
    return ok?READ_OK:READ_ERROR;
}
static bool marker_matches(const char *record,size_t len)
{
    static const char marker[]="OCM-LEGACY-CAPTURE-1";
    if(len&&record[len-1]=='\n'){len--;if(len&&record[len-1]=='\r')len--;}
    return len==sizeof marker-1&&!memcmp(record,marker,len);
}
legacy_id_file_result_t legacy_identity_file(const char *dir,const elm_vehicle_identity_t *id,
    elm_identity_result_t result,char protocol,const char *header)
{
    char expected[ELM_LEGACY_PIN_MAX],record[ELM_LEGACY_PIN_MAX],path[PATH_CAP];
    int n=elm_legacy_identity_format(id,result,protocol,header,expected,sizeof expected);
    if(n<0)return LEGACY_ID_NO_MATCH;
    if(!dir||!*dir||!path_for(path,dir,"diesel_legacy_id.txt"))return LEGACY_ID_IO_ERROR;
    size_t len=0;
    read_result_t read=read_record(path,record,sizeof record,&len);
    if(read==READ_OK)return elm_legacy_identity_matches(id,result,protocol,header,record,len)?
        LEGACY_ID_MATCH:LEGACY_ID_NO_MATCH;
    if(read!=READ_MISSING)return LEGACY_ID_IO_ERROR;
    if(!path_for(path,dir,"diesel_legacy_capture.txt"))return LEGACY_ID_IO_ERROR;
    read=read_record(path,record,sizeof record,&len);
    if(read==READ_ERROR)return LEGACY_ID_IO_ERROR;
    if(read!=READ_OK||!marker_matches(record,len))return LEGACY_ID_NO_MATCH;
    if(!path_for(path,dir,"diesel_legacy_candidate.txt"))return LEGACY_ID_IO_ERROR;
    /* Preserve prior capture, including incomplete files. No replacement,
       no promotion to pin, no candidate read into the authorization path. */
    int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);
    if(fd<0)return errno==EEXIST?LEGACY_ID_CANDIDATE_PRESENT:LEGACY_ID_IO_ERROR;
    expected[n++]='\n';
    bool ok=write(fd,expected,(size_t)n)==n;
    if(fsync(fd)!=0)ok=false;
    if(close(fd)!=0)ok=false;
    if(!ok)return LEGACY_ID_IO_ERROR;
    read=read_record(path,record,sizeof record,&len);
    if(read!=READ_OK||len!=(size_t)n||memcmp(record,expected,len))return LEGACY_ID_IO_ERROR;
    return LEGACY_ID_CANDIDATE_WRITTEN;
}
