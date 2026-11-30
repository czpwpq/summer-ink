"""Execute the actual EPD driver against a timed SPI/GPIO model, not real hardware."""
from pathlib import Path
import subprocess,sys,tempfile
root=Path(__file__).resolve().parents[1]
stub=r'''
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "epd_drv.h"
#define CHECK(x) do{if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGD(...) ((void)0)
#define ESP_OK 0
#define ESP_ERROR_CHECK(x) CHECK((x)==0)
#define pdMS_TO_TICKS(x) (x)
#define GPIO_MODE_OUTPUT 1
#define GPIO_MODE_INPUT 0
#define GPIO_PULLUP_DISABLE 0
#define GPIO_PULLDOWN_DISABLE 0
#define GPIO_INTR_DISABLE 0
#define SPI2_HOST 0
#define SPI_DMA_CH_AUTO 0
typedef int esp_err_t;
typedef void *spi_device_handle_t;
typedef struct{size_t length;const void *tx_buffer;}spi_transaction_t;
typedef struct{uint64_t pin_bit_mask;int mode,pull_up_en,pull_down_en,intr_type;}gpio_config_t;
typedef struct{int mosi_io_num,miso_io_num,sclk_io_num,quadwp_io_num,quadhd_io_num,max_transfer_sz;}spi_bus_config_t;
typedef struct{int clock_speed_hz,mode,spics_io_num,queue_size;}spi_device_interface_config_t;
static int64_t clock_ms,busy_until;
static int dc,command,psr_second,drfs,r20s,reset_count;
static bool no_busy,fail_spi;
static unsigned data_bytes;
static uint8_t uploaded_lut[2048];
static void vTaskDelay(unsigned ticks){clock_ms+=ticks;}
static int64_t esp_timer_get_time(void){return clock_ms*1000;}
static void gpio_set_level(int pin,int value){if(pin==EPD_PIN_DC)dc=value;if(pin==EPD_PIN_RST&&!value){busy_until=clock_ms;psr_second=0;reset_count++;}}
static int gpio_get_level(int pin){(void)pin;return clock_ms>=busy_until;}
static int gpio_config(const gpio_config_t *p){(void)p;return 0;}
static const char *esp_err_to_name(int e){(void)e;return "SPI";}
static int spi_bus_initialize(int a,const spi_bus_config_t*b,int c){(void)a;(void)b;(void)c;return 0;}
static int spi_bus_add_device(int a,const spi_device_interface_config_t*b,spi_device_handle_t*c){(void)a;(void)b;*c=(void*)1;return 0;}
static int spi_device_polling_transmit(spi_device_handle_t handle,spi_transaction_t *tx){
 (void)handle;const uint8_t *p=tx->tx_buffer;size_t bytes=tx->length/8;
 if(fail_spi)return -1;
 if(!dc){CHECK(bytes==1);command=p[0];if(command==0x04)busy_until=clock_ms+20;
   if(command==0x12){drfs++;if(!no_busy)busy_until=clock_ms+((psr_second&128)?200:15000);}
 }else if(command==0x00&&bytes==2)psr_second=p[1];
 else if(command==0x20){CHECK(bytes==2048);memcpy(uploaded_lut,p,bytes);r20s++;}
 else if(command==0x10)data_bytes+=(unsigned)bytes;
 return 0;
}
'''
test=r'''
static uint8_t fb[EPD_A1_W*EPD_A1_H/4];
int main(void){
 uint8_t table[2048];CHECK(!recipe_lut(table,0));
 for(int v=0;v<256;v++){
   unsigned encoded=recipe_wire((uint8_t)v),decoded=0;int perm[8]={4,7,6,1,0,3,2,5};
   for(int i=0;i<8;i++)decoded|=(((encoded^255)>>perm[i])&1)<<i;
   CHECK(decoded==(unsigned)v);
 }
 epd_recipe_report_t report;
 CHECK(epd_recipe_stage(fb,0,30000,&report)<0&&drfs==0);
 CHECK(epd_set_panel(EPD_PANEL_A1)==0);epd_set_a1_mode(1);
 int64_t start=clock_ms;
 CHECK(epd_recipe_stage(fb,0,start+30000,&report)==0);CHECK(report.refresh_ms==15000&&r20s==0);
 CHECK(epd_recipe_stage(fb,1,start+30000,&report)==0);CHECK(report.refresh_ms==200&&r20s==1);
 CHECK(recipe_lut(table,1)&&!memcmp(table,uploaded_lut,2048));
 CHECK(epd_recipe_stage(fb,2,start+30000,&report)==0);CHECK(recipe_lut(table,2)&&!memcmp(table,uploaded_lut,2048));
 CHECK(epd_recipe_stage(fb,3,start+30000,&report)==0);CHECK(recipe_lut(table,3)&&!memcmp(table,uploaded_lut,2048));
 CHECK(drfs==4&&r20s==3&&clock_ms-start<30000&&data_bytes==4*sizeof(fb));
 CHECK(recipe_deadline==0);
 int prior=drfs;no_busy=true;
 CHECK(epd_recipe_stage(fb,1,clock_ms+3000,&report)<0);CHECK(!strcmp(report.error,"BUSY did not assert")&&drfs==prior+1);
 CHECK(recipe_deadline==0);no_busy=false;
 prior=drfs;CHECK(epd_recipe_stage(fb,0,clock_ms+1000,&report)<0);CHECK(drfs==prior+1&&recipe_deadline==0);
 prior=drfs;fail_spi=true;CHECK(epd_recipe_stage(fb,1,clock_ms+3000,&report)<0);CHECK(drfs==prior);fail_spi=false;
 CHECK(epd_display_2bpp_wh(fb,768,552)==0);CHECK(psr_second==0x69&&recipe_deadline==0);
 CHECK(reset_count>=9);
 puts("PASS: actual EPD recipe driver: all 256 wire encodings, fixed LUTs, MTP->P->black->N order, four frame writes, natural BUSY, deadline/no-SPI/no-BUSY abort without retry, normal MTP recovery");
 return 0;
}
'''
source=(root/'src/epd_drv.c').read_text(encoding='utf-8')
source='\n'.join(line for line in source.splitlines() if not any(f'"{name}"' in line for name in ['driver/gpio.h','driver/spi_master.h','esp_log.h','esp_timer.h','freertos/FreeRTOS.h','freertos/task.h']))
with tempfile.TemporaryDirectory(prefix='recipe-driver-',dir=root.parent) as tmp:
    tmp=Path(tmp);c=tmp/'test.c';exe=tmp/'test.exe';c.write_text(stub+source+test,encoding='utf-8')
    subprocess.run([sys.argv[1],'cc','-std=c11','-O2','-I',str(root/'src'),str(c),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
