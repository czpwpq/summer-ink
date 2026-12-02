"""Execute cloud.c with synthetic HTTPS and hardware I/O; weather-only regression tests."""
from pathlib import Path
import subprocess,sys,tempfile,os
from psa_host_support import options
root=Path(__file__).resolve().parents[1]
header=r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include <setjmp.h>
#include <sys/time.h>
#include <ctype.h>
#include <math.h>
#ifdef _WIN32
static struct tm *gmtime_r(const time_t *t,struct tm *out){struct tm *p=gmtime(t);if(p)*out=*p;return p?out:NULL;}
static int settimeofday(const struct timeval *t,const void *zone){(void)t;(void)zone;return 0;}
#endif
#include "cJSON.h"
typedef int SemaphoreHandle_t;typedef int nvs_handle_t;typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define NVS_READONLY 0
#define NVS_READWRITE 1
#define portMAX_DELAY 0
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
#define HTTP_METHOD_POST 1
#define HTTP_GET 0
#define HTTP_POST 1
#define HTTPD_400_BAD_REQUEST 400
#define HTTPD_500_INTERNAL_SERVER_ERROR 500
static const char meteo_roots_pem[]="meteo-test-only",microsoft_roots_pem[]="microsoft-test-only",gallery_roots_pem[]="gallery-test-only";
#define ESP_MAC_WIFI_STA 0
static void esp_read_mac(uint8_t*m,int t){(void)t;memcpy(m,"\xaa\xbb\xcc\xdd\xee\xff",6);}
#define MALLOC_CAP_8BIT 1
static unsigned esp_get_free_heap_size(void){return 80000;}static unsigned heap_caps_get_largest_free_block(int c){(void)c;return 64000;}
static int created_tasks,deleted_tasks;static void vTaskDelete(void*p){(void)p;deleted_tasks++;}
static int64_t now_us=1000000;static int frame_count=0,net_count=0,token_polls=0;static bool fonts=true,interrupt=false;
static jmp_buf escape;static int loops;static int64_t advance=500000;
static size_t strlcpy(char*d,const char*s,size_t n){size_t len=strlen(s);if(n){size_t k=len<n-1?len:n-1;memcpy(d,s,k);d[k]=0;}return len;}
static int xSemaphoreCreateMutex(void){return 1;}static int xSemaphoreTake(int a,int b){(void)a;(void)b;return 1;}static void xSemaphoreGive(int a){(void)a;}
static int xTaskCreate(void(*f)(void*),const char*n,int size,void*u,int p,void*h){(void)f;(void)n;(void)size;(void)u;(void)p;(void)h;created_tasks++;return 1;}
static void vTaskDelay(int ticks){if(ticks<500)return;if(loops&&!--loops)longjmp(escape,1);now_us+=advance;}
static int64_t esp_timer_get_time(void){return now_us;}
static char saved_gallery_token[129],saved_gallery_selection[272];static unsigned char weather_blob[512],theme_blob[2];static size_t weather_blob_n,theme_blob_n;
static int nvs_open(const char*n,int mode,int*h){(void)n;(void)mode;*h=1;return 0;}static int nvs_set_blob(int h,const char*k,const void*p,size_t n){(void)h;if(!strcmp(k,"weather_theme")){if(n!=2)abort();memcpy(theme_blob,p,2);theme_blob_n=n;}if(!strcmp(k,"weather_cache")){if(n>sizeof(weather_blob))abort();memcpy(weather_blob,p,n);weather_blob_n=n;}return 0;}static int nvs_get_blob(int h,const char*k,void*p,size_t*n){(void)h;if(!strcmp(k,"weather_theme")&&theme_blob_n&&*n>=2){memcpy(p,theme_blob,2);*n=2;return 0;}if(!strcmp(k,"weather_cache")&&weather_blob_n&&*n>=weather_blob_n){memcpy(p,weather_blob,weather_blob_n);*n=weather_blob_n;return 0;}return -1;}static int nvs_get_str(int h,const char*k,char*p,size_t*n){(void)h;if(!strcmp(k,"gallery_select")&&*n>=strlen(saved_gallery_selection)+1){strcpy(p,saved_gallery_selection);*n=strlen(p)+1;return 0;}if(!strcmp(k,"gallery_token")&&saved_gallery_token[0]&&*n>=strlen(saved_gallery_token)+1){strcpy(p,saved_gallery_token);*n=strlen(p)+1;return 0;}(void)p;return -1;}static int nvs_set_str(int h,const char*k,const char*p){(void)h;if(!strcmp(k,"gallery_token"))strlcpy(saved_gallery_token,p,sizeof(saved_gallery_token));if(!strcmp(k,"gallery_select"))strlcpy(saved_gallery_selection,p,sizeof(saved_gallery_selection));return 0;}static int nvs_erase_key(int h,const char*k){(void)h;(void)k;return 0;}static int nvs_commit(int h){(void)h;return 0;}static void nvs_close(int h){(void)h;}
static void calendar_set_tz_minutes(int n){(void)n;}static void power_activity(void){}static int calendar_clock_synced(void){return 1;}static void calendar_sntp_run(void){}
static int calendar_today(int*y,int*m,int*d,int*hh,int*mm,int*ss,int*wd){*y=2026;*m=11;*d=15;*hh=9;*mm=30;*ss=0;*wd=0;return 1;}
static int calendar_set_off(void){return 0;}static int carousel_set_off(void){return 0;}static void nas_manual_begin(void){}static void nas_manual_end(bool b){(void)b;}
static bool wifi_online=true;static bool netif_sta_up(void){return wifi_online;}static unsigned uxTaskGetStackHighWaterMark(void*p){(void)p;return 8192;}static void netif_network_lock(void){}static void netif_network_unlock(void){}
typedef struct{int w,h;} epd_profile_t;static const epd_profile_t *epd_profile(void){static epd_profile_t p={768,552};return &p;}
static bool face_is_landscape;static void fontpack_landscape(bool b){face_is_landscape=b;}
static bool fontpack_ready(void){return fonts;}static bool fontpack_begin(void){return fonts;}static bool fontpack_end(void){return true;}
static const char *fontpack_error(void){return "";}
static bool seen_time=false,seen_subject=false;
static void fontpack_text(uint8_t*f,int a,int b,int c,int d,const char*t,int e,int g,int w,int l){(void)f;(void)a;(void)b;(void)c;(void)d;(void)e;(void)g;(void)w;(void)l;if(!strcmp(t,"09:30"))seen_time=true;if(!strcmp(t,"测试日程"))seen_subject=true;}
static void fontpack_rect(uint8_t*f,int a,int b,int c,int d,int e,int g,int h){(void)f;(void)a;(void)b;(void)c;(void)d;(void)e;(void)g;(void)h;}
static int frame_render_display(int w,int h,int(*fn)(uint8_t*,void*),void*u){uint8_t*f=malloc(w*h/4);int r=fn(f,u);free(f);if(!r)frame_count++;return r;}
typedef struct{const char*url;int timeout_ms;bool disable_auto_redirect;const char*cert_pem;int buffer_size,buffer_size_tx;const char**alpn_protos;}esp_http_client_config_t;
typedef struct{char url[1024],body[8192],authorization[4096];const char*response;int off,status;} Http;
typedef Http*esp_http_client_handle_t;
void cloud_manual_begin(void);void cloud_manual_end(bool);
static char graph_url[1024],large_json[5000];static bool large_response,connection_failure;static int failure_budget,active_clients,response_status=200;
static Http*esp_http_client_init(const esp_http_client_config_t*c){bool ms=strstr(c->url,"microsoft")!=NULL,gal=strstr(c->url,"/api/catalog")||strstr(c->url,"/api/frame?");if(c->cert_pem!=(gal?gallery_roots_pem:ms?microsoft_roots_pem:meteo_roots_pem)||!c->alpn_protos||strcmp(c->alpn_protos[0],"http/1.1")||c->alpn_protos[1])abort();Http*h=calloc(1,sizeof(Http));strlcpy(h->url,c->url,sizeof(h->url));h->status=response_status;net_count++;if(++active_clients!=1)abort();return h;}
static int esp_http_client_set_method(Http*h,int m){(void)h;(void)m;return 0;}
static int esp_http_client_set_header(Http*h,const char*k,const char*v){if(!strcmp(k,"Authorization"))strlcpy(h->authorization,v,sizeof(h->authorization));return 0;}
static int esp_http_client_open(Http*h,int n){(void)h;(void)n;if(connection_failure)return -1;if(failure_budget>0){failure_budget--;return -1;}return 0;}
static int esp_http_client_write(Http*h,const char*b,int n){int off=strlen(h->body);memcpy(h->body+off,b,n);h->body[off+n]=0;return n;}
static int esp_http_client_fetch_headers(Http*h){
 if(large_response){h->response=large_json;return strlen(h->response);}
 if(strstr(h->url,"/devicecode")){if(!strstr(h->body,"Calendars.ReadBasic")||strstr(h->body,"Mail.")||strstr(h->body,"ReadWrite"))abort();h->response="{\"device_code\":\"device-secret\",\"user_code\":\"TEST-CODE\",\"interval\":5,\"expires_in\":900}";}
 else if(strstr(h->url,"/token")){if(strstr(h->body,"device_code")&&token_polls++==0){h->status=400;h->response="{\"error\":\"authorization_pending\"}";}else h->response="{\"access_token\":\"access-secret\",\"refresh_token\":\"refresh-secret\",\"expires_in\":3600}";}
 else if(strstr(h->url,"graph.microsoft.com")){if(strcmp(h->authorization,"Bearer access-secret"))abort();strlcpy(graph_url,h->url,sizeof(graph_url));h->response="{\"value\":[{\"subject\":\"测试日程\",\"start\":{\"dateTime\":\"2026-11-15T01:30:00.0000000\",\"timeZone\":\"UTC\"},\"end\":{\"dateTime\":\"2026-11-15T02:30:00\"},\"isAllDay\":false,\"isCancelled\":false}]}";}
 else h->response="{\"current\":{\"time\":\"2026-11-15T09:30\",\"temperature_2m\":18,\"weather_code\":0},\"daily\":{\"temperature_2m_min\":[10],\"temperature_2m_max\":[20]}}";
 return strlen(h->response);
}
static int esp_http_client_get_status_code(Http*h){return h->status;}
static int esp_http_client_get_errno(Http*h){(void)h;return connection_failure?110:0;}
static int esp_http_client_get_and_clear_last_tls_error(Http*h,int*e,int*f){(void)h;*e=connection_failure?-0x008D:0;*f=0;return 0;}
static int esp_http_client_read(Http*h,char*p,int n){if(interrupt){interrupt=false;cloud_manual_begin();cloud_manual_end(true);}int left=strlen(h->response)-h->off;if(n>left)n=left;memcpy(p,h->response+h->off,n);h->off+=n;return n;}
static int esp_http_client_close(Http*h){(void)h;return 0;}static int esp_http_client_cleanup(Http*h){active_clients--;free(h);return 0;}
typedef int httpd_handle_t;typedef struct{int method;size_t content_len;const char*body;}httpd_req_t;typedef struct{const char*uri;int method;int(*handler)(httpd_req_t*);}httpd_uri_t;
static void fontpack_register(int s){(void)s;}static int httpd_register_uri_handler(int h,void*u){(void)h;(void)u;return 0;}static int httpd_resp_send_err(httpd_req_t*r,int n,const char*s){(void)r;(void)s;return n;}static int httpd_req_recv(httpd_req_t*r,char*p,size_t n){memcpy(p,r->body,n);return n;}static void httpd_resp_set_type(httpd_req_t*r,const char*t){(void)r;(void)t;}static void httpd_resp_set_hdr(httpd_req_t*r,const char*k,const char*v){(void)r;(void)k;(void)v;}static int httpd_resp_sendstr(httpd_req_t*r,const char*s){(void)r;(void)s;return 0;}
'''
main=r'''
#include <assert.h>
#undef assert
#define assert(expr) do { if(!(expr)){fprintf(stderr,"CHECK FAILED line %d: %s\n",__LINE__,#expr);exit(1);} } while(0)
int main(void){
 cloud_start();assert(created_tasks==0);strcpy(cfg.city,"上海");cfg.lat=31.22;cfg.lon=121.45;
 assert(weather_fetch(&cfg));assert(weather&&weather_fetched_at);assert(last_http==200);
 cfg.enabled=true;int previous=net_count;
 for(int style=0;style<5;style++){cfg.style=style;int n=frame_count;refresh(&cfg,generation);assert(frame_count==n+1);assert(face_is_landscape==(style>=3));}
 assert(net_count==previous); /* The preview's fresh data is reused for every layout. */
 now_us+=601000000;refresh(&cfg,generation);assert(net_count==previous+1);
 fonts=false;int frames=frame_count;previous=net_count;refresh(&cfg,generation);assert(frame_count==frames&&net_count==previous);fonts=true;
 int frames_before=frame_count;loops=4;advance=500000;job=0;if(!setjmp(escape))worker(NULL);assert(frame_count==frames_before+1);frames_before=frame_count;loops=4;advance=900000000;if(!setjmp(escape))worker(NULL);assert(frame_count>=frames_before+2);loops=0;working=false;advance=500000;
 cloud_manual_begin();cloud_manual_end(false);assert(cfg.enabled);cloud_manual_begin();cloud_manual_end(true);assert(!cfg.enabled);
 cfg.enabled=true;interrupt=true;weather_fetched_at=0;now_us+=601000000;frames=frame_count;refresh(&cfg,generation);assert(!cfg.enabled&&frame_count==frames);
 strcpy(large_json,"{\"payload\":\"");memset(large_json+12,'x',4096);strcpy(large_json+4108,"\"}");large_response=true;int code=0;cJSON *j=https_json("https://geocoding-api.open-meteo.com/test",&code);assert(code==200&&strlen(str(j,"payload"))==4096);cJSON_Delete(j);large_response=false;
 connection_failure=true;j=https_json("https://geocoding-api.open-meteo.com/test",&code);assert(!j&&last_tls==-0x008D&&strstr(network_error,"008D"));connection_failure=false;
 job=5;launch();assert(created_tasks==1&&running);launch();assert(created_tasks==1);job=0;worker(NULL);assert(!running&&deleted_tasks>=1);
 httpd_req_t request={.method=HTTP_POST,.body="{\"action\":\"connect\"}"};request.content_len=strlen(request.body);assert(api(&request)==400);
 request.body="{\"action\":\"configure\",\"enabled\":false,\"tz\":480,\"city\":\"上海\",\"latitude\":31.22,\"longitude\":121.45,\"style\":4}";request.content_len=strlen(request.body);assert(api(&request)==0&&cfg.mode==0&&cfg.style==4);
 j=state();assert(!cJSON_GetObjectItem(j,"client_id")&&!cJSON_GetObjectItem(j,"events")&&!cJSON_GetObjectItem(j,"connected"));cJSON_Delete(j);

 // Theme validation, omitted-field compatibility, contrast and persisted reload.
 request.body="{\"action\":\"configure\",\"enabled\":false,\"tz\":480,\"city\":\"上海\",\"latitude\":31.22,\"longitude\":121.45,\"style\":2,\"accent\":3,\"background\":1}";request.content_len=strlen(request.body);assert(api(&request)==0&&theme_accent==3&&theme_background==1&&theme_blob_n==2);
 request.body="{\"action\":\"configure\",\"enabled\":false,\"tz\":480,\"city\":\"上海\",\"latitude\":31.22,\"longitude\":121.45,\"style\":0}";request.content_len=strlen(request.body);assert(api(&request)==0&&theme_accent==3&&theme_background==1);
 request.body="{\"action\":\"configure\",\"enabled\":false,\"tz\":480,\"city\":\"上海\",\"latitude\":31.22,\"longitude\":121.45,\"accent\":4}";request.content_len=strlen(request.body);assert(api(&request)==400&&theme_accent==3&&theme_background==1);
 request.body="{\"action\":\"configure\",\"enabled\":false,\"tz\":480,\"city\":\"上海\",\"latitude\":31.22,\"longitude\":121.45,\"accent\":1.5}";request.content_len=strlen(request.body);assert(api(&request)==400&&theme_accent==3);
 request.body="{\"action\":\"configure\",\"enabled\":false,\"tz\":480,\"city\":\"上海\",\"latitude\":31.22,\"longitude\":121.45,\"accent\":0,\"background\":0}";request.content_len=strlen(request.body);assert(api(&request)==0&&theme_accent==1&&theme_background==0);
 theme_accent=2;theme_background=1;mux=0;cloud_init();assert(theme_accent==1&&theme_background==0);
 j=state();assert(cJSON_GetObjectItem(j,"accent")->valueint==1&&cJSON_GetObjectItem(j,"background")->valueint==0);cJSON_Delete(j);
 // Retry a transient connect failure only after freeing the previous client.
 failure_budget=1;previous=net_count;j=https_json("https://api.open-meteo.com/test",&code);assert(j&&code==200&&net_count==previous+2&&active_clients==0);cJSON_Delete(j);
 response_status=400;previous=net_count;j=https_json("https://api.open-meteo.com/test",&code);assert(code==400&&net_count==previous+1&&active_clients==0);cJSON_Delete(j);response_status=200;
 cfg.tz=480;strcpy(cfg.city,"上海");cfg.lat=31.22;cfg.lon=121.45;cities=cJSON_Parse("[{\"name\":\"上海\"}]");assert(weather_fetch(&cfg));assert(!cities&&weather_blob_n==sizeof(WeatherCache));
 double saved=cJSON_GetObjectItem(cJSON_GetObjectItem(weather,"current"),"temperature_2m")->valuedouble;
 cJSON_Delete(weather);weather=NULL;weather_load();assert(weather&&weather_cached&&!weather_stale());assert(cJSON_GetObjectItem(cJSON_GetObjectItem(weather,"current"),"temperature_2m")->valuedouble==saved);
 one_shot=true;connection_failure=true;previous=net_count;frames=frame_count;refresh(&cfg,generation);assert(frame_count==frames+1&&net_count==previous);one_shot=false;connection_failure=false;
 weather_epoch-=3700;assert(weather_stale());cJSON *prior=weather;connection_failure=true;assert(!weather_fetch(&cfg)&&weather==prior&&active_clients==0);connection_failure=false;
 cJSON_Delete(weather);weather=NULL;strcpy(cfg.city,"北京");weather_load();assert(!weather);strcpy(cfg.city,"上海");weather_load();assert(weather);
 puts("PASS: five layouts, fresh-cache reuse/expiry, missing-font guard, manual cancellation, HTTPS errors, bounded response growth, weather-only API and task lifecycle; transient retry, cleanup, nonretryable HTTP, persistent matching cache, age guard and failed-fetch retention");
}
'''

def run(zig):
 with tempfile.TemporaryDirectory() as folder:
  d=Path(folder);source=(root/'src/cloud.c').read_text(encoding='utf-8');source=source[source.index('typedef struct {uint32_t version;'):]
  inc,libs=options(d)
  (d/'cloud_test.c').write_text(header+'\n'+source+'\n'+main,encoding='utf-8')
  subprocess.run([zig,'cc','-std=c11','-O1','-fno-sanitize=all',*inc,'-I'+str(root/'components/cjson'),'-I'+str(root/'src'),str(d/'cloud_test.c'),str(root/'components/cjson/cJSON.c'),*libs,'-o',str(d/'test.exe')],check=True)
  subprocess.run([str(d/'test.exe')],check=True,env=dict(os.environ,TZ='UTC'))
if __name__=='__main__':run(sys.argv[1])
