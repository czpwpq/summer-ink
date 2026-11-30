#include "fontpack.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "miniz.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "power.h"
#include "ota_web.h"
#include "esp_log.h"
#include <stdlib.h>
#include <string.h>
static const esp_partition_t *part;
static SemaphoreHandle_t mutex;
static uint8_t *cache;
static tinfl_decompressor *inflater;
static bool failed;
static const uint8_t *mapped;
static esp_partition_mmap_handle_t map_handle;
static const char *error="";
static int cached=-1;
static bool landscape;
void fontpack_landscape(bool enabled){landscape=enabled;}
static uint32_t header[6];
static void init(void){if(!mutex)mutex=xSemaphoreCreateMutex();if(!part)part=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_ANY,"web");}
static bool read_header(void){return part&&esp_partition_read(part,0,header,24)==ESP_OK&&((!memcmp(header,"MKF3",4)&&header[1]==256&&header[3]==83)||(!memcmp(header,"MKF2",4)&&header[1]==512&&header[3]==42)||(!memcmp(header,"MKF1",4)&&header[1]==1024&&header[3]==21))&&header[2]==21248&&header[4]<=part->size&&header[4]>=24+header[3]*12;}
bool fontpack_ready(void){init();xSemaphoreTake(mutex,portMAX_DELAY);bool ok=read_header();xSemaphoreGive(mutex);return ok;}
const char *fontpack_error(void){init();xSemaphoreTake(mutex,portMAX_DELAY);const char *message=error;xSemaphoreGive(mutex);return message;}
bool fontpack_begin(void){
    init();xSemaphoreTake(mutex,portMAX_DELAY);landscape=false;cached=-1;failed=false;error="";
    if(!read_header()){error="字库头无效，请重新安装字体";xSemaphoreGive(mutex);return false;}
    cache=malloc(header[1]*32);inflater=cache?malloc(sizeof(*inflater)):NULL;
    if(!cache||!inflater){free(cache);free(inflater);inflater=malloc(sizeof(*inflater));cache=inflater?malloc(header[1]*32):NULL;}
    if(!inflater||!cache){error=cache?"字库解压状态内存不足":"字库缓冲内存不足";free(cache);free(inflater);cache=NULL;inflater=NULL;xSemaphoreGive(mutex);return false;}
    const void *view=NULL;
    if(esp_partition_mmap(part,0,header[4],ESP_PARTITION_MMAP_DATA,&view,&map_handle)!=ESP_OK){error="字库 Flash 映射失败";free(cache);free(inflater);cache=NULL;inflater=NULL;xSemaphoreGive(mutex);return false;}
    mapped=view;return true;
}
bool fontpack_end(void){bool ok=!failed;if(mapped)esp_partition_munmap(map_handle);mapped=NULL;free(cache);free(inflater);cache=NULL;inflater=NULL;cached=-1;xSemaphoreGive(mutex);return ok;}
static const uint8_t *glyph(unsigned cp){
    unsigned idx;if(cp>=32&&cp<128)idx=cp-32;else if(cp>=0x3000&&cp<0x3040)idx=96+cp-0x3000;else if(cp>=0x4e00&&cp<0xa000)idx=160+cp-0x4e00;else if(cp>=0xff00&&cp<0xff60)idx=21152+cp-0xff00;else return NULL;
    if(!cache||!inflater||!mapped){failed=true;error="字库读取状态无效";return NULL;}
    unsigned bank=idx/header[1];
    if(cached!=(int)bank){cached=-1;uint32_t entry[3];memcpy(entry,mapped+24+bank*12,12);if(entry[1]>32768||entry[0]>header[4]||entry[1]>header[4]-entry[0]){failed=true;error="字库分块索引无效";return NULL;}
        /* ROM mem_to_mem puts an ~11 KB tinfl state on the caller's stack.
           Use the low-level ROM decoder with an explicit heap state instead. */
        size_t n=header[1]*32,in=entry[1];tinfl_init(inflater);
        tinfl_status status=tinfl_decompress(inflater,mapped+entry[0],&in,cache,cache,&n,TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
        unsigned expected=(header[2]-bank*header[1])*32;if(expected>header[1]*32)expected=header[1]*32;
        if(status!=TINFL_STATUS_DONE||n!=expected||esp_rom_crc32_le(0,cache,n)!=entry[2]){ESP_LOGE("fontpack","bank %u decode status %d bytes %u expected %u",bank,(int)status,(unsigned)n,expected);failed=true;error="字库分块解压或校验失败";return NULL;}
        cached=(int)bank;
    }return cache+(idx%header[1])*32;
}
static void pixel(uint8_t *fb,int fw,int fh,int x,int y,int c){if(x<0||y<0||x>=(landscape?fw:fh)||y>=(landscape?fh:fw))return;int row=landscape?y:fh-1-x, col=landscape?x:y;size_t off=row*(fw/4)+col/4;int shift=6-2*(col%4);fb[off]=(fb[off]&~(3<<shift))|(c<<shift);}
void fontpack_rect(uint8_t *fb,int fw,int fh,int x,int y,int w,int h,int c){for(int yy=y;yy<y+h;yy++)for(int xx=x;xx<x+w;xx++)pixel(fb,fw,fh,xx,yy,c);}
static unsigned next_utf8(const unsigned char **p){unsigned c=*(*p)++;if(c<128)return c;int n=(c&0xe0)==0xc0?1:(c&0xf0)==0xe0?2:(c&0xf8)==0xf0?3:0;unsigned cp=c&((1<<(6-n))-1);for(int i=0;i<n;i++){unsigned b=**p;if((b&0xc0)!=0x80)return '?';(*p)++;cp=(cp<<6)|(b&63);}return n?cp:'?';}
void fontpack_text(uint8_t *fb,int fw,int fh,int x,int y,const char *s,int scale,int c,int width,int lines){int start=x,line=0;bool split=!memcmp(header,"MKF3",4);const unsigned char *p=(const unsigned char *)s;while(*p&&line<lines){unsigned cp=next_utf8(&p);int adv=(cp<128?8:16)*scale;if(cp=='\n'||x+adv>start+width){x=start;y+=18*scale;line++;if(cp=='\n')continue;}if(line>=lines)break;const uint8_t *g=glyph(cp);for(int yy=0;yy<16;yy++)for(int xx=0;xx<(cp<128?8:16);xx++)if(g?(g[split?yy+(xx/8)*16:yy*2+xx/8]&(0x80>>(xx%8))):(xx==0||xx==15||yy==0||yy==15))fontpack_rect(fb,fw,fh,x+xx*scale,y+yy*scale,scale,scale,c);x+=adv;}}
static esp_err_t upload(httpd_req_t *r){
    init();if(!part||r->content_len<24||r->content_len>part->size)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"font size");
    uint32_t first[6];size_t got=0;while(got<24){int n=httpd_req_recv(r,(char*)first+got,24-got);if(n<=0)return ESP_FAIL;got+=n;}
    uint32_t *h=first;if(!((!memcmp(first,"MKF3",4)&&h[1]==256&&h[3]==83)||(!memcmp(first,"MKF2",4)&&h[1]==512&&h[3]==42)||(!memcmp(first,"MKF1",4)&&h[1]==1024&&h[3]==21))||h[2]!=21248||h[4]!=r->content_len)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"invalid font format");
    xSemaphoreTake(mutex,portMAX_DELAY);ota_web_clear();esp_err_t err=esp_partition_erase_range(part,0,part->size);uint8_t buf[512];uint32_t crc=0;size_t off=24;
    while(err==ESP_OK&&off<r->content_len){int n=httpd_req_recv(r,(char*)buf,sizeof(buf)<r->content_len-off?sizeof(buf):r->content_len-off);if(n<=0){err=ESP_FAIL;break;}crc=esp_rom_crc32_le(crc,buf,n);err=esp_partition_write(part,off,buf,n);off+=n;power_activity();}
    if(err==ESP_OK&&crc==h[5])err=esp_partition_write(part,0,first,24);else err=ESP_FAIL;cached=-1;xSemaphoreGive(mutex);
    if(err!=ESP_OK){return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"font write/CRC failed");}
    return httpd_resp_sendstr(r,"OK");
}
void fontpack_register(httpd_handle_t s){init();httpd_uri_t u={.uri="/api/font",.method=HTTP_POST,.handler=upload};httpd_register_uri_handler(s,&u);}
