/* LAN discovery/configuration. Image reception remains in frame.c. */
#include "lan.h"
#include "nas.h"
#include "netif_ap.h"
#include "power.h"
#include "version.h"
#include "esp_wifi.h"
#include "esp_mac.h"
#include "nvs.h"
#include "cJSON.h"
#include "lwip/sockets.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "captive.h"

esp_err_t lan_fallback(httpd_req_t *req) {
    if (captive_probe_redirect(req)) return ESP_OK;
    return httpd_resp_send_err(req,HTTPD_404_NOT_FOUND,"Not found");
}

esp_err_t lan_portal(httpd_req_t *req) {
    power_activity();
    httpd_resp_set_status(req,"302 Found");httpd_resp_set_hdr(req,"Location","/settings#lan");return httpd_resp_send(req,NULL,0);

}

static esp_err_t send_json(httpd_req_t *req, cJSON *j) {
    if (!j) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "memory");
    char *s = cJSON_PrintUnformatted(j); cJSON_Delete(j);
    if (!s) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "memory");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t e = httpd_resp_sendstr(req, s); free(s); return e;
}
static cJSON *identity(void) {
    uint8_t mac[6]; char id[18]; esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(id, sizeof(id), "%02X%02X%02X%02X%02X%02X", MAC2STR(mac));
    cJSON *j = cJSON_CreateObject();
    cJSON_AddStringToObject(j, "product", "XcInk");
    cJSON_AddStringToObject(j, "id", id);
    cJSON_AddStringToObject(j, "name", netif_ap_ssid());
    cJSON_AddStringToObject(j, "version", MOINK_VERSION);
    cJSON_AddStringToObject(j, "ip", netif_sta_ip() ? netif_sta_ip() : "192.168.4.1");
    return j;
}
static esp_err_t discover(httpd_req_t *r) { return send_json(r, identity()); }

static esp_err_t scan(httpd_req_t *r) {
    /* Asynchronous scan: HTTP task stays available for uploads/status. */
    power_activity();
    int state = netif_scan_poll();
    cJSON *j = cJSON_CreateObject();
    cJSON_AddBoolToObject(j, "scanning", state == 0);
    cJSON *a = cJSON_AddArrayToObject(j, "networks");
    if (state < 0) cJSON_AddStringToObject(j, "error", "WiFi busy; retry");
    if (state > 0) {
        uint16_t n = 24; wifi_ap_record_t *aps = calloc(n, sizeof(*aps));
        if (aps && esp_wifi_scan_get_ap_records(&n, aps) == ESP_OK) {
            for (int i=0; i<n; i++) {
                if (!aps[i].ssid[0]) continue;
                cJSON *v = cJSON_CreateObject();
                cJSON_AddStringToObject(v, "ssid", (char *)aps[i].ssid);
                cJSON_AddNumberToObject(v, "rssi", aps[i].rssi);
                cJSON_AddBoolToObject(v, "open", aps[i].authmode == WIFI_AUTH_OPEN);
                cJSON_AddItemToArray(a, v);
            }
        }
        free(aps);
    }
    return send_json(r, j);
}

static esp_err_t library(httpd_req_t *r) {
    power_activity();
    if(r->method==HTTP_GET) return send_json(r,nas_status());
    if(!r->content_len||r->content_len>3072) return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"length");
    char *body=calloc(1,r->content_len+1);if(!body)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"memory");
    size_t off=0;while(off<r->content_len){int n=httpd_req_recv(r,body+off,r->content_len-off);if(n<=0){free(body);return ESP_FAIL;}off+=n;}
    cJSON *j=cJSON_Parse(body);free(body);char err[256];bool ok=nas_configure(j,err,sizeof(err));cJSON_Delete(j);
    if(!ok)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,err);
    return send_json(r,nas_status());
}

static void discovery_task(void *arg) {
    int s=socket(AF_INET,SOCK_DGRAM,0);
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(42132),.sin_addr.s_addr=htonl(INADDR_ANY)};
    if(s<0) { vTaskDelete(NULL); return; }
    if(bind(s,(struct sockaddr *)&addr,sizeof(addr))<0) { close(s); vTaskDelete(NULL); return; }
    for(;;) {
        char buf[64]; struct sockaddr_in peer; socklen_t n=sizeof(peer);
        int got=recvfrom(s,buf,sizeof(buf),0,(struct sockaddr *)&peer,&n);
        if(got!=16 || memcmp(buf,"MOINK_DISCOVER_V1",16)) continue;
        cJSON *j=identity(); char *out=cJSON_PrintUnformatted(j); cJSON_Delete(j);
        if(out) { sendto(s,out,strlen(out),0,(struct sockaddr *)&peer,n); free(out); }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
void lan_start(void) { xTaskCreate(discovery_task,"lan_discovery",3072,NULL,3,NULL); }
void lan_register(httpd_handle_t s) {
    httpd_uri_t routes[]={
        {.uri="/smb",.method=HTTP_GET,.handler=lan_portal},
        {.uri="/network",.method=HTTP_GET,.handler=lan_portal},
        {.uri="/api/discovery",.method=HTTP_GET,.handler=discover},
        {.uri="/api/wifi/scan",.method=HTTP_GET,.handler=scan},
        {.uri="/api/library",.method=HTTP_GET,.handler=library},
        {.uri="/api/library",.method=HTTP_POST,.handler=library},
    };
    for(int i=0;i<sizeof(routes)/sizeof(routes[0]);i++) ESP_ERROR_CHECK(httpd_register_uri_handler(s,&routes[i]));
}
