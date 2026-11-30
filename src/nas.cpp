/* Native read-only SMB slideshow. No host service, cloud, or file writes. */
#include "nas.h"
extern "C" {
#include "cloud.h"
}
extern "C" {
#include "frame.h"
#include "netif_ap.h"
#include "epd_drv.h"
#include "power.h"
#include "carousel.h"
#include "calendar.h"
#include "nvs.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "smb2/smb2.h"
#include "smb2/libsmb2.h"
}
#include "JPEGDEC.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <fcntl.h>
#include <new>
#include <stddef.h>

struct Config {
    unsigned version;
    bool enabled, recursive, random, cover;
    unsigned interval;
    char address[320], directory[384], user[96], password[128];
};
/* cover occupies the former padding byte; keep the R1.7/R1.8 credential blob ABI.
   Its value is loaded from a separate key, never from old indeterminate padding. */
static_assert(offsetof(Config,interval)==8 && sizeof(Config)==940,"native_smb NVS layout changed");
static Config cfg={.version=1,.enabled=false,.recursive=true,.random=false,.cover=false,.interval=300,.address={},.directory={},.user={},.password={}};
static SemaphoreHandle_t mutex;
static unsigned generation=1, manual=0;
static char message[192]="未开启", last[512]="";
static unsigned total=0,ignored_heic=0,ignored_video=0,failures=0;
static volatile unsigned read_pos=0,image_bytes=0;
static volatile unsigned io_ms=0,io_calls=0;
static char attempted[512];
static bool running;
static void launch();
static uint64_t bad[16];static unsigned bad_count;
static void lock();static void unlock();
static uint64_t path_hash(const char *s){uint64_t v=14695981039346656037ULL;while(*s){v^=(uint8_t)*s++;v*=1099511628211ULL;}return v;}
static bool known_bad(const char *s){uint64_t v=path_hash(s);bool found=false;lock();for(unsigned i=0;i<bad_count;i++)if(bad[i]==v){found=true;break;}unlock();return found;}
static void remember_bad(const char *s){uint64_t v=path_hash(s);lock();for(unsigned i=0;i<bad_count;i++)if(bad[i]==v){unlock();return;}if(bad_count==16){memmove(bad,bad+1,15*sizeof(*bad));bad_count=15;}bad[bad_count++]=v;unlock();}

static void lock(){xSemaphoreTake(mutex,portMAX_DELAY);}
static void unlock(){xSemaphoreGive(mutex);}
static bool valid(unsigned g){lock();bool v=cfg.enabled && !manual && generation==g;unlock();return v;}
static void note(const char *s){lock();if(cfg.enabled&&!manual){strlcpy(message,s,sizeof(message));}unlock();}
static esp_err_t persist(const Config &c){
    nvs_handle_t h;esp_err_t e=nvs_open("moink",NVS_READWRITE,&h);
    if(e!=ESP_OK)return e;
    e=nvs_set_blob(h,"native_smb",&c,sizeof(c));if(e==ESP_OK)e=nvs_set_u8(h,"nas_cover",c.cover?1:0);if(e==ESP_OK)e=nvs_set_u8(h,"nas_recipe",0);if(e==ESP_OK)e=nvs_commit(h);nvs_close(h);return e;
}
bool nas_sleep_blocked(){if(!mutex)return false;lock();bool v=cfg.enabled||running;unlock();return v;}
bool nas_enabled(){if(!mutex)return false;lock();bool v=cfg.enabled;unlock();return v;}
void nas_manual_begin(){if(!mutex)return;lock();manual++;generation++;unlock();}
void nas_manual_end(bool accepted){
    if(!mutex)return;
    lock();
    if(accepted){cfg.enabled=false;generation++;esp_err_t e=persist(cfg);strlcpy(message,e==ESP_OK?"手机传图成功，自动刷图已停止":"自动刷图已停止，保存失败请重新保存",sizeof(message));}
    if(manual){manual--;}
    unlock();
    if(accepted)power_activity();
    if(!accepted)launch();
}
cJSON *nas_status(){
    if(!mutex)return cJSON_CreateObject();
    lock();cJSON *j=cJSON_CreateObject();
    cJSON_AddStringToObject(j,"address",cfg.address);
    cJSON_AddStringToObject(j,"directory",cfg.directory);
    cJSON_AddStringToObject(j,"username",cfg.user);
    cJSON_AddBoolToObject(j,"password_set",cfg.password[0]);
    cJSON_AddBoolToObject(j,"enabled",cfg.enabled);
    cJSON_AddBoolToObject(j,"sleep_paused",cfg.enabled||running);
    cJSON_AddBoolToObject(j,"recursive",cfg.recursive);
    cJSON_AddStringToObject(j,"mode",cfg.random?"random":"sequential");
    cJSON_AddStringToObject(j,"fit",cfg.cover?"cover":"contain");
    cJSON_AddStringToObject(j,"colour","basic");
    cJSON_AddNumberToObject(j,"recipe_ms",0);
    cJSON_AddNumberToObject(j,"interval",cfg.interval);
    cJSON_AddStringToObject(j,"status",message);
    cJSON_AddStringToObject(j,"last_file",last);
    cJSON_AddNumberToObject(j,"files",total);cJSON_AddStringToObject(j,"current_file",attempted);cJSON_AddNumberToObject(j,"failed_attempts",failures);cJSON_AddNumberToObject(j,"skipped_heic",ignored_heic);cJSON_AddNumberToObject(j,"skipped_video",ignored_video);
    cJSON_AddNumberToObject(j,"read_bytes",read_pos);cJSON_AddNumberToObject(j,"image_bytes",image_bytes);cJSON_AddNumberToObject(j,"recipe_step",0);
    cJSON_AddNumberToObject(j,"io_ms",io_ms);cJSON_AddNumberToObject(j,"io_calls",io_calls);
    unlock();return j;
}
bool nas_configure(const cJSON *j,char *err,size_t n){
    if(!mutex){snprintf(err,n,"相册任务未就绪");return false;}
    lock();Config next=cfg;unlock();
    const cJSON *a=cJSON_GetObjectItemCaseSensitive(j,"address"),*d=cJSON_GetObjectItemCaseSensitive(j,"directory"),*u=cJSON_GetObjectItemCaseSensitive(j,"username"),*p=cJSON_GetObjectItemCaseSensitive(j,"password"),*on=cJSON_GetObjectItemCaseSensitive(j,"enabled"),*it=cJSON_GetObjectItemCaseSensitive(j,"interval"),*rec=cJSON_GetObjectItemCaseSensitive(j,"recursive"),*mode=cJSON_GetObjectItemCaseSensitive(j,"mode");
    if(!cJSON_IsString(a)||!cJSON_IsString(d)||!cJSON_IsString(u)||!cJSON_IsBool(on)||!cJSON_IsBool(rec)||!cJSON_IsNumber(it)||it->valuedouble<60||it->valuedouble>86400||it->valuedouble!=it->valueint||!cJSON_IsString(mode)|| (strcmp(mode->valuestring,"random")&&strcmp(mode->valuestring,"sequential"))){snprintf(err,n,"设置字段无效");return false;}
    if(strlen(a->valuestring)>=sizeof(next.address)||strlen(d->valuestring)>=sizeof(next.directory)||strlen(u->valuestring)>=sizeof(next.user)||(p&&(!cJSON_IsString(p)||strlen(p->valuestring)>=sizeof(next.password)))){snprintf(err,n,"地址、目录或账号密码过长");return false;}
    if(cJSON_IsTrue(on) && (strncmp(a->valuestring,"smb://",6)||strchr(a->valuestring,'@')||strchr(a->valuestring,'?')||!strchr(a->valuestring+6,'/'))){snprintf(err,n,"地址格式：smb://NAS地址/共享名称，账号密码请单独填写");return false;}
    if(strstr(d->valuestring,"..")||strchr(d->valuestring,'\\')){snprintf(err,n,"目录使用 / 分隔，不含 ..");return false;}
    if(!p && next.password[0] && (strcmp(next.address,a->valuestring)||strcmp(next.user,u->valuestring))){
        if(cJSON_IsTrue(on)){snprintf(err,n,"修改 NAS 地址或用户名后，请重新填写密码");return false;}
        next.password[0]=0;
    }
    strlcpy(next.address,a->valuestring,sizeof(next.address));strlcpy(next.directory,d->valuestring,sizeof(next.directory));strlcpy(next.user,u->valuestring,sizeof(next.user));
    if(p)strlcpy(next.password,p->valuestring,sizeof(next.password));
    const cJSON *fit=cJSON_GetObjectItemCaseSensitive(j,"fit");
    if(fit){if(!cJSON_IsString(fit)||(strcmp(fit->valuestring,"contain")&&strcmp(fit->valuestring,"cover"))){snprintf(err,n,"显示方式无效");return false;}next.cover=!strcmp(fit->valuestring,"cover");}
    const cJSON *colour=cJSON_GetObjectItemCaseSensitive(j,"colour");
    if(colour&&(!cJSON_IsString(colour)||strcmp(colour->valuestring,"basic"))){snprintf(err,n,"实验混色已移除，请刷新页面");return false;}
    next.enabled=cJSON_IsTrue(on);next.recursive=cJSON_IsTrue(rec);next.random=!strcmp(mode->valuestring,"random");next.interval=it->valueint;
    lock();esp_err_t e=persist(next);if(e==ESP_OK){cfg=next;generation++;last[0]=attempted[0]=0;total=ignored_heic=ignored_video=failures=bad_count=0;strlcpy(message,cfg.enabled?"已保存，等待连接 NAS":"已保存，自动刷图已停止",sizeof(message));}unlock();
    if(e!=ESP_OK){snprintf(err,n,"保存失败，请重试");return false;}
    power_activity();
    if(next.enabled){cloud_manual_begin();cloud_manual_end(true);carousel_set_off();calendar_set_off();launch();}return true;
}

struct Scan {
    char chosen[512], first[512], previous[512];
    uint64_t chosen_size,first_size;
    unsigned count, visited, eligible;
};
static bool is_jpeg(const char *s){const char *p=strrchr(s,'.');return p&&(!strcasecmp(p,".jpg")||!strcasecmp(p,".jpeg"));}
extern "C" void moink_smb_visit(int (*visit)(struct smb2dirent *,void *),void *user);
struct Visit {const Config *c;unsigned g;const char *base;Scan *scan;char **children;unsigned nc,eligible;bool ok;};
static int visit_entry(struct smb2dirent *e,void *data){
    Visit *v=(Visit *)data;
    if(!valid(v->g)){v->ok=false;return -1;}
    if(!strcmp(e->name,".")||!strcmp(e->name,".."))return 0;
    char path[512];int len=snprintf(path,sizeof(path),"%s%s%s",v->base,v->base[0]?"/":"",e->name);
    if(len<0||len>=sizeof(path)){note("目录路径过长");v->ok=false;return -1;}
    if(e->st.smb2_type==SMB2_TYPE_DIRECTORY&&v->c->recursive){
        if(v->nc==128){note("同层子目录超过 128 个");v->ok=false;return -1;}
        v->children[v->nc]=strdup(path);if(!v->children[v->nc]){note("扫描目录内存不足");v->ok=false;return -1;}v->nc++;
    }else if(e->st.smb2_type==SMB2_TYPE_FILE&&is_jpeg(path)){
        Scan &scan=*v->scan;
        scan.count++;
        if ((scan.count & 255)==0) { lock();total=scan.count;unlock();power_activity();vTaskDelay(1); }
        if(known_bad(path))return 0;
        if(!scan.first[0]||strcmp(path,scan.first)<0){strlcpy(scan.first,path,512);scan.first_size=e->st.smb2_size;}
        bool choose;
        if(v->c->random){if(strcmp(path,scan.previous)==0)return 0;scan.eligible++;choose=esp_random()%scan.eligible==0;}
        else choose=strcmp(path,scan.previous)>0&&(!scan.chosen[0]||strcmp(path,scan.chosen)<0);
        if(choose){strlcpy(scan.chosen,path,512);scan.chosen_size=e->st.smb2_size;}
    }else if(e->st.smb2_type==SMB2_TYPE_FILE){const char *ext=strrchr(path,'.');if(ext){lock();if(!strcasecmp(ext,".heic")||!strcasecmp(ext,".heif"))ignored_heic++;else if(!strcasecmp(ext,".mov")||!strcasecmp(ext,".mp4"))ignored_video++;unlock();}}
    return 0;
}
static bool walk(struct smb2_context *s,const Config &c,unsigned g,const char *base,Scan &scan,int depth){
    if(!valid(g))return false;
    if(depth>8||++scan.visited>128){note("子目录过多或层级超过 8 层");return false;}
    Visit v={&c,g,base,&scan,(char **)calloc(128,sizeof(char *)),0,0,true};
    if(!v.children){note("扫描目录内存不足");return false;}
    moink_smb_visit(visit_entry,&v);
    struct smb2dir *dir=smb2_opendir(s,base);
    moink_smb_visit(nullptr,nullptr);
    if(dir)smb2_closedir(s,dir);
    else if(v.ok){note("无法读取目录，请检查路径或读取权限");v.ok=false;}
    for(unsigned i=0;v.ok&&i<v.nc;i++)v.ok=walk(s,c,g,v.children[i],scan,depth+1);
    for(unsigned i=0;i<v.nc;i++)free(v.children[i]);
    free(v.children);return v.ok&&valid(g);
}
struct Reader {struct smb2_context *s;struct smb2fh *f;unsigned g;int read_error;};
static int32_t jpeg_read(JPEGFILE *f,uint8_t *p,int32_t n){
    Reader *r=(Reader *)f->fHandle;if(!valid(r->g))return 0;
    n=n<f->iSize-f->iPos?n:f->iSize-f->iPos;int got=0;
    while(got<n){int chunk=n-got;if(chunk>8192)chunk=8192;unsigned start=(unsigned)esp_timer_get_time();int k=smb2_pread(r->s,r->f,p+got,chunk,f->iPos);io_ms=io_ms+((unsigned)esp_timer_get_time()-start)/1000;io_calls=io_calls+1;if(k<=0){r->read_error=k?k:-1;break;}got+=k;f->iPos+=k;read_pos=f->iPos;power_activity();}
    return got;
}
static int32_t jpeg_seek(JPEGFILE *f,int32_t p){if(p<0||p>f->iSize)return -1;f->iPos=p;return p;}
static void jpeg_close(void *){}
struct Image {Reader r;JPEGDEC *decoder;uint8_t *fb;int sw,sh,orientation,fw,fh,dw,dh,ox,oy;};
static int ceil_div(int64_t a,int b){return (int)((a+b-1)/b);}
static void layout(Image *im,bool cover){
    int ow=im->orientation>=5?im->sh:im->sw,oh=im->orientation>=5?im->sw:im->sh;
    im->dw=im->fh;
    im->dh=cover?ceil_div((int64_t)oh*im->dw,ow):oh*im->dw/ow;
    if(cover?im->dh<im->fw:im->dh>im->fw){im->dh=im->fw;im->dw=cover?ceil_div((int64_t)ow*im->dh,oh):ow*im->dh/oh;}
    if(im->dw<1)im->dw=1;
    if(im->dh<1)im->dh=1;
    im->ox=(im->fh-im->dw)/2;im->oy=(im->fw-im->dh)/2;
}
static int jpeg_draw(JPEGDRAW *d){
    Image *im=(Image *)d->pUser;if(!valid(im->r.g))return 0;
    const int bayer[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
    int ow=im->orientation>=5?im->sh:im->sw,oh=im->orientation>=5?im->sw:im->sh;
    // Compute each source-column/row's destination interval once. This keeps
    // exact ceil/EXIF/clipping semantics without four 64-bit divides per pixel.
    if(d->iWidthUsed>64||d->iHeight>64)return 0;
    int lo[2][64],hi[2][64];bool rotated=im->orientation>=5;
    for(int axis=0;axis<2;axis++){
        int count=axis?d->iHeight:d->iWidthUsed;
        bool horizontal=rotated?axis==1:axis==0;
        int extent=horizontal?im->dw:im->dh,source=horizontal?ow:oh;
        int offset=horizontal?im->ox:im->oy,limit=horizontal?im->fh:im->fw;
        for(int k=0;k<count;k++){
            int pos=(axis?d->y:d->x)+k;
            bool mirror=horizontal?(im->orientation==2||im->orientation==3||im->orientation==6||im->orientation==7):(im->orientation==3||im->orientation==4||im->orientation==7||im->orientation==8);
            if(mirror)pos=source-1-pos;
            lo[axis][k]=ceil_div((int64_t)pos*extent,source);
            hi[axis][k]=ceil_div((int64_t)(pos+1)*extent,source);
            if(lo[axis][k]<-offset)lo[axis][k]=-offset;
            if(hi[axis][k]>limit-offset)hi[axis][k]=limit-offset;
        }
    }
    int count=d->iHeight*d->iWidthUsed;
    for(int at=0;at<count;at++){
        int x=at%d->iWidthUsed,y=at/d->iWidthUsed;
        if(d->x+x<0||d->y+y<0||d->x+x>=im->sw||d->y+y>=im->sh)continue;
        int x0=rotated?lo[1][y]:lo[0][x],x1=rotated?hi[1][y]:hi[0][x];
        int y0=rotated?lo[0][x]:lo[1][y],y1=rotated?hi[0][x]:hi[1][y];
        if(x0>=x1||y0>=y1)continue;
        uint16_t rgb=d->pPixels[y*d->iWidth+x];int r=((rgb>>11)&31)*255/31,green=((rgb>>5)&63)*255/63,b=(rgb&31)*255/31;
        for(int yy=y0;yy<y1;yy++)for(int xx=x0;xx<x1;xx++){
            int u=xx+im->ox,v=yy+im->oy;if(u<0||v<0||u>=im->fh||v>=im->fw)continue;
            int noise=(bayer[(v&3)*4+(u&3)]*2-15)*3;
            int rr=r+noise,gg=green+noise,bb=b+noise;int pal[4][3]={{0,0,0},{255,255,255},{255,230,0},{230,0,0}};int best=0,dist=0x7fffffff;
            for(int k=0;k<4;k++){int dr=rr-pal[k][0],dg=gg-pal[k][1],db=bb-pal[k][2];int dd=dr*dr+dg*dg+db*db;if(dd<dist){dist=dd;best=k;}}
            size_t offset=(im->fh-1-u)*(im->fw/4)+v/4;int shift=6-2*(v%4);im->fb[offset]=(im->fb[offset]&~(3<<shift))|(best<<shift);
        }
    }
    power_activity();static TickType_t yielded;TickType_t now=xTaskGetTickCount();if(now-yielded>=pdMS_TO_TICKS(25)){yielded=now;vTaskDelay(1);}return 1;
}
static int draw_image(uint8_t *fb,void *user){
    Image *im=(Image *)user;im->fb=fb;memset(fb,0x55,im->fw*im->fh/4);
    return valid(im->r.g)&&im->decoder->decode(0,0,0)&&valid(im->r.g)?0:-1;
}
static bool refresh(const Config &c,unsigned g){
    if(!netif_sta_up()){note("请先在右上角设置中连接家庭 WiFi");return false;}
    netif_network_lock();
    struct smb2_context *s=smb2_init_context();if(!s){note("内存不足，无法连接 NAS");netif_network_unlock();return false;}
    smb2_set_timeout(s,8);smb2_set_security_mode(s,SMB2_NEGOTIATE_SIGNING_ENABLED);smb2_set_password(s,c.password);
    struct smb2_url *url=smb2_parse_url(s,c.address);bool ok=false;
    if(!url){note("SMB 连接地址无效");goto done;}
    {
        int result=smb2_connect_share(s,url->server,url->share,c.user);
        if(result<0){
            char failure[192];
            snprintf(failure,sizeof(failure),"NAS 连接失败 (%d)：%.145s",result,smb2_get_error(s));
            note(failure);goto done;
        }
    }
    if(valid(g)){
        Scan *scan=(Scan *)calloc(1,sizeof(Scan));
        if(scan){
            lock();strlcpy(scan->previous,attempted,sizeof(scan->previous));ignored_heic=ignored_video=0;unlock();
            char base[512];int len=snprintf(base,sizeof(base),"%s%s%s",url->path?url->path:"",url->path&&url->path[0]&&c.directory[0]?"/":"",c.directory[0]=='/'?c.directory+1:c.directory);
            note("正在扫描照片目录");
            if(len>=0&&len<sizeof(base)&&walk(s,c,g,base,*scan,0)){
                lock();total=scan->count;unlock();
                if(!scan->chosen[0]){strlcpy(scan->chosen,scan->first,512);scan->chosen_size=scan->first_size;}
                if(!scan->chosen[0])note(scan->count?"无可播放 JPEG，保存设置可重试已跳过的文件":"目录无 JPEG（不播放 HEIC/视频）");
                else if(scan->chosen_size>32*1024*1024 || !scan->chosen_size){note("JPEG 需小于 32 MiB");remember_bad(scan->chosen);}
                else{
                    lock();strlcpy(attempted,scan->chosen,sizeof(attempted));image_bytes=scan->chosen_size;read_pos=0;io_ms=0;io_calls=0;unlock();
                    char failure[192]="打开照片失败：检查权限/网络";bool permanent=false;
                    struct smb2fh *f=smb2_open(s,scan->chosen,O_RDONLY);
                    if(f){
                        JPEGDEC *jpeg=new(std::nothrow) JPEGDEC;
                        if(jpeg){
                            Image im={};im.r={s,f,g,false};im.decoder=jpeg;
                            if(jpeg->open(&im.r,(int)scan->chosen_size,jpeg_close,jpeg_read,jpeg_seek,jpeg_draw)){
                                im.sw=jpeg->getWidth();im.sh=jpeg->getHeight();im.orientation=jpeg->getOrientation();if(im.orientation<1||im.orientation>8)im.orientation=1;
                                const epd_profile_t *profile=epd_profile();im.fw=profile->w;im.fh=profile->h;
                                int ow=im.orientation>=5?im.sh:im.sw,oh=im.orientation>=5?im.sw:im.sh;
                                if(jpeg->getJPEGType()==JPEG_MODE_PROGRESSIVE){strlcpy(failure,"已跳过渐进式 JPEG，请转换为普通 JPEG",sizeof(failure));permanent=true;}
                                else if(ow>0&&oh>0&&ow<=8192&&oh<=8192){
                                    layout(&im,c.cover);
                                    jpeg->setUserPointer(&im);jpeg->setPixelType(RGB565_LITTLE_ENDIAN);jpeg->setMaxOutputSize(4);note("正在读取并刷新照片");
                                    ok=frame_render_display(im.fw,im.fh,draw_image,&im)==0;
                                    if(!ok){if(im.r.read_error)snprintf(failure,sizeof(failure),"SMB 读取失败 %d: %.110s",im.r.read_error,smb2_get_error(s));else if(jpeg->getLastError()!=JPEG_SUCCESS){snprintf(failure,sizeof(failure),"JPEG 解码失败（错误 %d），已临时跳过此文件",jpeg->getLastError());permanent=true;}else strlcpy(failure,"刷屏失败或忙，请检查屏幕",sizeof(failure));}
                                    if(ok&&valid(g)){lock();strlcpy(last,scan->chosen,sizeof(last));unlock();note("照片已刷新");}
                                }
                                else{strlcpy(failure,"JPEG 尺寸超过 8192",sizeof(failure));permanent=true;}
                                jpeg->close();
                            }
                            else{snprintf(failure,sizeof(failure),"JPEG 头部无法解析（错误 %d），稍后尝试其他照片",jpeg->getLastError());permanent=!im.r.read_error&&jpeg->getLastError()!=JPEG_ERROR_MEMORY;}
                            delete jpeg;
                        }
                        else snprintf(failure,sizeof(failure),"JPEG 解码器内存不足：需要 %u，空闲 %u / 最大块 %u",(unsigned)sizeof(JPEGDEC),(unsigned)esp_get_free_heap_size(),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
                        smb2_close(s,f);
                    }
                    if(!ok&&valid(g)){if(permanent)remember_bad(scan->chosen);lock();failures++;unlock();note(failure);}
                }
            }
            free(scan);
        }else note("内存不足，无法扫描目录");
    }
done:
    if(url){smb2_destroy_url(url);}
    smb2_destroy_context(s);netif_network_unlock();return ok;
}
static void worker(void *){
    unsigned previous=0;int64_t due=0;
    for(;;){
        lock();Config c=cfg;unsigned g=generation;bool run=c.enabled&&!manual;unlock();
        int64_t now=esp_timer_get_time();
        if(run&&(previous!=g||now>=due)){previous=g;bool ok=refresh(c,g);due=esp_timer_get_time()+(int64_t)(ok?c.interval:30)*1000000;}
        lock();bool idle=!cfg.enabled||manual;if(idle)running=false;unlock();if(idle){power_activity();vTaskDelete(nullptr);return;}
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
static void launch(){lock();bool start=cfg.enabled&&!running;if(start)running=true;unlock();if(start&&xTaskCreate(worker,"native_smb",12288,nullptr,3,nullptr)!=pdPASS){lock();running=false;unlock();note("内存不足，无法启动相册任务");}}
void nas_init(){
    if(mutex)return;
    mutex=xSemaphoreCreateMutex();if(!mutex)return;
    nvs_handle_t h;if(nvs_open("moink",NVS_READONLY,&h)==ESP_OK){Config stored={};size_t n=sizeof(stored);if(nvs_get_blob(h,"native_smb",&stored,&n)==ESP_OK&&n==sizeof(stored)&&stored.version==1&&stored.interval>=60&&stored.interval<=86400){uint8_t cover=0;nvs_get_u8(h,"nas_cover",&cover);stored.cover=cover==1;cfg=stored;}nvs_close(h);}
}
void nas_start(){
    nas_init();if(!mutex)return;
    if(cfg.enabled){carousel_set_off();calendar_set_off();}
    launch();
}
