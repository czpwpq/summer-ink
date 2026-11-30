#include "frame.h"
#include "nas.h"
#include "cloud.h"
#include "epd_drv.h"
#include "power.h"
#include "store.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

static const char *TAG = "frame";

static uint8_t *s_fb = NULL;
/* 实际分配到的容量（字节），不是编译期上限：A1 原生 800x600 那一档在 C3 上
   可能拿不到整块连续内存（见 frame_init），此时它退回 768x552。所有写 s_fb
   的路径都必须拿它当上界。 */
static size_t s_fb_len = 0;
static SemaphoreHandle_t s_fb_mutex = NULL;
static SemaphoreHandle_t s_frame_ready = NULL;

/* 排队的槽位号（>=0 有效）：HTTP 端只登记，显示任务负责真正刷新。 */
static volatile int s_pending_slot = -1;
static portMUX_TYPE s_pending_mux = portMUX_INITIALIZER_UNLOCKED;

/* 最近一次被接受的帧几何（768x552 或 A1 原生 800x600），显示时交给驱动。 */
static uint16_t s_fw = EPD_A1_W, s_fh = EPD_A1_H;
static unsigned recipe_next,recipe_session;
static int64_t recipe_until,recipe_started;

/* CRC-16/CCITT-FALSE：poly 0x1021，init 0xFFFF，无反射、无终异或。 */
static uint16_t crc16_update(uint16_t crc, const uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint16_t)d[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021)
                                 : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

/* 768x552 @2bpp —— A0 与 A1 默认档都要这么多，也是 C3 上稳拿到的尺寸。 */
#define FB_LEN_SEQ552   (EPD_A1_W / 4 * EPD_A1_H)

void frame_init(void)
{
    /* R1.5.4：按当前画像分配，不再按编译期最大帧（EPD_MAX_BUF_LEN = 800x600
       的 120000）分配。实机堆表（336 ms，崩溃前）：
         [0x3fc9de30, 0x3fcc0000) 139728 B，最大连续 118784 B
         [0x3fcc0000, ...)        116496 B，最大连续 114688 B —— 类型不同，分配器不合并
       所以 120000 这一档物理上根本拿不到：R1.5.0 只是靠 .bss 少 1296 字节
       （最大连续 = 120080）富余 80 字节侥幸活着，日历那些静态数据一涨就翻车。 */
    size_t want = epd_profile()->buf_len;
    if (want > STORE_FRAME_MAX) want = STORE_FRAME_MAX;

    s_fb = malloc(want);
    if (!s_fb && want > FB_LEN_SEQ552) {
        s_fb = malloc(FB_LEN_SEQ552);
        if (s_fb) {
            /* 对照档要不起缓冲 —— 退回默认档，宁可得罪 800x600 也不能不开机。 */
            want = FB_LEN_SEQ552;
            epd_set_a1_mode(EPD_A1_MODE_SEQ552);
            ESP_LOGE(TAG, "800x600 buffer unavailable, A1 drive mode forced to seq552");
        }
    }

    /* 锁与信号量无论如何都建：显示任务在 frame_wait() 上要它们，
       缺缓冲时靠 s_fb==NULL 在各入口拒活，不能让它拿空句柄。 */
    s_fb_mutex = xSemaphoreCreateMutex();
    s_frame_ready = xSemaphoreCreateBinary();
    if (!s_fb) {
        /* 绝不 abort()：R1.5.3 的教训是启动期 abort = 崩溃循环 = 新固件被
           bootloader 标 ABORTED 静默回滚，用户只看到「刷了没变化」。
           设备必须活着把错误报给控制页。 */
        ESP_LOGE(TAG, "frame buffer unavailable (%u B), display disabled",
                 (unsigned)want);
        return;
    }
    s_fb_len = want;
    s_fw = epd_profile()->w;
    s_fh = epd_profile()->h;
    /* ERROR 级是故意的：控制台日志只放行 ERROR/WARN（CONFIG_LOG_DEFAULT_LEVEL），
       这一行是以后每次实机排障都能读到「离悬崖还有多远」的唯一入口。 */
    ESP_LOGE(TAG, "boot stat: fb %u bytes, free heap %u, largest block %u",
             (unsigned)s_fb_len,
             (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

size_t frame_buf_len(void)
{
    return s_fb_len;
}

void frame_wait(void)
{
    xSemaphoreTake(s_frame_ready, portMAX_DELAY);
}

/* 锁缓冲 -> 整屏刷新 -> 面板深睡 -> 解锁。成功返回 0。
   显示任务内部使用；外部触发走 frame_queue_slot()。 */
static int frame_display_now(void)
{
    if (!s_fb) return -1;
    if (xSemaphoreTake(s_fb_mutex, portMAX_DELAY) != pdTRUE) return -1;
    int r = epd_display_2bpp_wh(s_fb, s_fw, s_fh);
    xSemaphoreGive(s_fb_mutex);
    if (r == 0) epd_panel_deep_sleep();
    return r;
}

/* R1.0.8：残影清理与显示/传图共用同一 SPI 与 row 缓冲，必须持同一把锁，
   否则清理期间并发传图会命令交错、画面损坏。 */
int frame_clear_cycles(int cycles)
{
    if (xSemaphoreTake(s_fb_mutex, portMAX_DELAY) != pdTRUE) return -1;
    recipe_next=0;
    int r = epd_clear_cycles(cycles);
    xSemaphoreGive(s_fb_mutex);
    if (r == 0) power_activity();
    return r;
}

/* ---------- R1.4.0（FB-017 第二部分）：受控复用（轮播） ---------- */

void frame_unlock(void)
{
    xSemaphoreGive(s_fb_mutex);
}

uint8_t *frame_buf(void)
{
    return s_fb;
}

/* 收帧（头 + 载荷 + CRC）入 s_fb。成功返回 0 且 s_fb_mutex 仍被持有
   （调用方必须 frame_unlock()）；失败返回负值，锁已释放、响应已发出。 */
int frame_recv_locked(httpd_req_t *req, uint16_t *w, uint16_t *h, uint32_t *len)
{
    /* 粗筛按**实际分配到的**容量，不按编译期上限 —— 缓冲可能比 120000 小。 */
    if (!s_fb) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no frame buffer");
        return -1;
    }
    if (req->content_len < (int)(FRAME_HDR_LEN + 1) ||
        req->content_len > (int)(FRAME_HDR_LEN + s_fb_len)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "size mismatch");
        return -1;
    }

    uint8_t hdr[FRAME_HDR_LEN];
    /* httpd_req_recv 单次不保证收满（TCP 分段会短读），必须循环收满 16 字节 */
    size_t got = 0;
    while (got < FRAME_HDR_LEN) {
        int n = httpd_req_recv(req, (char *)(hdr + got), FRAME_HDR_LEN - got);
        if (n <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad header");
            return -1;
        }
        got += (size_t)n;
    }

    if (hdr[0] != FRAME_MAGIC0 || hdr[1] != FRAME_MAGIC1) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad magic");
        return -1;
    }
    if (hdr[2] != FRAME_FMT_VERSION && hdr[2] != FRAME_FMT_VERSION_NATIVE) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "bad version");
        return -1;
    }

    uint16_t width  = (uint16_t)((hdr[4] << 8) | hdr[5]);
    uint16_t height = (uint16_t)((hdr[6] << 8) | hdr[7]);
    uint32_t plen   = ((uint32_t)hdr[8] << 24) | ((uint32_t)hdr[9] << 16) |
                      ((uint32_t)hdr[10] << 8) | hdr[11];
    uint16_t crc_hdr = (uint16_t)((hdr[12] << 8) | hdr[13]);

    /* 载荷长度必须与几何自洽（4 像素/字节），且被当前画像 / A1 模式接受。 */
    if ((width & 3) || plen != (uint32_t)(width / 4) * (uint32_t)height) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "len mismatch");
        return -1;
    }
    if (!epd_frame_geom_ok(width, height, plen)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "unsupported geometry");
        return -1;
    }
    if (req->content_len != (int)(FRAME_HDR_LEN + plen)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "size mismatch");
        return -1;
    }

    /* 面板类型字段（hdr[3]）仅信息性；实际面板由设置决定，不随帧切换。 */

    if (xSemaphoreTake(s_fb_mutex, pdMS_TO_TICKS(60000)) != pdTRUE) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "busy");
        return -1;
    }

    size_t off = 0;
    uint16_t crc = 0xFFFF;
    int err = 0;
    while (off < plen) {
        int n = httpd_req_recv(req, (char *)(s_fb + off), plen - off);
        if (n <= 0) { err = -1; break; }
        power_activity();   /* R1.0.8：传输中途不许空闲休眠 */
        crc = crc16_update(crc, s_fb + off, (size_t)n);
        off += (size_t)n;
    }

    if (err != 0) {
        xSemaphoreGive(s_fb_mutex);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body truncated");
        return -1;
    }
    if (crc != crc_hdr) {
        xSemaphoreGive(s_fb_mutex);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "CRC mismatch");
        return -1;
    }

    if (w) *w = width;
    if (h) *h = height;
    if (len) *len = plen;
    return 0;   /* 锁仍持有，调用方 frame_unlock() */
}

esp_err_t frame_upload_handler(httpd_req_t *req)
{
    power_activity();   /* R1.0.8：上传期间不许空闲休眠 */
    uint16_t width, height;
    uint32_t plen;
    nas_manual_begin();
    cloud_manual_begin();
    if (frame_recv_locked(req, &width, &height, &plen) != 0) {
        nas_manual_end(false);
        cloud_manual_end(false);
        return ESP_OK;
    }                     /* 错误响应已由收帧端发出 */

    nas_manual_end(true);
    cloud_manual_end(true);
    recipe_next=0;
    s_fw = width;                          /* 显示任务据此选写入路径 */
    s_fh = height;
    frame_unlock();

    ESP_LOGI(TAG, "frame accepted: %ux%u (%lu bytes), CRC ok",
             width, height, (unsigned long)plen);
    xSemaphoreGive(s_frame_ready);         /* 唤醒显示任务 */
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "OK");
}

/* Only fixed P7/N8 tables, no arbitrary register/LUT upload. Client supplies
   ordinary CRC-protected 2bpp masks. Every session starts from a new MTP image;
   any normal render, clear, invalid phase, bad frame or expiry cancels it. */
esp_err_t frame_recipe_handler(httpd_req_t *req)
{
    char query[96],value[16],*end;unsigned stage,session=0;
    if(httpd_req_get_url_query_str(req,query,sizeof(query))!=ESP_OK||
       httpd_query_key_value(query,"stage",value,sizeof(value))!=ESP_OK)
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"recipe stage required");
    stage=(unsigned)strtoul(value,&end,10);
    if(!*value||*end||stage>3)return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"recipe stage 0..3");
    if(!stage&&(httpd_query_key_value(query,"profile",value,sizeof(value))!=ESP_OK||strcmp(value,"3")))return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"recipe profile 3 required");
    if(stage&&httpd_query_key_value(query,"session",value,sizeof(value))==ESP_OK){session=(unsigned)strtoul(value,&end,10);if(*end)session=0;}
    if(epd_get_panel()!=EPD_PANEL_A1||epd_get_a1_mode()!=EPD_A1_MODE_SEQ552||frame_pending_display())
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"A1 seq552 idle required");
    power_activity();nas_manual_begin();cloud_manual_begin();
    uint16_t w,h;uint32_t bytes;
    if(frame_recv_locked(req,&w,&h,&bytes)!=0){recipe_next=0;nas_manual_end(false);cloud_manual_end(false);return ESP_OK;}
    bool valid=w==EPD_A1_W&&h==EPD_A1_H;
    int64_t now=esp_timer_get_time()/1000;
    if(stage)valid=valid&&stage==recipe_next&&session==recipe_session&&now<recipe_until;
    /* Two-bit selectors are intrinsically bounded by the CRC-checked frame. */
    if(!valid){recipe_next=0;frame_unlock();nas_manual_end(false);cloud_manual_end(false);return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"recipe order/expiry/geometry");}
    nas_manual_end(true);cloud_manual_end(true);
    if(!stage){recipe_session=esp_random();if(!recipe_session)recipe_session=1;recipe_started=now;recipe_until=now+30000;}
    recipe_next=0;epd_recipe_report_t report;
    int result=epd_recipe_stage(s_fb,stage,recipe_until,&report);
    s_fw=w;s_fh=h;
    if(!result&&stage<3)recipe_next=stage+1;
    frame_unlock();power_activity();
    char response[384];
    snprintf(response,sizeof(response),"{\"ok\":%s,\"stage\":%u,\"session\":%u,\"elapsed_ms\":%lld,\"total_ms\":%u,\"init_ms\":%u,\"write_ms\":%u,\"refresh_ms\":%u,\"off_ms\":%u,\"error\":\"%s\"}",
             result?"false":"true",stage,recipe_session,(long long)(esp_timer_get_time()/1000-recipe_started),report.total_ms,report.init_ms,report.write_ms,report.refresh_ms,report.off_ms,report.error);
    httpd_resp_set_type(req,"application/json");httpd_resp_set_hdr(req,"Cache-Control","no-store");
    return httpd_resp_sendstr(req,response);
}

int frame_show_slot(uint8_t slot)
{
    if (!s_fb) return -1;
    if (xSemaphoreTake(s_fb_mutex, portMAX_DELAY) != pdTRUE) return -1;

    store_meta_t m;
    recipe_next=0;
    /* 容量交给 store：老槽里可能存着 120000 字节的 800x600 帧，当前缓冲装不下
       时必须拒读，而不是把 s_fb 越界写穿堆。 */
    int r = store_slot_read(slot, s_fb, s_fb_len, &m);
    if (r == 0) {
        s_fw = m.w;
        s_fh = m.h;
        r = epd_display_2bpp_wh(s_fb, s_fw, s_fh);
    }
    xSemaphoreGive(s_fb_mutex);

    if (r == 0) {
        epd_panel_deep_sleep();
        ESP_LOGI(TAG, "slot %u displayed: %ux%u", slot, m.w, m.h);
    } else {
        ESP_LOGW(TAG, "slot %u display failed", slot);
    }
    return r;
}

void frame_queue_slot(uint8_t slot)
{
    portENTER_CRITICAL(&s_pending_mux);
    s_pending_slot = slot;
    portEXIT_CRITICAL(&s_pending_mux);
    xSemaphoreGive(s_frame_ready);
}

int frame_display_pending(void)
{
    portENTER_CRITICAL(&s_pending_mux);
    int slot = s_pending_slot;
    s_pending_slot = -1;
    portEXIT_CRITICAL(&s_pending_mux);

    if (slot >= 0) return frame_show_slot((uint8_t)slot);
    return frame_display_now();
}

/* 有没有「已经排队、还没人刷」的画面：1 = 有。
   异步入口（日历补刷 calendar_show(1) / frame_queue_slot）只把缓冲交出来 + 给
   s_frame_ready 发信号，真正上屏的是显示任务。显示任务还没起来的时候（开机早期的
   定时自醒分支）据此入睡 = 那一帧永远上不了屏，而日历的「今天已上屏」天号当场就
   记进了 NVS，这一天再也不会重试 —— 所以 R1.5.7② 的「醒得太早就回睡」必须先问这里。 */
int frame_pending_display(void)
{
    if (s_pending_slot >= 0) return 1;
    return s_frame_ready != NULL && uxSemaphoreGetCount(s_frame_ready) > 0;
}

/* ---------- R1.5.0（功能1）：固件自绘画面（日历） ---------- */

/* 持锁画 -> （可选）当场刷新。async = 1 时只把缓冲交给显示任务，应答不被 15~25 秒挂住。 */
static int render_once(uint16_t w, uint16_t h, frame_draw_fn draw, void *user, int async)
{
    uint32_t len = (uint32_t)(w / 4) * (uint32_t)h;
    if (!s_fb) {
        ESP_LOGE(TAG, "render: no frame buffer, refusing %ux%u", (unsigned)w, (unsigned)h);
        return -1;
    }
    if (len > s_fb_len) {
        ESP_LOGE(TAG, "render: %u bytes exceeds buffer %u", (unsigned)len, (unsigned)s_fb_len);
        return -1;
    }
    if ((w & 3) || !epd_frame_geom_ok(w, h, len)) {
        ESP_LOGW(TAG, "render: unsupported geometry %ux%u", (unsigned)w, (unsigned)h);
        return -1;
    }
    if (xSemaphoreTake(s_fb_mutex, pdMS_TO_TICKS(60000)) != pdTRUE) {
        ESP_LOGW(TAG, "render: frame buffer busy");
        return -1;
    }
    int r = draw(s_fb, user);
    recipe_next=0;
    if (r == 0) {
        s_fw = w;
        s_fh = h;
        if (async) {
            frame_unlock();
            xSemaphoreGive(s_frame_ready);
            return 0;
        }
        r = epd_display_2bpp_wh(s_fb, w, h);
    }
    frame_unlock();
    if (r == 0) epd_panel_deep_sleep();
    return r;
}

int frame_render_display(uint16_t w, uint16_t h, frame_draw_fn draw, void *user)
{
    return render_once(w, h, draw, user, 0);
}

int frame_render_queue(uint16_t w, uint16_t h, frame_draw_fn draw, void *user)
{
    return render_once(w, h, draw, user, 1);
}

int frame_render_recipe(frame_recipe_draw_fn draw,void *user,unsigned *elapsed_ms)
{
    if(!s_fb||s_fb_len<FB_LEN_SEQ552||epd_get_panel()!=EPD_PANEL_A1||epd_get_a1_mode()!=EPD_A1_MODE_SEQ552)return -1;
    if(xSemaphoreTake(s_fb_mutex,pdMS_TO_TICKS(60000))!=pdTRUE)return -1;
    recipe_next=0;int result=-1;int64_t start=0;epd_recipe_report_t report;
    for(unsigned stage=0;stage<4;stage++){
        if(draw(s_fb,stage,user)!=0)goto done;
        if(!stage)start=esp_timer_get_time()/1000;
        if(epd_recipe_stage(s_fb,stage,start+30000,&report)!=0)goto done;
    }
    result=0;
done:
    s_fw=EPD_A1_W;s_fh=EPD_A1_H;
    if(elapsed_ms)*elapsed_ms=start?(unsigned)(esp_timer_get_time()/1000-start):0;
    frame_unlock();return result;
}

#ifdef MOINK_BATCH184_LAB
static unsigned batch_next,batch_session;
static bool batch_photo;
static bool batch_skip_empty;
static bool batch_grey12;
static int64_t batch_until;
static int batch_recv(httpd_req_t *req,uint8_t *dest,size_t size,uint16_t *crc){
    for(size_t off=0;off<size;){
        size_t want=size-off;if(want>4096)want=4096;
        int n=httpd_req_recv(req,(char*)dest+off,want);if(n<=0)return -1;
        *crc=crc16_update(*crc,dest+off,n);off+=n;power_activity();
    }
    return 0;
}
esp_err_t frame_batch184_handler(httpd_req_t *req){
    char query[128],value[24],*end;unsigned step,session=0;bool photo=false,skip_empty=false,grey12=false;
    if(httpd_req_get_url_query_str(req,query,sizeof(query))!=ESP_OK||httpd_query_key_value(query,"step",value,sizeof(value))!=ESP_OK)
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"step required; no body");
    step=strtoul(value,&end,10);if(!*value||*end||step>39)return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"step 0..39");
    if(httpd_query_key_value(query,"photo",value,sizeof(value))==ESP_OK){
        if(strcmp(value,"1"))return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"photo=1 only");
        photo=true;
    }
    unsigned expected_crc=0;
    if(photo){
        if(req->content_len<FB_LEN_SEQ552||req->content_len>FB_LEN_SEQ552+(step==39?52992:0)||httpd_query_key_value(query,"crc",value,sizeof(value))!=ESP_OK)
            return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"photo size/crc required");
        expected_crc=strtoul(value,&end,10);if(!*value||*end||expected_crc>65535)return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"CRC range");
    }else if(req->content_len)return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"card has no body");
    if(httpd_query_key_value(query,"grey12",value,sizeof(value))==ESP_OK){
        if(!photo||strcmp(value,"1")||step>12)return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"fixed grey doses 0..12 only");
        grey12=true;
    }
    if(httpd_query_key_value(query,"skipempty",value,sizeof(value))==ESP_OK){
        if(!photo||strcmp(value,"1"))return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"photo skipempty=1 only");
        skip_empty=true;
    }
    if(step&&httpd_query_key_value(query,"session",value,sizeof(value))==ESP_OK){session=strtoul(value,&end,10);if(*end)session=0;}
    if(!s_fb||s_fb_len<FB_LEN_SEQ552||epd_get_panel()!=EPD_PANEL_A1||epd_get_a1_mode()!=1||frame_pending_display())return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"A1 seq552 idle required");
    if(step&&(step!=batch_next||session!=batch_session||photo!=batch_photo||skip_empty!=batch_skip_empty||grey12!=batch_grey12||esp_timer_get_time()/1000>=batch_until))return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"batch order/session/expiry");
    if(xSemaphoreTake(s_fb_mutex,pdMS_TO_TICKS(1000))!=pdTRUE)return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"frame busy");
    uint8_t *aux=NULL;const char *body_error=NULL;
    if(photo){
        uint16_t crc=0xFFFF;
        if(batch_recv(req,s_fb,FB_LEN_SEQ552,&crc))body_error="frame truncated";
        size_t extra=0;
        if(!body_error&&step==39){
            for(size_t i=0;i<FB_LEN_SEQ552;i++)for(int shift=0;shift<8;shift+=2)if(((s_fb[i]>>shift)&3)==3)extra++;
            extra=(extra+7)/8;
            if(req->content_len!=FB_LEN_SEQ552+extra)body_error="tail flag size";
            if(!body_error&&extra){aux=malloc(extra);if(!aux)body_error="tail flag allocation";}
            if(!body_error&&extra&&batch_recv(req,aux,extra,&crc))body_error="tail flags truncated";
        }
        if(!body_error&&step>0&&step<39){
            for(size_t i=0;i<FB_LEN_SEQ552;i++)for(int shift=0;shift<8;shift+=2){
                unsigned code=(s_fb[i]>>shift)&3;if(code!=1&&code!=2){body_error="legacy mask code";break;}
            }
        }
        if(!body_error&&crc!=expected_crc)body_error="CRC mismatch";
        if(body_error){batch_next=0;free(aux);frame_unlock();return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,body_error);}
    }
    power_activity();nas_manual_begin();cloud_manual_begin();nas_manual_end(true);cloud_manual_end(true);recipe_next=0;
    if(!step){batch_session=esp_random();if(!batch_session)batch_session=1;batch_photo=photo;batch_skip_empty=skip_empty;batch_grey12=grey12;batch_until=esp_timer_get_time()/1000+1800000;}
    batch_next=0;epd_recipe_report_t report;unsigned drfs=0;
    bool empty=photo&&skip_empty&&step;
    if(empty)for(size_t i=0;i<FB_LEN_SEQ552;i++)if(s_fb[i]!=(step==39?0:0xAA)){empty=false;break;}
    int result=0;
    if(empty){memset(&report,0,sizeof(report));report.error="";}
    else if(grey12)result=epd_batch184_grey_dose(s_fb,step,&report,&drfs);
    else result=photo?epd_batch184_photo_step(s_fb,step,aux,&report,&drfs):epd_batch184_step(s_fb,step,&report,&drfs);
    free(aux);
    if(!result&&step<(grey12?12:39))batch_next=step+1;
    s_fw=768;s_fh=552;frame_unlock();power_activity();
    char response[320];snprintf(response,sizeof(response),"{\"ok\":%s,\"step\":%u,\"session\":%u,\"drfs\":%u,\"total_ms\":%u,\"refresh_ms\":%u,\"off_ms\":%u,\"error\":\"%s\"}",result?"false":"true",step,batch_session,drfs,report.total_ms,report.refresh_ms,report.off_ms,report.error);
    httpd_resp_set_type(req,"application/json");return httpd_resp_sendstr(req,response);
}
#endif
