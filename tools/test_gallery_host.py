"""Exercise the actual device streaming parser with valid/corrupt/truncated frames."""
from pathlib import Path
import importlib.util,tempfile,subprocess,sys,binascii
from psa_host_support import options
root=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('cloud_test',root/'tools/test_cloud_host.py');m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
header=m.header.replace('static char graph_url[1024],large_json[5000];','static unsigned char test_frame[106000];static bool binary_response;static int binary_size=106000;static char graph_url[1024],large_json[5000];')
header=header.replace(' if(large_response){',' if(binary_response){h->response=(char*)test_frame;return binary_size;}\n if(large_response){')
header=header.replace(' if(large_response){',r' if(strstr(h->url,"/api/catalog")){h->response="{\"calendar\":true,\"categories\":[{\"id\":\"test\",\"name\":\"test\",\"count\":1}]}";return strlen(h->response);}'+'\n if(large_response){')
header=header.replace('int left=strlen(h->response)-h->off;','int left=(binary_response?binary_size:(int)strlen(h->response))-h->off;')
crc=binascii.crc_hqx(bytes([0x55])*105984,0xffff)
main=r'''
#include <assert.h>
#undef assert
#define assert(x) do {if(!(x)){fprintf(stderr,"CHECK FAILED %d: %s\n",__LINE__,#x);exit(1);}} while(0)
int main(void){cloud_start();strcpy(gallery.url,"http://test");binary_response=true;
 unsigned char h[]={0xa5,0x5a,1,1,3,0,2,0x28,0,1,0x9e,0,CRC_HI,CRC_LO,0,1};memcpy(test_frame,h,16);memset(test_frame+16,0x55,105984);
 unsigned g=generation;uint8_t *fb=malloc(105984);assert(gallery_draw(fb,&g)==0);assert(!strcmp(gallery_last,"0001"));
 test_frame[20]^=1;assert(gallery_draw(fb,&g)!=0);test_frame[20]^=1;
 binary_size=105999;assert(gallery_draw(fb,&g)!=0);binary_size=106000;
 test_frame[4]=0;assert(gallery_draw(fb,&g)!=0);test_frame[4]=3;
 generation++;assert(gallery_draw(fb,&g)!=0);free(fb);
 httpd_req_t r={.method=HTTP_POST,.body="{\"action\":\"configure\",\"url\":\"\",\"enabled\":false,\"interval\":300}"};r.content_len=strlen(r.body);assert(gallery_api(&r)==0&&!gallery.enabled&&!gallery.url[0]);
 r.body="{\"action\":\"configure\",\"url\":\"http://test\",\"enabled\":true,\"interval\":1}";r.content_len=strlen(r.body);assert(gallery_api(&r)==400);

 r.body="{\"action\":\"configure\",\"url\":\"http://test\",\"enabled\":false,\"interval\":3600,\"token\":\"xci_test.ABCDEFGHIJKLMNOPQRSTUVWXYZ123456\"}";r.content_len=strlen(r.body);assert(gallery_api(&r)==0&&gallery_token[0]);
 cJSON *state=gallery_state();assert(cJSON_IsTrue(cJSON_GetObjectItem(state,"token_set"))&&!cJSON_GetObjectItem(state,"token"));assert(!strcmp(cJSON_GetObjectItem(state,"device_id")->valuestring,"AABBCCDDEEFF"));cJSON_Delete(state);
 gallery_token[0]=0;mux=0;cloud_init();assert(!strcmp(gallery_token,"xci_test.ABCDEFGHIJKLMNOPQRSTUVWXYZ123456"));
 Http *client=calloc(1,sizeof(Http));GalleryCrypto secure={0};gallery_crypto_headers(client,"http://test/api/catalog",gallery_token,&secure);assert(!secure.enabled&&!strcmp(client->authorization,"Bearer xci_test.ABCDEFGHIJKLMNOPQRSTUVWXYZ123456"));free(client);
 r.body="{\"action\":\"configure\",\"url\":\"http://other\",\"enabled\":false,\"interval\":3600}";r.content_len=strlen(r.body);assert(gallery_api(&r)==400);
 r.body="{\"action\":\"configure\",\"url\":\"http://other\",\"enabled\":false,\"interval\":3600,\"clear_token\":true}";r.content_len=strlen(r.body);assert(gallery_api(&r)==0&&!gallery_token[0]&&!saved_gallery_token[0]);
 binary_response=false;wifi_online=false;job=7;int net_before=net_count;
 if(!setjmp(escape)){loops=1;worker(NULL);}assert(job==7&&net_count==net_before&&!working);wifi_online=true;loops=0;
 gallery.interval=300;gallery.random=true;job=7;worker(NULL);assert(gallery_calendar&&gallery.interval==86400&&!gallery.random&&gallery_http==200&&cJSON_GetArraySize(gallery_categories)==1);

 working=true;cJSON *compact=gallery_state();assert(!cJSON_GetObjectItem(compact,"categories"));cJSON_Delete(compact);working=false;
 gallery_multi=true;r.body="{\"action\":\"configure\",\"url\":\"http://other\",\"enabled\":false,\"interval\":3600,\"selected_categories\":\"1111111111111111,2222222222222222\"}";r.content_len=strlen(r.body);assert(gallery_api(&r)==0&&!strcmp(gallery_selected,"1111111111111111,2222222222222222"));
 gallery_selected[0]=0;mux=0;cloud_init();assert(!strcmp(gallery_selected,"1111111111111111,2222222222222222"));
 r.body="{\"action\":\"configure\",\"url\":\"http://other\",\"enabled\":false,\"interval\":3600,\"selected_categories\":\"../bad\"}";r.content_len=strlen(r.body);assert(gallery_api(&r)==400);
 gallery.enabled=true;cfg.enabled=false;working=false;job=0;assert(cloud_enabled());working=true;r.body="{\"action\":\"disable\"}";r.content_len=strlen(r.body);unsigned prior=generation;assert(gallery_api(&r)==0&&!gallery.enabled&&generation>prior&&cloud_enabled());working=false;assert(!cloud_enabled());
 working=true;gallery.enabled=true;unsigned before=generation;r.body="{\"action\":\"configure\",\"url\":\"http://other\",\"enabled\":true,\"interval\":3600,\"load_categories\":true}";r.content_len=strlen(r.body);assert(gallery_api(&r)==0&&gallery.enabled&&job==7&&gallery_catalog_pending&&generation>before);working=false;job=0;gallery.enabled=false;
 puts("PASS gallery streaming: CRC, truncation, geometry, cancellation, sequence ID, disabled empty URL and interval validation");}
'''.replace('CRC_HI',str(crc>>8)).replace('CRC_LO',str(crc&255))
with tempfile.TemporaryDirectory() as folder:
    p=Path(folder);source=(root/'src/cloud.c').read_text(encoding='utf8');source=source[source.index('typedef struct {uint32_t version;'):]
    inc,libs=options(p)
    (p/'test.c').write_text(header+'\n'+source+'\n'+main,encoding='utf8')
    subprocess.run([sys.argv[1],'cc','-std=c11','-O1','-fno-sanitize=all',*inc,'-I'+str(root/'src'),'-I'+str(root/'components/cjson'),str(p/'test.c'),str(root/'components/cjson/cJSON.c'),*libs,'-o',str(p/'test.exe')],check=True)
    subprocess.run([str(p/'test.exe')],check=True)
