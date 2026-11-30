#include "netif_ap.h"
#include "settings.h"

#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <string.h>
#include <stdio.h>

static const char *TAG = "netif_ap";
static SemaphoreHandle_t network_mutex;
static wifi_ps_type_t network_saved_ps;
void netif_network_lock(void){if(network_mutex)xSemaphoreTake(network_mutex,portMAX_DELAY);esp_wifi_get_ps(&network_saved_ps);esp_wifi_set_ps(WIFI_PS_NONE);}
void netif_network_unlock(void){esp_wifi_set_ps(network_saved_ps);if(network_mutex)xSemaphoreGive(network_mutex);}

#define AP_MAX_CONN 4
/* R1.0.10：信道 1→6。SuperMini 部分批次板载天线阻抗失配 + 40MHz 晶振
   60 次谐波落在 2400~2412MHz（信道 1 频段），信道 6 避开谐波密集区，
   对正常批次无副作用（FB-001）。 */
#define AP_CHANNEL  6

/* STA 连接失败后的重连延时（毫秒）。 */
#define STA_RETRY_MS 5000

static esp_netif_t *s_ap = NULL;
static esp_netif_t *s_sta = NULL;
static char s_ssid[SETT_SSID_MAX];

/* STA 运行态：是否有 IP、点分地址字符串。 */
static volatile bool s_sta_up = false;
static volatile bool s_suspending = false;   /* 入睡流程中：见 netif_sta_suspend_begin */
static char s_sta_ip[16] = "";
static volatile int s_scan = 0;
static bool s_reconfiguring = false;
static esp_timer_handle_t s_retry_timer;

static void retry_connect(void *arg) {
    const moink_settings_t *s=settings_get();
    if (!s_suspending && !s_reconfiguring && s->sta_enable && s->sta_ssid[0]) esp_wifi_connect();
}

void netif_ap_apply_tx_power(void)
{
    /* esp_wifi_set_max_tx_power 单位 0.25dBm：高 18dBm=72 / 中 10dBm=40 /
       低 8.5dBm=34。低档针对天线阻抗失配批次——反射失真随功率升高而加重，
       社区实测降功率反而改善连接（FB-001）。phy 层上限已在 sdkconfig 收到 18。 */
    static const int PWR_QDBM[] = { 72, 40, 34 };
    const moink_settings_t *s = settings_get();
    uint8_t lvl = s->wifi_pwr;
    if (lvl > SETT_WIFI_PWR_LOW) lvl = SETT_WIFI_PWR_HIGH;

    esp_err_t err = esp_wifi_set_max_tx_power((int8_t)PWR_QDBM[lvl]);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "set_max_tx_power(%d) failed: %s", PWR_QDBM[lvl], esp_err_to_name(err));
        return;
    }
    int8_t actual = 0;
    if (esp_wifi_get_max_tx_power(&actual) == ESP_OK)
        ESP_LOGI(TAG, "wifi tx power level %u (%d qdBm, actual %d)", lvl, PWR_QDBM[lvl], (int)actual);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        s_scan = 2;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = (wifi_event_ap_staconnected_t *)data;
        ESP_LOGI(TAG, "station " MACSTR " joined", MAC2STR(e->mac));
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *e = (wifi_event_ap_stadisconnected_t *)data;
        ESP_LOGI(TAG, "station " MACSTR " left", MAC2STR(e->mac));
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        s_sta_up = true;
        esp_ip4addr_ntoa(&e->ip_info.ip, s_sta_ip, sizeof(s_sta_ip));
        esp_netif_dns_info_t dns;char ip[16]="";if(esp_netif_get_dns_info(s_sta,ESP_NETIF_DNS_MAIN,&dns)==ESP_OK&&dns.ip.type==ESP_IPADDR_TYPE_V4)esp_ip4addr_ntoa(&dns.ip.u_addr.ip4,ip,sizeof(ip));wifi_ap_record_t record;int rssi=esp_wifi_sta_get_ap_info(&record)==ESP_OK?record.rssi:0;printf("MOINK_STA_IP=%s DNS=%s RSSI=%d\n",s_sta_ip,ip,rssi);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_sta_up = false;
        s_sta_ip[0] = '\0';
        /* 深睡流程自己停的 WiFi：不重连（此时 WiFi 驱动已停，重连必失败）。 */
        if (s_suspending || s_reconfiguring) return;
        wifi_event_sta_disconnected_t *event = data;printf("MOINK_STA_DOWN reason=%u\n",event->reason);
        if (event->reason == WIFI_REASON_ASSOC_LEAVE) return;
        /* 掉线自动重连：仅当 STA 仍处于启用状态时。 */
        const moink_settings_t *s = settings_get();
        if (s->sta_enable && s->sta_ssid[0]) {
            ESP_LOGW(TAG, "STA disconnected, reconnecting in %d ms", STA_RETRY_MS);
            esp_timer_stop(s_retry_timer);
            esp_err_t e = esp_timer_start_once(s_retry_timer, STA_RETRY_MS * 1000ULL);
            if (e != ESP_OK)
                ESP_LOGW(TAG, "STA reconnect failed: %s", esp_err_to_name(e));
        }
    }
}

void netif_sta_suspend_begin(void)
{
    s_suspending = true;
}

static void build_ssid(char *out, size_t n)
{
    const moink_settings_t *s = settings_get();
    if (s->ap_ssid[0]) {
        strlcpy(out, s->ap_ssid, n);
        return;
    }
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, n, "XcInk-%02X%02X", mac[4], mac[5]);
}

void netif_ap_init(void)
{
    /* 幂等（R1.5.2）：定时自醒路径可能已经为了 SNTP 校时起过一次 WiFi，第二次调用
       必须直接返回 —— esp_event_loop_create_default() 重复调用返回 INVALID_STATE，
       下面的 ESP_ERROR_CHECK 会 abort 重启。 */
    if (s_ap) return;
    network_mutex=xSemaphoreCreateMutex();

    const esp_timer_create_args_t retry_args={.callback=retry_connect,.name="sta_retry"};
    ESP_ERROR_CHECK(esp_timer_create(&retry_args,&s_retry_timer));

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_ap = esp_netif_create_default_wifi_ap();
    /* STA netif 常驻创建（即便当前未启用 STA，后期开启时复用）。 */
    s_sta = esp_netif_create_default_wifi_sta();

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    /* APSTA 共存：STA 未启用时 station 侧不连接，行为等同纯 AP。 */
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));

    netif_ap_apply();
    netif_sta_apply();
}

void netif_ap_apply(void)
{
    const moink_settings_t *s = settings_get();
    build_ssid(s_ssid, sizeof(s_ssid));

    wifi_config_t ap = { 0 };
    strlcpy((char *)ap.ap.ssid, s_ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = (uint8_t)strlen(s_ssid);
    ap.ap.channel = AP_CHANNEL;
    ap.ap.max_connection = AP_MAX_CONN;

    if (s->ap_pass[0]) {
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        strlcpy((char *)ap.ap.password, s->ap_pass, sizeof(ap.ap.password));
    } else {
        ap.ap.authmode = WIFI_AUTH_OPEN;
    }

    /* R1.0.8：运行时改热点配置不再用 ESP_ERROR_CHECK（失败即 abort 重启），
       记录错误并让现有 AP 继续跑。 */
    esp_err_t e1 = esp_wifi_set_config(WIFI_IF_AP, &ap);
    if (e1 != ESP_OK) ESP_LOGE(TAG, "set_config failed: %s", esp_err_to_name(e1));
    esp_err_t e2 = esp_wifi_start();
    if (e2 != ESP_OK) ESP_LOGE(TAG, "wifi start failed: %s", esp_err_to_name(e2));

    netif_ap_apply_tx_power();

    /* DHCP 下发 DNS = 网关自身，captive portal 探测更快命中。 */
    uint32_t dns = esp_ip4addr_aton("192.168.4.1");
    esp_netif_dhcps_option(s_ap, ESP_NETIF_OP_SET,
                           ESP_NETIF_DOMAIN_NAME_SERVER, &dns, sizeof(dns));

    ESP_LOGI(TAG, "SoftAP '%s' up (open=%d, max %d)",
             s_ssid, s->ap_pass[0] == 0, AP_MAX_CONN);
}

void netif_sta_apply(void)
{
    const moink_settings_t *s = settings_get();

    /* 未启用或没填 SSID：断开 STA 侧，回到纯 AP 兜底。 */
    if (!s->sta_enable || !s->sta_ssid[0]) {
        esp_wifi_disconnect();
        s_sta_up = false;
        s_sta_ip[0] = '\0';
        ESP_LOGI(TAG, "STA disabled");
        return;
    }

    s_reconfiguring = true;
    esp_wifi_disconnect();
    s_sta_up = false; s_sta_ip[0] = 0;
    wifi_config_t sta = { 0 };
    memcpy(sta.sta.ssid, s->sta_ssid, strlen(s->sta_ssid));
    if (s->sta_pass[0]) {
        sta.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
        memcpy(sta.sta.password, s->sta_pass, strlen(s->sta_pass));
    } else {
        sta.sta.threshold.authmode = WIFI_AUTH_OPEN;
    }

    esp_err_t e1 = esp_wifi_set_config(WIFI_IF_STA, &sta);
    if (e1 != ESP_OK) {
        s_reconfiguring = false;
        ESP_LOGE(TAG, "sta set_config failed: %s", esp_err_to_name(e1));
        return;
    }
    s_reconfiguring = false;
    esp_err_t e2 = esp_wifi_connect();
    ESP_LOGI(TAG, "STA connecting to '%s' -> %s", s->sta_ssid, esp_err_to_name(e2));
}

bool netif_sta_up(void) { return s_sta_up; }

const char *netif_sta_ip(void) { return s_sta_up ? s_sta_ip : NULL; }

int netif_ap_client_count(void)
{
    wifi_sta_list_t list;
    if (esp_wifi_ap_get_sta_list(&list) != ESP_OK) return 0;
    return list.num;
}

const char *netif_ap_ssid(void) { return s_ssid; }

int netif_scan_poll(void) {
    if (s_scan == 2) { s_scan = 0; return 1; }
    if (s_scan == 1) return 0;
    wifi_scan_config_t cfg = {0};
    s_scan = 1;
    if (esp_wifi_scan_start(&cfg, false) != ESP_OK) { s_scan=0; return -1; }
    return 0;
}
