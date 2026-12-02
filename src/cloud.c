#include "cloud.h"
#include "fontpack.h"
#include "frame.h"
#include "nas.h"
#include "calendar.h"
#include "carousel.h"
#include "epd_drv.h"
#include "netif_ap.h"
#include "power.h"
#include "cJSON.h"
#include "nvs.h"
#include "esp_http_client.h"
#include "cloud_roots.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <sys/time.h>
#include <ctype.h>
#include <math.h>

typedef struct {uint32_t version;bool enabled;int mode,tz,style;double lat,lon;char city[96],client[40],tenant[64];} Config;
static Config cfg={.version=1,.enabled=false,.mode=0,.tz=480,.style=0,.lat=0,.lon=0,.city="",.client="",.tenant="common"};
typedef struct {uint32_t version;bool enabled;bool random;bool cover;unsigned interval;char url[256],category[80];} Gallery;
static Gallery gallery={.version=1,.interval=300,.random=true,.cover=true};
static cJSON *gallery_categories;
static bool gallery_calendar,gallery_multi;
static char gallery_selected[272];
static char gallery_message[160]="尚未配置网络图库",gallery_last[48];
static int gallery_http;
static bool gallery_catalog_pending;
static char gallery_catalog_message[160];
static int gallery_save(void);
static char gallery_token[129];
#include "gallery_crypto.h"
/* Single worker owns this workspace; keep large AAD off the TLS call stack. */
static GalleryCrypto gallery_secure;
static void gallery_identity(char id[13]){uint8_t mac[6];esp_read_mac(mac,ESP_MAC_WIFI_STA);snprintf(id,13,"%02X%02X%02X%02X%02X%02X",mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);}
static SemaphoreHandle_t mux;
static unsigned generation=1,hold=0;
static bool one_shot=false;
static int theme_accent=2,theme_background=1;
static int job=0;
static bool running,working;
static unsigned worker_stack_free;
static void launch(void);
static char network_error[120];
static int last_http,last_tls,last_socket,last_tls_api;
static char query[128],message[240]="请获取天气后预览";
static int64_t next_at,weather_fetched_at;
static cJSON *cities,*weather;
static char weather_at[32],weather_city[96];
static double weather_lat,weather_lon;
static int64_t last_sync;
static bool weather_cached;
static int64_t weather_epoch;
typedef struct {uint32_t version;int32_t tz;int64_t epoch;double lat,lon;float temp;int32_t code;char city[96],at[32];int32_t days;float lo[7],hi[7];int32_t codes[7];char dates[7][11];} WeatherCache;
#include "weather_face.h"
static void lock(void){xSemaphoreTake(mux,portMAX_DELAY);}static void unlock(void){xSemaphoreGive(mux);}
static const char *str(const cJSON *j,const char *key){const cJSON *v=cJSON_GetObjectItemCaseSensitive(j,key);return cJSON_IsString(v)?v->valuestring:"";}
static void note(const char *s){lock();strlcpy(message,s,sizeof(message));unlock();}
static bool current(unsigned g){lock();bool ok=(cfg.enabled||one_shot)&&!hold&&generation==g;unlock();return ok;}
static int save_config(void){nvs_handle_t h;esp_err_t e=nvs_open("moink",NVS_READWRITE,&h);if(e!=ESP_OK)return e;e=nvs_set_blob(h,"cloud_cfg",&cfg,sizeof(cfg));uint8_t theme[2]={theme_accent,theme_background};if(e==ESP_OK)e=nvs_set_blob(h,"weather_theme",theme,sizeof(theme));if(e==ESP_OK)e=nvs_commit(h);nvs_close(h);return e;}
bool cloud_enabled(void){if(!mux)return false;lock();bool on=cfg.enabled||gallery.enabled||working||job;unlock();return on;}
void cloud_manual_begin(void){if(!mux)return;lock();hold++;generation++;unlock();}
void cloud_manual_end(bool accepted){if(!mux)return;lock();if(accepted){cfg.enabled=false;gallery.enabled=false;gallery_save();generation++;save_config();strlcpy(message,"手动传图成功，日历天气自动更新已停止",sizeof(message));}if(hold)hold--;unlock();}
static char *encode(const char *s){size_t n=strlen(s);char *p=malloc(n*3+1);if(!p)return NULL;char *w=p;static const char hex[]="0123456789ABCDEF";for(size_t i=0;i<n;i++){unsigned c=(unsigned char)s[i];if(isalnum(c)||c=='-'||c=='_'||c=='.'||c=='~')*w++=c;else{*w++='%';*w++=hex[c>>4];*w++=hex[c&15];}}*w=0;return p;}
/* HTTPS is worker-only: certificate validation is always enabled, redirects disabled. */
static cJSON *https_json_once(const char *url,int *status){
    netif_network_lock();
    vTaskDelay(pdMS_TO_TICKS(20)); /* Let a cancelled NAS task release its stack. */
    lock();network_error[0]=0;last_http=last_tls=last_socket=last_tls_api=0;unlock();
    *status=0;
    static const char *protocols[]={"http/1.1",NULL};
    bool catalog=gallery.url[0]&&!strncmp(url,gallery.url,strlen(gallery.url))&&!strcmp(url+strlen(gallery.url),"/api/catalog");
    esp_http_client_config_t hc={.url=url,.timeout_ms=15000,.disable_auto_redirect=true,.cert_pem=catalog?gallery_roots_pem:meteo_roots_pem,.buffer_size=1024,.buffer_size_tx=1024,.alpn_protos=protocols};
    esp_http_client_handle_t h=esp_http_client_init(&hc);if(!h){lock();strlcpy(network_error,"HTTPS 初始化失败，内存不足",sizeof(network_error));unlock();netif_network_unlock();return NULL;}
    esp_http_client_set_header(h,"User-Agent","SummerInk/1.14.1");
    GalleryCrypto *secure=&gallery_secure;
    if(catalog&&!gallery_crypto_headers(h,url,gallery_token,secure)){esp_http_client_cleanup(h);netif_network_unlock();return NULL;}
    char *buf=NULL;int off=0,cap=2048;bool complete=false;
    esp_err_t opened=esp_http_client_open(h,0);
    if(opened==ESP_OK){
        if(esp_http_client_fetch_headers(h)>=0){*status=esp_http_client_get_status_code(h);buf=malloc(cap+1);if(buf){
            for(;;){if(off==cap){if(cap==16384)break;int next=cap*2;char *grown=realloc(buf,next+1);if(!grown)break;buf=grown;cap=next;}int n=esp_http_client_read(h,buf+off,cap-off);if(n<0)break;if(!n){complete=true;break;}off+=n;power_activity();}
            buf[off]=0;
        }}
    }
    int tls=0,flags=0,sockerr=esp_http_client_get_errno(h);esp_err_t tls_api=esp_http_client_get_and_clear_last_tls_error(h,&tls,&flags);
    lock();last_http=*status;last_tls=tls;last_socket=sockerr;last_tls_api=tls_api;
    if(opened!=ESP_OK&&tls_api==0x8001)strlcpy(network_error,"域名解析失败，请检查路由器DNS后重试",sizeof(network_error));
    else if(opened!=ESP_OK)snprintf(network_error,sizeof(network_error),"连接失败 %d / TLS %04X / 底层 %d / 网络 %d",(int)opened,(unsigned)abs(tls),(int)tls_api,sockerr);
    else if(!complete)strlcpy(network_error,"响应读取失败或内存不足",sizeof(network_error));
    else if(*status!=200)snprintf(network_error,sizeof(network_error),"服务返回 HTTP %d",*status);
    unlock();
    esp_http_client_close(h);esp_http_client_cleanup(h);netif_network_unlock();
    if(complete&&catalog&&secure->enabled&&!gallery_crypto_json(secure,buf,&off)){complete=false;*status=0;strlcpy(network_error,"加密响应验证失败，请更新图库服务器",sizeof(network_error));}
    cJSON *result=complete?cJSON_Parse(buf):NULL;mbedtls_platform_zeroize(secure,sizeof(*secure));free(buf);return result;
}
/* Recreate and clean up every client before retrying; never retry HTTP 4xx. */
static cJSON *https_json(const char *url,int *status){
    for(int attempt=0;attempt<2;attempt++){
        power_activity();cJSON *j=https_json_once(url,status);
        if(j&&*status==200)return j;
        bool again=attempt==0&&(*status==0||*status>=500);
        if(!again)return j;
        cJSON_Delete(j);note("连接暂时失败，正在重试（2/2）…");vTaskDelay(pdMS_TO_TICKS(800));
    }
    return NULL;
}
static int weather_age(void){
    int64_t age=weather_cached?(int64_t)time(NULL)-cfg.tz*60-weather_epoch:(esp_timer_get_time()-weather_fetched_at)/1000000;
    return age<0||age>2147483647?-1:(int)age;
}
static bool weather_stale(void){int age=weather_age();return !weather||age<0||age>3600;}
static int64_t weather_store(const Config *c,const cJSON *j){
    WeatherCache w={.version=1,.tz=c->tz,.epoch=(int64_t)time(NULL)-c->tz*60,.lat=c->lat,.lon=c->lon};
    const cJSON *cur=cJSON_GetObjectItem(j,"current"),*daily=cJSON_GetObjectItem(j,"daily");
    w.temp=cJSON_GetObjectItem(cur,"temperature_2m")->valuedouble;w.code=cJSON_GetObjectItem(cur,"weather_code")->valueint;
    strlcpy(w.city,c->city,sizeof(w.city));strlcpy(w.at,str(cur,"time"),sizeof(w.at));
    w.days=cJSON_GetArraySize(cJSON_GetObjectItem(daily,"temperature_2m_min"));if(w.days>7)w.days=7;
    for(int i=0;i<w.days;i++){
        cJSON *lo=cJSON_GetArrayItem(cJSON_GetObjectItem(daily,"temperature_2m_min"),i),*hi=cJSON_GetArrayItem(cJSON_GetObjectItem(daily,"temperature_2m_max"),i),*code=cJSON_GetArrayItem(cJSON_GetObjectItem(daily,"weather_code"),i),*date=cJSON_GetArrayItem(cJSON_GetObjectItem(daily,"time"),i);
        if(!cJSON_IsNumber(lo)||!cJSON_IsNumber(hi))return 0;
        w.lo[i]=lo->valuedouble;w.hi[i]=hi->valuedouble;w.codes[i]=cJSON_IsNumber(code)?code->valueint:0;
        strlcpy(w.dates[i],cJSON_IsString(date)?date->valuestring:w.at,sizeof(w.dates[i]));
    }
    nvs_handle_t h;if(nvs_open("moink",NVS_READWRITE,&h)==ESP_OK){if(nvs_set_blob(h,"weather_cache",&w,sizeof(w))==ESP_OK)nvs_commit(h);nvs_close(h);}
    return w.epoch;
}
static void weather_load(void){
    WeatherCache w;nvs_handle_t h;size_t n=sizeof(w);if(nvs_open("moink",NVS_READONLY,&h)!=ESP_OK)return;
    int e=nvs_get_blob(h,"weather_cache",&w,&n);nvs_close(h);
    w.city[95]=w.at[31]=0;
    if(e!=ESP_OK||n!=sizeof(w)||w.version!=1||w.days<1||w.days>7||w.epoch<1700000000||w.epoch>4102444800||strlen(w.at)<16||!cfg.city[0]||w.tz!=cfg.tz||strcmp(w.city,cfg.city)||w.lat!=cfg.lat||w.lon!=cfg.lon||!isfinite(w.temp))return;
    for(int i=0;i<w.days;i++)if(!isfinite(w.lo[i])||!isfinite(w.hi[i])||w.lo[i]>w.hi[i])return;
    cJSON *j=cJSON_CreateObject(),*cur=cJSON_CreateObject(),*daily=cJSON_CreateObject();
    if(!j||!cur||!daily){cJSON_Delete(j);cJSON_Delete(cur);cJSON_Delete(daily);return;}
    cJSON_AddItemToObject(j,"current",cur);cJSON_AddItemToObject(j,"daily",daily);
    cJSON_AddNumberToObject(cur,"temperature_2m",w.temp);cJSON_AddNumberToObject(cur,"weather_code",w.code);cJSON_AddStringToObject(cur,"time",w.at);
    cJSON *lo=cJSON_AddArrayToObject(daily,"temperature_2m_min"),*hi=cJSON_AddArrayToObject(daily,"temperature_2m_max"),*codes=cJSON_AddArrayToObject(daily,"weather_code"),*dates=cJSON_AddArrayToObject(daily,"time");
    for(int i=0;i<w.days;i++){w.dates[i][10]=0;cJSON_AddItemToArray(lo,cJSON_CreateNumber(w.lo[i]));cJSON_AddItemToArray(hi,cJSON_CreateNumber(w.hi[i]));cJSON_AddItemToArray(codes,cJSON_CreateNumber(w.codes[i]));cJSON_AddItemToArray(dates,cJSON_CreateString(w.dates[i]));}
    weather=j;weather_epoch=w.epoch;weather_cached=true;weather_lat=w.lat;weather_lon=w.lon;strlcpy(weather_city,w.city,sizeof(weather_city));strlcpy(weather_at,w.at,sizeof(weather_at));
}
static void net_note(const char *context){char text[240];lock();snprintf(text,sizeof(text),"%s：%s",context,network_error[0]?network_error:"服务数据格式无效");unlock();note(text);}

static bool weather_fetch(const Config *c){
    if(!c->city[0]){note("请先搜索并选择天气城市");return false;}lock();cJSON_Delete(cities);cities=NULL;unlock();char url[512];snprintf(url,sizeof(url),"https://api.open-meteo.com/v1/forecast?latitude=%.5f&longitude=%.5f&current=temperature_2m,weather_code&daily=weather_code,temperature_2m_max,temperature_2m_min&timezone=auto&forecast_days=7",c->lat,c->lon);int status;cJSON *j=https_json(url,&status);if(status!=200||!cJSON_IsNumber(cJSON_GetObjectItem(cJSON_GetObjectItem(j,"current"),"temperature_2m"))||!cJSON_IsNumber(cJSON_GetObjectItem(cJSON_GetObjectItem(j,"current"),"weather_code"))||!cJSON_IsArray(cJSON_GetObjectItem(cJSON_GetObjectItem(j,"daily"),"temperature_2m_min"))){cJSON_Delete(j);lock();if(weather)weather_cached=true;unlock();net_note("天气获取失败");return false;}
    int64_t fetched_epoch=weather_store(c,j);
    lock();weather_epoch=fetched_epoch;weather_cached=false;cJSON_Delete(weather);weather=j;weather_lat=c->lat;weather_lon=c->lon;weather_fetched_at=esp_timer_get_time();strlcpy(weather_city,c->city,sizeof(weather_city));strlcpy(weather_at,str(cJSON_GetObjectItem(j,"current"),"time"),sizeof(weather_at));unlock();return true;
}
static bool today(struct tm *date){int y,m,d,hh,mm,ss,wd;if(!calendar_clock_synced())calendar_sntp_run();if(!calendar_today(&y,&m,&d,&hh,&mm,&ss,&wd))return false;memset(date,0,sizeof(*date));date->tm_year=y-1900;date->tm_mon=m-1;date->tm_mday=d;date->tm_hour=hh;date->tm_min=mm;date->tm_wday=wd;return true;}
typedef struct {Config cfg;struct tm date;unsigned generation;} Draw;
static int draw(uint8_t *fb,void *data){
    Draw *d=data;if(!current(d->generation))return -1;
    const epd_profile_t *p=epd_profile();int fw=p->w,fh=p->h;
    memset(fb,0x55,fw*fh/4);if(!fontpack_begin())return -1;
    lock();cJSON *copy=cJSON_Duplicate(weather,true);unlock();
    if(!copy){fontpack_end();return -1;}
    cJSON *cur=cJSON_GetObjectItem(copy,"current"),*daily=cJSON_GetObjectItem(copy,"daily");
    cJSON *temp=cJSON_GetObjectItem(cur,"temperature_2m"),*code=cJSON_GetObjectItem(cur,"weather_code");
    int style=d->cfg.style;
    WeatherFace face={.year=d->date.tm_year+1900,.month=d->date.tm_mon+1,.day=d->date.tm_mday,.wday=d->date.tm_wday,.style=style,.accent=theme_accent,.background=theme_background,.ready=cJSON_IsNumber(temp),.cached=weather_cached,.city=d->cfg.city,.updated=weather_at,.temp=temp?temp->valuedouble:0,.code=code?code->valueint:0};
    face.days=cJSON_GetArraySize(cJSON_GetObjectItem(daily,"temperature_2m_min"));if(face.days>7)face.days=7;
    for(int k=0;k<face.days;k++){cJSON *lo=cJSON_GetArrayItem(cJSON_GetObjectItem(daily,"temperature_2m_min"),k),*hi=cJSON_GetArrayItem(cJSON_GetObjectItem(daily,"temperature_2m_max"),k),*wc=cJSON_GetArrayItem(cJSON_GetObjectItem(daily,"weather_code"),k),*at=cJSON_GetArrayItem(cJSON_GetObjectItem(daily,"time"),k);face.lo[k]=lo?lo->valuedouble:0;face.hi[k]=hi?hi->valuedouble:0;face.codes[k]=wc?wc->valueint:0;strlcpy(face.dates[k],cJSON_IsString(at)?at->valuestring:"",sizeof(face.dates[k]));}
    weather_face_draw(fb,fw,fh,&face);
    cJSON_Delete(copy);bool ok=fontpack_end();return ok&&current(d->generation)?0:-1;
}

static void refresh(const Config *c,unsigned g){
    if(!fontpack_ready()){note("请先在设置中安装中文字体包");return;}lock();bool cached=weather&&!strcmp(weather_city,c->city)&&weather_lat==c->lat&&weather_lon==c->lon&&((one_shot&&!weather_stale())||(!weather_cached&&esp_timer_get_time()-weather_fetched_at<600000000LL));unlock();note("正在获取天气");if(!cached&&!weather_fetch(c))return;
    Draw d={.cfg=*c,.generation=g};if(!today(&d.date)||!current(g))return;note("正在更新墨水屏");const epd_profile_t *p=epd_profile();if(!frame_render_display(p->w,p->h,draw,&d)){last_sync=esp_timer_get_time();note(weather_cached?"已更新，使用上次天气缓存，请留意更新时间":c->enabled?"已更新，下次约 15 分钟后同步":"已更新，自动更新未开启");}else{const char *e=fontpack_error();note(*e?e:"屏幕更新失败或已取消");}
}
#include "gallery.inc"
static void worker(void *arg){(void)arg;unsigned scheduled=0,gallery_scheduled=0;int64_t gallery_next=0;for(;;){
    lock();Config c=cfg;unsigned g=generation;int action=job;job=0;char search[128];strlcpy(search,query,sizeof(search));bool on=c.enabled&&!hold;bool gon=gallery.enabled&&!hold;unsigned interval=gallery.interval;unlock();
    bool due=action==4||(on&&(g!=scheduled||esp_timer_get_time()>=next_at));bool gdue=action==6||(action!=7&&gon&&(g!=gallery_scheduled||esp_timer_get_time()>=gallery_next));lock();working=action||due||gdue;unlock();
    if(action||due||gdue){
        /* DHCP/DNS arrive asynchronously after boot. Retain requests until STA
         * is usable instead of displaying a misleading TLS error for one minute. */
        if(!netif_sta_up()){
            lock();if(action&&generation==g&&!job)job=action;working=false;
            if(action==7)strlcpy(gallery_catalog_message,"等待Wi-Fi联网，连上后自动加载分类",sizeof(gallery_catalog_message));
            unlock();if(action==7||gdue)gallery_note("等待Wi-Fi联网，连上后自动重试");else note("等待Wi-Fi联网，连上后自动重试");
            power_activity();vTaskDelay(pdMS_TO_TICKS(500));continue;
        }
        power_activity();nas_manual_begin();
        /* Cancel the NAS transfer, wait for its network lock and task stack. */
        netif_network_lock();netif_network_unlock();vTaskDelay(pdMS_TO_TICKS(650));
        if(action==3){char *q=encode(search);if(q){char url[640];snprintf(url,sizeof(url),"https://geocoding-api.open-meteo.com/v1/search?name=%s&count=8&language=zh&format=json",q);free(q);int status;cJSON *j=https_json(url,&status);lock();cJSON_Delete(cities);cities=status==200?cJSON_Duplicate(cJSON_GetObjectItem(j,"results"),true):NULL;if(!cities)cities=cJSON_CreateArray();unlock();cJSON_Delete(j);if(status==200&&cJSON_GetArraySize(cities))note("请选择搜索结果中的城市");else if(status==200)note("未找到城市，请尝试完整名称或拼音");else net_note("城市搜索失败");}}
        if(action==7){if(!calendar_clock_synced())calendar_sntp_run();char url[300];snprintf(url,sizeof(url),"%s/api/catalog",gallery.url);int status;cJSON *j=https_json(url,&status);const cJSON *items=cJSON_GetObjectItem(j,"categories");lock();cJSON_Delete(gallery_categories);gallery_categories=status==200&&cJSON_IsArray(items)?cJSON_Duplicate(items,true):NULL;gallery_calendar=gallery_categories&&cJSON_IsTrue(cJSON_GetObjectItem(j,"calendar"));gallery_multi=gallery_categories&&cJSON_IsTrue(cJSON_GetObjectItem(j,"multi_category"));if(gallery_calendar&&gallery.interval!=900&&gallery.interval!=1800&&gallery.interval!=3600&&gallery.interval!=14400&&gallery.interval!=43200&&gallery.interval!=86400){gallery.interval=86400;gallery.random=false;gallery_save();}unlock();cJSON_Delete(j);gallery_http=status;if(gallery_categories)gallery_note("分类已加载，请选择分类");else if(status==401)gallery_note("授权失败（401）：检查Token、设备ID、有效期及撤销状态");else if(status==403)gallery_note("访问被拦截（403）：请检查Cloudflare访问规则");else if(!status){char text[160];snprintf(text,sizeof(text),"分类连接失败：%.120s",network_error);gallery_note(text);}else gallery_note("分类加载失败：网址需指向兼容图库接口");lock();strlcpy(gallery_catalog_message,gallery_message,sizeof(gallery_catalog_message));gallery_catalog_pending=job==7;unlock();}
        if(gdue){if(!calendar_clock_synced())calendar_sntp_run();lock();cfg.enabled=false;save_config();unlock();carousel_set_off();calendar_set_off();bool ok=gallery_run(g);gallery_scheduled=g;time_t wall=time(NULL);unsigned wait=ok?(wall>1700000000?interval-(unsigned)(wall%interval):interval):60;gallery_next=esp_timer_get_time()+(int64_t)wait*1000000;}
        if(action==5){note("正在获取天气");if(weather_fetch(&c))note("天气已获取，请核对版式后推送");}
        if(due){lock();one_shot=action==4;unlock();carousel_set_off();calendar_set_off();refresh(&c,g);lock();one_shot=false;unlock();scheduled=g;next_at=esp_timer_get_time()+900000000LL;}
        nas_manual_end(due||gdue);
        lock();worker_stack_free=uxTaskGetStackHighWaterMark(NULL);unlock();
    }
    lock();working=false;bool idle=!cfg.enabled&&!gallery.enabled&&!job;if(idle)running=false;unlock();if(idle){power_activity();vTaskDelete(NULL);return;}vTaskDelay(pdMS_TO_TICKS(500));
}}
static void launch(void){lock();bool start=!running&&(job||cfg.enabled||gallery.enabled);if(start)running=true;unlock();if(start&&xTaskCreate(worker,"cloud_sync",10240,NULL,3,NULL)!=pdPASS){lock();running=false;job=0;unlock();note("内存不足，天气任务未启动，请暂停轮播后重试");}}
static cJSON *state(void){lock();cJSON *j=cJSON_CreateObject();cJSON_AddBoolToObject(j,"busy",working||job);cJSON_AddBoolToObject(j,"enabled",cfg.enabled);cJSON_AddNumberToObject(j,"mode",cfg.mode);cJSON_AddNumberToObject(j,"style",cfg.style);cJSON_AddNumberToObject(j,"accent",theme_accent);cJSON_AddNumberToObject(j,"background",theme_background);cJSON_AddStringToObject(j,"city",cfg.city);cJSON_AddNumberToObject(j,"latitude",cfg.lat);cJSON_AddNumberToObject(j,"longitude",cfg.lon);cJSON_AddStringToObject(j,"status",message);cJSON_AddStringToObject(j,"weather_time",weather_at);cJSON_AddStringToObject(j,"weather_city",weather_city);if(cities)cJSON_AddItemToObject(j,"cities",cJSON_Duplicate(cities,true));if(weather)cJSON_AddItemToObject(j,"weather",cJSON_Duplicate(weather,true));cJSON_AddNumberToObject(j,"last_sync_s",last_sync/1000000);cJSON_AddNumberToObject(j,"http_status",last_http);cJSON_AddNumberToObject(j,"tls_error",last_tls);cJSON_AddNumberToObject(j,"socket_error",last_socket);cJSON_AddNumberToObject(j,"tls_api_error",last_tls_api);cJSON_AddBoolToObject(j,"weather_cached",weather_cached);cJSON_AddBoolToObject(j,"weather_stale",weather_stale());cJSON_AddStringToObject(j,"weather_source","Open-Meteo");unlock();cJSON_AddBoolToObject(j,"font_ready",fontpack_ready());return j;}
static esp_err_t api(httpd_req_t *r){power_activity();if(r->method==HTTP_POST){if(r->content_len>2048)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"length");char *buf=calloc(1,r->content_len+1);if(!buf)return ESP_FAIL;size_t off=0;while(off<r->content_len){int n=httpd_req_recv(r,buf+off,r->content_len-off);if(n<=0){free(buf);return ESP_FAIL;}off+=n;}cJSON *j=cJSON_Parse(buf);free(buf);cJSON *epoch=cJSON_GetObjectItem(j,"epoch"),*zone=cJSON_GetObjectItem(j,"tz");if(cJSON_IsNumber(epoch)&&epoch->valuedouble>1700000000&&epoch->valuedouble<4102444800&&cJSON_IsNumber(zone)&&zone->valueint>=-840&&zone->valueint<=840){calendar_set_tz_minutes(zone->valueint);struct timeval tv={.tv_sec=(time_t)epoch->valuedouble+zone->valueint*60};settimeofday(&tv,NULL);}const char *action=str(j,"action");
        if(!strcmp(action,"configure")){lock();Config next=cfg;unlock();const char *city=str(j,"city");cJSON *enabled=cJSON_GetObjectItem(j,"enabled"),*tz=cJSON_GetObjectItem(j,"tz"),*lat=cJSON_GetObjectItem(j,"latitude"),*lon=cJSON_GetObjectItem(j,"longitude");bool valid=cJSON_IsBool(enabled)&&cJSON_IsNumber(tz)&&tz->valueint>=-840&&tz->valueint<=840&&cJSON_IsNumber(lat)&&lat->valuedouble>=-90&&lat->valuedouble<=90&&cJSON_IsNumber(lon)&&lon->valuedouble>=-180&&lon->valuedouble<=180&&strlen(city)<96&&city[0];
            if(!valid){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"invalid configuration");}
            cJSON *style=cJSON_GetObjectItem(j,"style");next.style=cJSON_IsNumber(style)&&style->valueint>=0&&style->valueint<=4?style->valueint:0;next.enabled=cJSON_IsTrue(enabled);next.mode=0;next.tz=tz->valueint;next.lat=lat->valuedouble;next.lon=lon->valuedouble;strlcpy(next.city,city,sizeof(next.city));
            int accent=theme_accent,background=theme_background;cJSON *ac=cJSON_GetObjectItem(j,"accent"),*bg=cJSON_GetObjectItem(j,"background");
            if((ac&&(!cJSON_IsNumber(ac)||ac->valuedouble!=ac->valueint||ac->valueint<0||ac->valueint>3))||(bg&&(!cJSON_IsNumber(bg)||bg->valuedouble!=bg->valueint||bg->valueint<0||bg->valueint>3))){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"invalid theme");}
            if(ac){accent=ac->valueint;}
            if(bg){background=bg->valueint;}
            if(accent==background){accent=face_contrast(background);}
            lock();if(working||job){unlock();cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"busy");}Config old=cfg;int old_ac=theme_accent,old_bg=theme_background;cfg=next;theme_accent=accent;theme_background=background;int e=save_config();if(e!=ESP_OK){cfg=old;theme_accent=old_ac;theme_background=old_bg;}else{generation++;next_at=0;}unlock();if(e!=ESP_OK){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"save failed");}calendar_set_tz_minutes(next.tz);cJSON *now=cJSON_GetObjectItem(j,"epoch");if(cJSON_IsNumber(now)&&now->valuedouble>1700000000&&now->valuedouble<4102444800){struct timeval tv={.tv_sec=(time_t)now->valuedouble+cfg.tz*60,.tv_usec=0};settimeofday(&tv,NULL);}if(next.enabled){lock();gallery.enabled=false;gallery_save();unlock();nas_manual_begin();nas_manual_end(true);carousel_set_off();calendar_set_off();}note(next.enabled?"已开启后台更新，约每 15 分钟同步":"后台更新已关闭");
        }else{int request=!strcmp(action,"search")?3:!strcmp(action,"refresh")?4:!strcmp(action,"preview")?5:0;if(!request){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"action");}lock();if(job||working){unlock();cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"busy");}job=request;if(request==3)strlcpy(query,str(j,"query"),sizeof(query));if(request==4)next_at=0;unlock();}
        cJSON_Delete(j);launch();
    }cJSON *j=state();char *text=cJSON_PrintUnformatted(j);cJSON_Delete(j);if(!text)return ESP_FAIL;httpd_resp_set_type(r,"application/json");httpd_resp_set_hdr(r,"Cache-Control","no-store");esp_err_t e=httpd_resp_sendstr(r,text);free(text);return e;
}
void cloud_register(httpd_handle_t s){fontpack_register(s);httpd_uri_t gu={.uri="/api/gallery",.method=HTTP_GET,.handler=gallery_api};httpd_register_uri_handler(s,&gu);gu.method=HTTP_POST;httpd_register_uri_handler(s,&gu);httpd_uri_t u={.uri="/api/cloud",.method=HTTP_GET,.handler=api};httpd_register_uri_handler(s,&u);u.method=HTTP_POST;httpd_register_uri_handler(s,&u);}
void cloud_init(void){if(mux)return;mux=xSemaphoreCreateMutex();if(!mux)return;nvs_handle_t h;if(nvs_open("moink",NVS_READWRITE,&h)==ESP_OK){Config c;size_t n=sizeof(c);if(nvs_get_blob(h,"cloud_cfg",&c,&n)==ESP_OK&&n==sizeof(c)&&c.version==1)cfg=c;if(cfg.mode){cfg.mode=0;cfg.enabled=false;}cfg.client[0]=0;cfg.tenant[0]=0;if(cfg.style<0||cfg.style>4)cfg.style=0;n=sizeof(gallery);Gallery stored;if(nvs_get_blob(h,"gallery_cfg",&stored,&n)==ESP_OK&&n==sizeof(stored)&&stored.version==1&&stored.interval>=60&&stored.interval<=86400){stored.url[255]=0;stored.category[79]=0;gallery=stored;if(gallery.enabled)cfg.enabled=false;}n=sizeof(gallery_selected);if(nvs_get_str(h,"gallery_select",gallery_selected,&n)!=ESP_OK)strlcpy(gallery_selected,gallery.category,sizeof(gallery_selected));gallery_selected[271]=0;n=sizeof(gallery_token);if(nvs_get_str(h,"gallery_token",gallery_token,&n)!=ESP_OK)gallery_token[0]=0;gallery_token[128]=0;uint8_t theme[2];n=sizeof(theme);if(nvs_get_blob(h,"weather_theme",theme,&n)==ESP_OK&&n==2&&theme[0]<4&&theme[1]<4){theme_accent=theme[0];theme_background=theme[1];if(theme_accent==theme_background)theme_accent=face_contrast(theme_background);}nvs_erase_key(h,"ms_refresh");nvs_commit(h);nvs_close(h);}weather_load();}
void cloud_start(void){cloud_init();if(mux)launch();}
