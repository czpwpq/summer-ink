"""Run actual SMB wait/cancellation code against stalled and streaming sockets."""
from pathlib import Path
import subprocess,sys,tempfile
root=Path(__file__).resolve().parents[1]
source=(root/'components/libsmb2/lib/sync.c').read_text(encoding='utf-8')
def function(marker):
    start=source.index(marker);brace=source.index('{',start);depth=1;end=brace+1
    while depth:
        if source[end]=='{':depth+=1
        if source[end]=='}':depth-=1
        end+=1
    return source[start:end]
stub=r'''
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <time.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"SMB wait failed %d: %s\n",__LINE__,#x);exit(1);}}while(0)
typedef uint32_t TickType_t;
#define pdMS_TO_TICKS(x) (x)
#define SMB2_VALID_SOCKET(fd) ((fd)>=0)
#define SMB2_STATUS_CANCELLED 1001
#define SMB2_STATUS_SHUTDOWN 1002
struct smb2_context{int timeout,fd,credits,recv_state;void *outqueue,*waitqueue;struct{uint64_t message_id;}hdr;struct{size_t num_done,total_size;}in;};
struct sync_cb_data{int is_finished,status;void *ptr;};
struct pollfd{int fd,events,revents;};
static TickType_t tick;static unsigned yields,calls,freed;static int mode;
static struct sync_cb_data *pending;static char error_text[256];
static TickType_t xTaskGetTickCount(void){return tick++;}
static void vTaskDelay(unsigned n){tick+=n;yields++;}
static int smb2_get_fd(struct smb2_context*s){return s->fd;}
static int smb2_which_events(struct smb2_context*s){return 1;}
static void smb2_timeout_pdus(struct smb2_context*s){}
static const char *smb2_get_error(struct smb2_context*s){return error_text;}
static void smb2_set_error(struct smb2_context*s,const char *fmt,...){char temp[256];va_list ap;va_start(ap,fmt);vsnprintf(temp,sizeof(temp),fmt,ap);va_end(ap);strcpy(error_text,temp);}
static int poll(struct pollfd*p,int n,int delay){CHECK(++calls<100000);if(mode==2){errno=ENOMEM;return -1;}p->revents=1;if(mode==1)tick+=100;return 1;}
static int smb2_service(struct smb2_context*s,int events){if(mode==1){s->hdr.message_id++;if(calls==200)pending->is_finished=1;}if(mode==3)return -1;return 0;}
static void tracked_free(void*p){freed++;free(p);}
#define free tracked_free
'''
test=r'''
#undef free
int main(void){
 struct smb2_context context={.timeout=8,.fd=1};struct sync_cb_data cb={};pending=&cb;
 mode=0;CHECK(wait_for_reply(&context,&cb)==-ETIMEDOUT);CHECK(yields>0&&tick<8100);
 tick=0;calls=0;yields=0;mode=1;CHECK(wait_for_reply(&context,&cb)==0);CHECK(tick>20000&&calls==200&&yields>0);
 cb.is_finished=0;calls=0;mode=2;CHECK(wait_for_reply(&context,&cb)==-1&&strstr(error_text,"Poll failed"));
 calls=0;mode=3;CHECK(wait_for_reply(&context,&cb)==-1);
 mode=0;calls=0;tick=UINT32_MAX-100;CHECK(wait_for_reply(&context,&cb)==-ETIMEDOUT);CHECK(calls<10000);
 struct sync_cb_data *cancelled=calloc(1,sizeof(*cancelled));cancelled->status=SMB2_STATUS_CANCELLED;
 opendir_cb(&context,SMB2_STATUS_SHUTDOWN,NULL,cancelled);CHECK(freed==1);
 struct sync_cb_data success={};opendir_cb(&context,0,(void*)1,&success);CHECK(success.is_finished&&success.ptr==(void*)1&&freed==1);
 puts("PASS: stalled readiness yields and times out; streaming directory may exceed 8 s with progress; poll/service errors, tick wrap, cancelled callback lifetime");
}
'''
with tempfile.TemporaryDirectory(prefix='smb-wait-',dir=root.parent) as folder:
    folder=Path(folder);c=folder/'test.c';exe=folder/'test.exe'
    c.write_text(stub+function('static int wait_for_reply(')+function('static void opendir_cb(')+test,encoding='utf-8')
    subprocess.run([sys.argv[1],'cc','-std=c11','-O2','-DESP_PLATFORM',str(c),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
