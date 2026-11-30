/* Included only in the temporary Batch184 laboratory build, after epd_drv.c.
 * Fixed commands/masks: no arbitrary voltage or LUT upload interface.
 * Every call returns with high voltage off, including the seven-action tail.
 */
#include "batch184_lab_data.h"
static spi_device_handle_t batch_fast_spi;
static bool batch_powered;

static int batch_stable(unsigned stable_ms) {
    int64_t since=now_ms();
    while(now_ms()-since<(int64_t)stable_ms) {
        if(recipe_io_failed||now_ms()>=recipe_deadline)return -1;
        if(!gpio_get_level(EPD_PIN_BUSY))since=now_ms();
        vTaskDelay(1);
    }
    return 0;
}
static void batch_window(bool local,bool visible) {
    uint8_t full[9]={0,0,2,255,0,0,2,visible?0x27:0x57,1};
    const uint8_t small[9]={0,0xD0,2,0x2F,0,0x68,1,0x2F,1};
    epd_cmd(0x83,local?small:full,9);
}
static void batch_pixel(uint8_t *fb,int w,int h,int x,int y,unsigned code) {
    size_t at=(h-1-y)*w+(w-1-x);int shift=6-2*(at&3);
    fb[at/4]=(fb[at/4]&~(3<<shift))|(code<<shift);
}
static void batch_rect(uint8_t *fb,int w,int h,int x,int y,int cw,int ch,unsigned code){
    for(int yy=y;yy<y+ch;yy++)for(int xx=x;xx<x+cw;xx++)batch_pixel(fb,w,h,xx,yy,code);
}
static void batch_mask(uint8_t *fb,unsigned index) {
    bool local=index>=38;int w=local?352:768,h=local?200:552;
    memset(fb,local?0:0xAA,w*h/4);
    uint64_t mask=batch184_actions[index].mask;
    for(unsigned cell=0;cell<48;cell++)if(mask&(1ULL<<cell))
        batch_rect(fb,w,h,227+40*(cell%8)-(local?208:0),271+26*(cell/8)-(local?248:0),34,20,local?2:1);
}
static int batch_write(const uint8_t *data,size_t len) {
    if(epd_cmd(0x10,NULL,0)!=ESP_OK)return -1;
    gpio_set_level(EPD_PIN_DC,1);gpio_set_level(EPD_PIN_CS,0);
    for(size_t offset=0;offset<len;){
        size_t n=len-offset;if(n>4096)n=4096;
        if(spi_tx(data+offset,n)!=ESP_OK){recipe_io_failed=true;break;}
        offset+=n;
    }
    gpio_set_level(EPD_PIN_CS,1);return recipe_io_failed?-1:0;
}
/* Five fixed tail classes in a 2-bit frame plus one bit per class-3 pixel.
 * 0:inactive, 1:FP8x3, 2:FP8x4, 3:aux0=B20x2 / aux1=A4.
 * Convert while streaming; no second 106KB buffer and no RAM alteration.
 */
static int batch_write_photo_tail(const uint8_t *classes,unsigned action,const uint8_t *aux) {
    uint8_t chunk[512];size_t extra=0;
    if(epd_cmd(0x10,NULL,0)!=ESP_OK)return -1;
    gpio_set_level(EPD_PIN_DC,1);gpio_set_level(EPD_PIN_CS,0);
    for(size_t off=0;off<105984;off+=sizeof(chunk)){
        size_t count=105984-off;if(count>sizeof(chunk))count=sizeof(chunk);
        for(size_t j=0;j<count;j++){
            unsigned output=0,source=classes[off+j];
            for(int shift=6;shift>=0;shift-=2){
                unsigned code=(source>>shift)&3;bool a4=false;
                if(code==3){a4=(aux[extra/8]>>(7-(extra&7)))&1;extra++;}
                bool selected=(action<3&&(code==1||code==2))||(action==3&&code==2)||
                    ((action==4||action==5)&&code==3&&!a4)||(action==6&&code==3&&a4);
                if(selected&&action<7)output|=2<<shift;
            }
            chunk[j]=output;
        }
        if(spi_tx(chunk,count)!=ESP_OK){recipe_io_failed=true;break;}
    }
    gpio_set_level(EPD_PIN_CS,1);return recipe_io_failed?-1:0;
}
static void batch_lut(uint8_t *table,unsigned kind,unsigned scans) {
    memset(table,255,2048);
    if(kind<4){
        const uint8_t head[7]={255,103,245,240,246,255,253};memcpy(table,head,7);
        uint8_t active[11]={1,kind<<6,0,scans,0,0,1,0,0,0,0};
        const uint8_t inactive[11]={0,0,0,12,0,0,1,0,0,0,0},mode[11]={1,0,0,12,0,0,1,0,0,0,0};
        for(int k=0;k<11;k++){table[183+k]=recipe_wire(active[k]);table[271+k]=recipe_wire(inactive[k]);table[447+k]=recipe_wire(mode[k]);}
    }else{
        table[6]=recipe_wire(1);
        uint8_t pixel[11]={1,0,0,0,0,0,1,0,0,0,0},mode[11]={1,64,0,22,0,0,1,0,0,0,0};
        if(kind==4){pixel[1]=64;pixel[3]=8;pixel[4]=8;mode[3]=16;}
        else if(kind==5){pixel[1]=32;pixel[3]=2;pixel[4]=20;}
        else if(kind==6){pixel[1]=32;pixel[3]=2;pixel[4]=4;pixel[5]=16;}
        else pixel[4]=22; /* HOLD, no DRF */
        for(int k=0;k<11;k++){table[271+k]=recipe_wire(pixel[k]);table[447+k]=recipe_wire(mode[k]);}
    }
}
static int batch_init(bool custom) {
    gpio_set_level(EPD_PIN_RST,0);vTaskDelay(pdMS_TO_TICKS(40));
    gpio_set_level(EPD_PIN_RST,1);vTaskDelay(pdMS_TO_TICKS(50));
    if(batch_stable(100))return -1;
    vTaskDelay(pdMS_TO_TICKS(30));
    EPD_C6(0xAA,0x49,0x55,0x20,0x08,0x09,0x18);
    EPD_C1(0x01,0x3F);EPD_C2(0x00,0x4B,0x69);
    EPD_C4(0x05,0x40,0x1F,0x1F,0x2C);EPD_C4(0x08,0x6F,0x1F,0x1F,0x22);
    EPD_C4(0x06,0x6F,0x1F,0x14,0x14);EPD_C4(0x03,0x00,0x54,0x00,0x44);
    EPD_C2(0x60,0x02,0x00);EPD_C1(0x30,0x08);EPD_C1(0x50,0x3F);
    EPD_C4(0x61,0x03,0x00,0x02,0x58);EPD_C4(0x65,0x10,0x00,0x20,0x00);
    EPD_C1(0xE3,0x2F);EPD_C1(0x84,0x01);
    if(custom)EPD_C2(0x00,0x4B,0xE9);
    batch_window(false,false);batch_powered=true;
    int64_t pon=now_ms();epd_cmd(0x04,NULL,0);
    while(gpio_get_level(EPD_PIN_BUSY)){
        if(recipe_io_failed||now_ms()-pon>=250)return -1;
        vTaskDelay(1);
    }
    return batch_stable(100);
}
static int batch_drf(epd_recipe_report_t *r,unsigned stable,unsigned *drfs){
    uint8_t zero=0;int64_t start=now_ms();
    if(epd_cmd(0x12,&zero,1)!=ESP_OK)return -1;
    (*drfs)++;
    while(gpio_get_level(EPD_PIN_BUSY)){
        if(now_ms()-start>=250||now_ms()>=recipe_deadline){r->error="BUSY did not assert";return -1;}
        vTaskDelay(1);
    }
    if(epd_wait_busy(30000)){r->error="BUSY timeout";return -1;}
    unsigned busy_ms=(unsigned)(now_ms()-start);
    r->refresh_ms+=busy_ms;
    ESP_LOGI(TAG,"Batch184 DRF %u BUSY %u ms",*drfs,busy_ms);
    return batch_stable(stable);
}
static int batch_step_impl(uint8_t *fb,unsigned step,bool photo,const uint8_t *aux,epd_recipe_report_t *r,unsigned *drfs,unsigned grey_dose) {
    memset(r,0,sizeof(*r));r->error="";*drfs=0;
    if(!fb||step>39||s_panel!=EPD_PANEL_A1||s_a1_mode!=1){r->error="batch A1 required";return -1;}
    spi_device_handle_t slow=s_spi;
    if(!batch_fast_spi){
        spi_device_interface_config_t dev={.clock_speed_hz=10000000,.mode=0,.spics_io_num=-1,.queue_size=1};
        if(spi_bus_add_device(SPI2_HOST,&dev,&batch_fast_spi)!=ESP_OK){r->error="fast SPI allocation";return -1;}
    }
    uint8_t *table=malloc(2048);if(!table){r->error="LUT allocation";return -1;}
    int result=-1;int64_t start=now_ms();recipe_deadline=start+60000;recipe_io_failed=false;batch_powered=false;
    if(batch_init(step!=0)){r->error="initialization";goto done;}
    if(!step){
        if(!photo){
            memset(fb,0x55,768*552/4);
            for(unsigned i=0;i<48;i++)batch_rect(fb,768,552,227+40*(i%8),271+26*(i/8),34,20,batch184_initial[i]);
            for(unsigned i=0;i<4;i++)batch_rect(fb,768,552,216+88*i,208,72,24,i);
        }
        batch_window(false,true);if(batch_write(fb,105984))goto done;
        batch_window(false,false);if(batch_drf(r,100,drfs))goto done;
    }else if(step<=38){
        const batch184_action_t grey_action={0,1,7,grey_dose};
        const batch184_action_t *action=grey_dose?&grey_action:&batch184_actions[step-1];
        if(action->pll!=8)EPD_C1(0x30,action->pll);
        if(!photo)batch_mask(fb,step-1);
        batch_window(false,true);if(batch_write(fb,105984))goto done;
        batch_window(!photo,true);EPD_C2(0x00,0x4B,0xE9);
        vTaskDelay(pdMS_TO_TICKS(200));if(batch_stable(100))goto done;
        batch_lut(table,action->kind,action->scans);epd_cmd(0x20,table,2048);
        if(batch_stable(100)||batch_drf(r,100,drfs))goto done;
    }else{
        s_spi=batch_fast_spi;
        EPD_C6(0x01,0x3F,0,0x14,0x3F,0x50,0x14);EPD_C1(0x30,7);
        batch_window(false,true);
        if(photo){if(batch_write_photo_tail(fb,7,aux))goto done;}
        else {memset(fb,0,105984);if(batch_write(fb,105984))goto done;}
        batch_window(!photo,true);EPD_C2(0x00,0x4B,0xF9);
        vTaskDelay(pdMS_TO_TICKS(200));if(batch_stable(100))goto done;
        batch_lut(table,7,0);epd_cmd(0x20,table,2048);
        if(batch_stable(100))goto done;
        vTaskDelay(pdMS_TO_TICKS(2000));
        for(unsigned i=38;i<45;i++){
            unsigned kind=batch184_actions[i].kind;
            uint8_t power[6]={0x3F,0,0x14,0x3F,kind==4?0x50:0x24,0x14};
            epd_cmd(0x01,power,6);batch_lut(table,kind,0);epd_cmd(0x20,table,2048);
            if(batch_stable(5))goto done;
            if(photo){batch_window(false,true);if(batch_write_photo_tail(fb,i-38,aux))goto done;batch_window(false,true);}
            else {batch_mask(fb,i);batch_window(true,true);if(batch_write(fb,17600))goto done;batch_window(true,true);}
            if(batch_drf(r,5,drfs))goto done;
            vTaskDelay(pdMS_TO_TICKS(kind==4?2000:500));
        }
    }
    result=0;
done:
    if(recipe_io_failed){r->error="SPI failure";result=-1;}
    if(now_ms()>=recipe_deadline){r->error="deadline";result=-1;}
    if(result&&!r->error[0])r->error="batch stopped";
    if(batch_powered){
        int64_t off=now_ms();recipe_deadline=off+2000;recipe_io_failed=false;
        if(epd_power_off()||batch_stable(100)||recipe_io_failed){epd_reset();result=-1;r->error="POF failure";}
        r->off_ms=(unsigned)(now_ms()-off);
    }
    if(result)epd_reset();
    s_spi=slow;recipe_deadline=0;batch_powered=false;free(table);
    r->total_ms=(unsigned)(now_ms()-start);return result;
}
int epd_batch184_step(uint8_t *fb,unsigned step,epd_recipe_report_t *r,unsigned *drfs) {
    return batch_step_impl(fb,step,false,NULL,r,drfs,0);
}
int epd_batch184_photo_step(uint8_t *fb,unsigned step,const uint8_t *aux,epd_recipe_report_t *r,unsigned *drfs) {
    return batch_step_impl(fb,step,true,aux,r,drfs,0);
}
int epd_batch184_grey_dose(uint8_t *fb,unsigned dose,epd_recipe_report_t *r,unsigned *drfs) {
    if(dose>12)return -1;
    return batch_step_impl(fb,dose,true,NULL,r,drfs,dose);
}
