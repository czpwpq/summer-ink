#ifdef MOINK_DIRECT_LAB
extern "C" {
#include "esp_http_server.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "frame.h"
#include "netif_ap.h"
#include "power.h"
#include "nas.h"
#include "cloud.h"
#include "epd_drv.h"
#include "cJSON.h"
}
#include "JPEGDEC.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <new>
static volatile bool busy;static bool flash_cache;static unsigned decoder_size;
static char phase[80]="idle",target[256],picked[256],failure[120];
static int http_code,received,jw,jh,jtype,decoded;static unsigned heap_before,heap_after,heap_peak;static int64_t elapsed;
static esp_http_client_handle_t connect(const char *url){
 esp_http_client_config_t c={};c.url=url;c.timeout_ms=20000;c.crt_bundle_attach=esp_crt_bundle_attach;c.disable_auto_redirect=true;c.buffer_size=2048;c.buffer_size_tx=1024;static const char *alpn[]={"http/1.1",nullptr};c.alpn_protos=alpn;
 auto h=esp_http_client_init(&c);if(!h)return nullptr;http_code=0;esp_http_client_set_header(h,"User-Agent","Mozilla/5.0 (SummerInk private experiment)");esp_http_client_set_header(h,"Connection","close");
 esp_err_t e=esp_http_client_open(h,0);if(e!=ESP_OK){snprintf(failure,sizeof(failure),"HTTPS open %d, free %u largest %u",(int)e,(unsigned)esp_get_free_heap_size(),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));esp_http_client_cleanup(h);return nullptr;}
 int64_t headers=esp_http_client_fetch_headers(h);if(headers<0){int tls=0,flags=0;esp_http_client_get_and_clear_last_tls_error(h,&tls,&flags);snprintf(failure,sizeof(failure),"HTTP headers %lld TLS %04x, free %u largest %u",(long long)headers,(unsigned)abs(tls),(unsigned)esp_get_free_heap_size(),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));esp_http_client_cleanup(h);return nullptr;}http_code=esp_http_client_get_status_code(h);if(http_code!=200){snprintf(failure,sizeof(failure),"HTTP %d",http_code);esp_http_client_cleanup(h);return nullptr;}return h;
}
static void close_http(esp_http_client_handle_t h){esp_http_client_close(h);esp_http_client_cleanup(h);}
static bool choose(){
 strcpy(phase,"website API + streaming URL selection");auto h=connect("https://wallhaven.cc/api/v1/search?categories=110&purity=100&sorting=toplist&topRange=1M");if(!h)return false;
 char rolling[1400]={};int used=0,total=0;bool ok=false;
 while(total<65536){int n=esp_http_client_read(h,rolling+used,sizeof(rolling)-used-1);if(n<=0)break;used+=n;total+=n;rolling[used]=0;char *key=strstr(rolling,"\"small\"");if(key){char *colon=strchr(key,':'),*quote=colon?strchr(colon,'"'):nullptr,*end=quote?strchr(quote+1,'"'):nullptr;if(end){unsigned len=end-quote-1;if(len<sizeof(picked)){char *w=picked;for(char *q=quote+1;q<end;q++)if(*q!='\\')*w++=*q;*w=0;ok=!strncmp(picked,"https://th.wallhaven.cc/",23);}break;}}
 if(used>800){memmove(rolling,rolling+used-600,600);used=600;}power_activity();}
 close_http(h);if(!ok&&!failure[0])strcpy(failure,"No supported thumbnail URL in API response");return ok;
}
static bool choose_bing(){strcpy(phase,"Bing API + image URL selection");auto h=connect("https://cn.bing.com/HPImageArchive.aspx?format=js&idx=0&n=1");if(!h)return false;char *buf=(char*)malloc(4097);if(!buf){close_http(h);strcpy(failure,"API buffer allocation failed");return false;}int off=0;while(off<4096){int n=esp_http_client_read(h,buf+off,4096-off);if(n<=0)break;off+=n;}buf[off]=0;close_http(h);auto j=cJSON_Parse(buf);free(buf);auto first=cJSON_GetArrayItem(cJSON_GetObjectItem(j,"images"),0);auto path=cJSON_GetObjectItem(first,"urlbase");bool ok=cJSON_IsString(path)&&!strncmp(path->valuestring,"/th?id=",7);if(ok)snprintf(picked,sizeof(picked),"https://cn.bing.com%s_1920x1080.jpg&w=352&h=480&c=7",path->valuestring);else strcpy(failure,"Bing API did not return an image path");cJSON_Delete(j);return ok;}
struct Image{uint8_t *fb;int fw,fh,sw,sh;};
static int pixels(JPEGDRAW *d){Image *im=(Image*)d->pUser;for(int y=0;y<d->iHeight;y++)for(int x=0;x<d->iWidthUsed;x++){
 int sx=d->x+x,sy=d->y+y;if(sx>=im->sw||sy>=im->sh)continue;
 int x0=sx*im->fh/im->sw,x1=(sx+1)*im->fh/im->sw,y0=sy*im->fw/im->sh,y1=(sy+1)*im->fw/im->sh;
 unsigned rgb=d->pPixels[y*d->iWidth+x];int r=((rgb>>11)&31)*255/31,g=((rgb>>5)&63)*255/63,b=(rgb&31)*255/31;int pal[4][3]={{0,0,0},{255,255,255},{255,230,0},{230,0,0}},best=0,dist=1000000;
 for(int k=0;k<4;k++){int dr=r-pal[k][0],dg=g-pal[k][1],db=b-pal[k][2],v=dr*dr+dg*dg+db*db;if(v<dist){dist=v;best=k;}}
 for(int yy=y0;yy<y1;yy++)for(int xx=x0;xx<x1;xx++){int off=(im->fh-1-xx)*(im->fw/4)+yy/4,shift=6-2*(yy%4);im->fb[off]=(im->fb[off]&~(3<<shift))|(best<<shift);}}
 power_activity();vTaskDelay(1);return 1;
}
static int draw(uint8_t *fb,void*){
 strcpy(phase,"HTTPS image download into existing framebuffer");auto h=connect(picked);if(!h)return -1;received=0;bool complete=false;
 int limit=flash_cache?65536:32768;while(received<limit){int n=esp_http_client_read(h,(char*)fb+received,limit-received);if(n<0)break;if(!n){complete=true;break;}received+=n;power_activity();heap_peak=esp_get_minimum_free_heap_size();}
 close_http(h);heap_after=esp_get_free_heap_size();if(!complete){strcpy(failure,"Image exceeds 32 KB RAM experiment limit or download failed");return -1;}
 uint8_t *copy=nullptr;const uint8_t *input=nullptr;const esp_partition_t *part=nullptr;esp_partition_mmap_handle_t map=0;bool mapped=false,dirty=false;
 if(flash_cache){
  part=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_ANY,"store");
  if(!part||part->size!=0x110000){strcpy(failure,"No verified 64KB unused store tail");return -1;}
  uint8_t check[256];for(unsigned off=0x100000;off<0x110000;off+=sizeof(check)){if(esp_partition_read(part,off,check,sizeof(check))!=ESP_OK){strcpy(failure,"Scratch read failed");return -1;}for(auto c:check)if(c!=255){strcpy(failure,"Scratch not empty, refused to overwrite");return -1;}}
  if(esp_partition_erase_range(part,0x100000,65536)!=ESP_OK){strcpy(failure,"Scratch erase failed");return -1;}dirty=true;
  if(esp_partition_write(part,0x100000,fb,received)!=ESP_OK){esp_partition_erase_range(part,0x100000,65536);strcpy(failure,"Scratch write failed");return -1;}
  const void *view=nullptr;if(esp_partition_mmap(part,0x100000,received,ESP_PARTITION_MMAP_DATA,&view,&map)!=ESP_OK){esp_partition_erase_range(part,0x100000,65536);strcpy(failure,"Scratch map failed");return -1;}mapped=true;input=(const uint8_t*)view;
 }else{copy=(uint8_t*)malloc(received);if(!copy){strcpy(failure,"JPEG copy allocation failed");return -1;}memcpy(copy,fb,received);input=copy;}
 decoder_size=sizeof(JPEGDEC);void *memory=malloc(decoder_size);int ok=0;
 if(memory){auto jpeg=new(memory) JPEGDEC;strcpy(phase,"JPEG decode after releasing TLS");ok=jpeg->openFLASH(input,received,pixels);if(ok){jw=jpeg->getWidth();jh=jpeg->getHeight();jtype=jpeg->getJPEGType();const auto p=epd_profile();Image im={fb,p->w,p->h,jw,jh};jpeg->setUserPointer(&im);jpeg->setPixelType(RGB565_LITTLE_ENDIAN);jpeg->setMaxOutputSize(4);memset(fb,0x55,p->w*p->h/4);decoded=jpeg->decode(0,0,0);jpeg->close();}jpeg->~JPEGDEC();free(memory);}
 else snprintf(failure,sizeof(failure),"Decoder needs %u, free %u largest %u",decoder_size,(unsigned)esp_get_free_heap_size(),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
 if(mapped){esp_partition_munmap(map);}
 if(dirty){esp_partition_erase_range(part,0x100000,65536);}
 free(copy);
 if(!ok||!decoded){if(!failure[0])snprintf(failure,sizeof(failure),"JPEG open/decode failed (type %d)",jtype);return -1;}strcpy(phase,"refreshing panel");return 0;
}

static void worker(void*){int64_t start=esp_timer_get_time();heap_before=esp_get_free_heap_size();nas_manual_begin();cloud_manual_begin();netif_network_lock();netif_network_unlock();vTaskDelay(pdMS_TO_TICKS(650));netif_network_lock();bool ok;
 if(!strcmp(target,"__bing__"))ok=choose_bing();else if(target[0]){strcpy(picked,target);ok=true;}else ok=choose();
 int result=-1;if(ok){const auto p=epd_profile();result=frame_render_display(p->w,p->h,draw,nullptr);}netif_network_unlock();nas_manual_end(false);cloud_manual_end(false);elapsed=(esp_timer_get_time()-start)/1000;if(!result)strcpy(phase,"PASS direct HTTPS image, JPEG decode and panel refresh");else strcpy(phase,"FAIL");busy=false;vTaskDelete(nullptr);}
static esp_err_t api(httpd_req_t *r){power_activity();if(r->method==HTTP_POST){if(busy)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"busy");char body[384]={};if(r->content_len>=sizeof(body))return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"length");size_t off=0;while(off<r->content_len){int n=httpd_req_recv(r,body+off,r->content_len-off);if(n<=0)return ESP_FAIL;off+=n;}auto j=cJSON_Parse(body);auto u=cJSON_GetObjectItem(j,"url");flash_cache=cJSON_IsTrue(cJSON_GetObjectItem(j,"flash"));target[0]=0;auto source=cJSON_GetObjectItem(j,"source");if(cJSON_IsString(source)&&!strcmp(source->valuestring,"bing"))strcpy(target,"__bing__");if(cJSON_IsString(u)){if(strncmp(u->valuestring,"https://th.wallhaven.cc/",strlen("https://th.wallhaven.cc/"))&&strncmp(u->valuestring,"https://w.wallhaven.cc/",strlen("https://w.wallhaven.cc/"))&&strncmp(u->valuestring,"https://cn.bing.com/th?id=",strlen("https://cn.bing.com/th?id="))){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"test host not allowed");}snprintf(target,sizeof(target),"%s",u->valuestring);}cJSON_Delete(j);failure[0]=picked[0]=0;received=decoded=http_code=jw=jh=jtype=0;busy=true;if(xTaskCreate(worker,"direct_test",10240,nullptr,3,nullptr)!=pdPASS){busy=false;strcpy(failure,"task allocation failed");}}
 auto j=cJSON_CreateObject();cJSON_AddBoolToObject(j,"busy",busy);cJSON_AddBoolToObject(j,"flash_cache",flash_cache);cJSON_AddNumberToObject(j,"decoder_bytes",decoder_size);cJSON_AddStringToObject(j,"phase",phase);cJSON_AddStringToObject(j,"error",failure);cJSON_AddStringToObject(j,"url",picked);cJSON_AddNumberToObject(j,"http_status",http_code);cJSON_AddNumberToObject(j,"jpeg_bytes",received);cJSON_AddNumberToObject(j,"width",jw);cJSON_AddNumberToObject(j,"height",jh);cJSON_AddNumberToObject(j,"jpeg_type",jtype);cJSON_AddNumberToObject(j,"decoded",decoded);cJSON_AddNumberToObject(j,"heap_before",heap_before);cJSON_AddNumberToObject(j,"heap_after_tls",heap_after);cJSON_AddNumberToObject(j,"minimum_heap",heap_peak);cJSON_AddNumberToObject(j,"elapsed_ms",elapsed);char *s=cJSON_PrintUnformatted(j);cJSON_Delete(j);httpd_resp_set_type(r,"application/json");int e=httpd_resp_sendstr(r,s);free(s);return e;
}
extern "C" void direct_lab_register(httpd_handle_t s){httpd_uri_t u={};u.uri="/api/direct-test";u.method=HTTP_GET;u.handler=api;httpd_register_uri_handler(s,&u);u.method=HTTP_POST;httpd_register_uri_handler(s,&u);}
#endif
