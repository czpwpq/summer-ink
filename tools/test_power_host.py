"""Compile actual power sleep functions with host hardware stubs. No device I/O."""
from pathlib import Path
import sys,subprocess,tempfile
root=Path(__file__).resolve().parents[1]
def extract(text,name):
    a=text.index(('bool ' if name=='power_should_sleep' else 'void ')+name+'(void)');b=text.index('{',a);depth=1;i=b+1
    while depth:
        depth+=(text[i]=='{')-(text[i]=='}');i+=1
    return text[a:i]
source=(root/'src/power.c').read_text(encoding='utf8')
stubs=r'''
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#undef assert
#define assert(x) do{if(!(x)){fprintf(stderr,"CHECK FAILED line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
typedef unsigned TickType_t;
typedef struct{unsigned sleep_s,wake_s;bool sta_enable;}moink_settings_t;
static moink_settings_t cfg={180,0,true};
static bool nas,cloud,s_auto_wake;static unsigned ticks,s_last_activity,cad,s_mono_s,s_armed_s,stopped,sleeps;
#define AUTO_WAKE_WINDOW_S 180
#define MIN_ARM_S 30
#define configTICK_RATE_HZ 1
#define pdMS_TO_TICKS(x) ((x)/1000)
#define EPD_PIN_WAKE_BTN 5
#define GPIO_MODE_INPUT 1
#define ESP_GPIO_WAKEUP_GPIO_LOW 1
#define ESP_ERROR_CHECK(x) ((void)(x))
#define ESP_LOGI(...) ((void)0)
typedef int gpio_num_t;
static const moink_settings_t* settings_get(void){return &cfg;}
static bool nas_sleep_blocked(void){return nas;}static bool cloud_enabled(void){return cloud;}
static unsigned xTaskGetTickCount(void){return ticks;}static unsigned power_next_wake_s(void){return cad;}
static void ota_web_confirm_flush(void){}static void netif_sta_suspend_begin(void){}
static void esp_wifi_stop(void){stopped++;}static void epd_panel_deep_sleep(void){}
static void gpio_pullup_en(int x){}static void gpio_pulldown_dis(int x){}
static void gpio_set_direction(int x,int y){}static int esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(uint64_t x,int y){return 0;}
static unsigned power_mono_s(void){return ticks;}static void esp_sleep_enable_timer_wakeup(uint64_t x){}
static void vTaskDelay(unsigned x){}static void esp_deep_sleep_start(void){sleeps++;}
'''
main=r'''
int main(void){
 ticks=1000;nas=true;assert(!power_should_sleep());power_enter_deep_sleep();assert(!stopped&&!sleeps);
 // Closing NAS restores the saved timer even while STA remains configured.
 nas=false;s_last_activity=ticks;assert(cfg.sleep_s==180&&!power_should_sleep());
 ticks+=179;assert(!power_should_sleep());ticks++;assert(power_should_sleep());
 power_enter_deep_sleep();assert(stopped==1&&sleeps==1);
 // Re-enabling NAS overrides expired timeout and timer-wake short windows.
 nas=true;s_auto_wake=true;cad=1;assert(!power_should_sleep());power_enter_deep_sleep();assert(sleeps==1);
 nas=false;cloud=true;assert(!power_should_sleep());power_enter_deep_sleep();assert(sleeps==1);
 cloud=false;s_auto_wake=false;cad=0;s_last_activity=ticks;cfg.sleep_s=180;ticks+=179;assert(!power_should_sleep());ticks++;assert(power_should_sleep());cfg.sleep_s=0;s_auto_wake=false;cad=0;assert(!power_should_sleep());
 cfg.sleep_s=60;s_last_activity=ticks;ticks+=59;assert(!power_should_sleep());ticks++;assert(power_should_sleep());
 puts("PASS NAS awake guard, direct sleep guard, restored idle timeout with LAN configured, re-enable, timer wake and disabled sleep");
}
'''
with tempfile.TemporaryDirectory(prefix='xcink-power-') as d:
    p=Path(d);(p/'test.c').write_text(stubs+'\n'+extract(source,'power_should_sleep')+'\n'+extract(source,'power_enter_deep_sleep')+'\n'+main,encoding='utf8')
    args=['-target','x86-windows-gnu'] if sys.platform=='win32' else []
    subprocess.run([sys.argv[1],'cc',*args,'-O1',str(p/'test.c'),'-o',str(p/'test.exe')],check=True)
    subprocess.run([str(p/'test.exe')],check=True)
