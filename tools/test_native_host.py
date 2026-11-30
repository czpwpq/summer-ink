"""Compile the actual nas.cpp + JPEG decoder on the host with mocked board/SMB I/O.
Usage: python tools/test_native_host.py /path/to/zig.exe
Requires Pillow to create JPEG fixtures; never contacts a NAS.
"""
from pathlib import Path
import subprocess,sys,tempfile
from PIL import Image
root=Path(__file__).resolve().parents[1]
header=r'''
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <vector>
#include <string>
#include <fcntl.h>
#include "cJSON.h"
extern "C" void nas_manual_begin();
extern "C" void nas_manual_end(bool);
using SemaphoreHandle_t=int;using nvs_handle_t=int;using esp_err_t=int;
#define ESP_OK 0
#define NVS_READONLY 0
#define NVS_READWRITE 1
#define portMAX_DELAY 0
#define pdPASS 1
#define pdMS_TO_TICKS(x) (x)
static size_t strlcpy(char *d,const char *s,size_t n){size_t l=strlen(s);if(n){size_t k=l<n-1?l:n-1;memcpy(d,s,k);d[k]=0;}return l;}
static int xSemaphoreCreateMutex(){return 1;}static int xSemaphoreTake(int,int){return 1;}static void xSemaphoreGive(int){}
static int task_creates=0;static int xTaskCreate(void(*)(void*),const char*,int,void*,int,void*){task_creates++;return 1;}static void vTaskDelay(int){}
static std::vector<unsigned char> nvs_blob;
static int stored_cover=-1,stored_recipe=-1;
static int nvs_set_u8(int,const char*k,uint8_t v){if(!strcmp(k,"nas_recipe"))stored_recipe=v;else stored_cover=v;return 0;}
static int nvs_get_u8(int,const char*k,uint8_t *v){int value=!strcmp(k,"nas_recipe")?stored_recipe:stored_cover;if(value<0)return -1;*v=value;return 0;}
static int nvs_open(const char*,int,int *h){*h=1;return 0;}static void nvs_close(int){}
static int nvs_get_blob(int,const char*,void *p,size_t *n){if(nvs_blob.empty())return -1;if(*n<nvs_blob.size())return -1;*n=nvs_blob.size();memcpy(p,nvs_blob.data(),*n);return 0;}
static int nvs_set_blob(int,const char*,const void*p,size_t n){nvs_blob.assign((const unsigned char*)p,(const unsigned char*)p+n);return 0;}static int nvs_commit(int){return 0;}
static bool netif_sta_up(){return true;}static void power_activity(){}static int carousel_set_off(){return 0;}static int calendar_set_off(){return 0;}
static void cloud_manual_begin(){}static void cloud_manual_end(bool){}
static void vTaskDelete(void*){}
#define MALLOC_CAP_8BIT 1
static unsigned esp_get_free_heap_size(){return 100000;}static unsigned heap_caps_get_largest_free_block(int){return 80000;}
static void netif_network_lock(){}static void netif_network_unlock(){}
using TickType_t=unsigned;static TickType_t xTaskGetTickCount(){static unsigned ticks=0;return ++ticks;}
static int64_t esp_timer_get_time(){return 0;}static unsigned esp_random(){static unsigned s=13;s=s*1664525+1013904223;return s;}
struct epd_profile_t{int w,h;};static const epd_profile_t *epd_profile(){static epd_profile_t p={768,552};return &p;}
static std::vector<uint8_t> result;static int displays=0;
static int frame_render_display(int w,int h,int(*draw)(uint8_t*,void*),void *u){result.assign(w*h/4,0);int r=draw(result.data(),u);if(!r)displays++;return r;}
static std::vector<std::vector<uint8_t>> recipe_frames;
static int frame_render_recipe(int(*draw)(uint8_t*,unsigned,void*),void *u,unsigned *elapsed){recipe_frames.clear();for(unsigned s=0;s<4;s++){result.assign(768*552/4,0);int r=draw(result.data(),s,u);if(r)return r;recipe_frames.push_back(result);}*elapsed=20000;return 0;}
#define SMB2_NEGOTIATE_SIGNING_ENABLED 1
#define SMB2_TYPE_FILE 0
#define SMB2_TYPE_DIRECTORY 1
#define SMB2_TYPE_LINK 2
struct smb2_context{};struct smb2dir{};struct smb2fh{FILE*f;};
static const char *smb2_get_error(smb2_context*){return "host read error";}
struct smb2_stat_64{int smb2_type;uint64_t smb2_size;};struct smb2dirent{const char*name;smb2_stat_64 st;};
struct smb2_url{const char *server,*share,*path;};
static const char *fixture;static uint64_t fixture_size;static int many=0;static bool interrupt_read=false,mixed=false;
static int (*visitor)(smb2dirent*,void*);static void *visitor_user;
extern "C" void moink_smb_visit(int(*v)(smb2dirent*,void*),void*u){visitor=v;visitor_user=u;}
static smb2_context *smb2_init_context(){return new smb2_context;}
static void smb2_destroy_context(smb2_context*s){delete s;}static void smb2_set_timeout(smb2_context*,int){}
static void smb2_set_security_mode(smb2_context*,int){}static void smb2_set_password(smb2_context*,const char*){}
static smb2_url *smb2_parse_url(smb2_context*,const char*){return new smb2_url{"nas","photo",""};}static void smb2_destroy_url(smb2_url*u){delete u;}
static int smb2_connect_share(smb2_context*,const char*,const char*,const char*){return 0;}
static smb2dir *smb2_opendir(smb2_context*,const char*){
 if(mixed)for(const char *name:{"a.heic","b.mov","c.mp4"}){smb2dirent e={name,{SMB2_TYPE_FILE,100}};if(visitor&&visitor(&e,visitor_user)<0)return nullptr;}
 for(int i=0;i<(many?many:3);i++){char p[40];if(many)snprintf(p,sizeof(p),"%04d.jpg",i);else snprintf(p,sizeof(p),"%c.jpg",'c'-i);smb2dirent e={p,{SMB2_TYPE_FILE,fixture_size}};if(visitor&&visitor(&e,visitor_user)<0)return nullptr;}
 return new smb2dir;
}
static void smb2_closedir(smb2_context*,smb2dir *d){delete d;}
static smb2fh *smb2_open(smb2_context*,const char*,int flags){if(flags!=O_RDONLY)abort();FILE*f=fopen(fixture,"rb");return f?new smb2fh{f}:nullptr;}
static int smb2_close(smb2_context*,smb2fh*f){fclose(f->f);delete f;return 0;}
static int smb2_pread(smb2_context*,smb2fh*f,uint8_t*p,int n,int off){if(interrupt_read){interrupt_read=false;nas_manual_begin();nas_manual_end(true);}fseek(f->f,off,SEEK_SET);return (int)fread(p,1,n,f->f);}
'''
main=r'''
#include <cassert>
#undef assert
#define assert(expr) do { if(!(expr)){fprintf(stderr,"CHECK FAILED line %d: %s; status=%s\n",__LINE__,#expr,message);exit(1);} } while(0)
int main(int argc,char**argv){
 assert(argc==13);fixture=argv[1];FILE*f=fopen(fixture,"rb");assert(f);fseek(f,0,SEEK_END);fixture_size=ftell(f);fclose(f);
 nas_start();char err[256];cfg.enabled=true;
 for(int orientation=1;orientation<=8;orientation++)for(int cover=0;cover<2;cover++){
  FILE *input=fopen(fixture,"rb");assert(input);smb2fh handle={input};smb2_context context={};
  JPEGDEC decoder;Image im={};im.r={&context,&handle,generation,0};im.decoder=&decoder;
  assert(decoder.open(&im.r,fixture_size,jpeg_close,jpeg_read,jpeg_seek,jpeg_draw));
  im.sw=decoder.getWidth();im.sh=decoder.getHeight();im.orientation=orientation;im.fw=768;im.fh=552;layout(&im,cover);
  std::vector<uint8_t> guarded(768*552/4+64,0xa5);im.fb=guarded.data()+32;
  decoder.setUserPointer(&im);decoder.setPixelType(RGB565_LITTLE_ENDIAN);decoder.setMaxOutputSize(4);
  assert(decoder.decode(0,0,0));decoder.close();fclose(input);
  for(int k=0;k<32;k++)assert(guarded[k]==0xa5&&guarded[guarded.size()-1-k]==0xa5);
 }

 cfg.enabled=false;
 cJSON*j=cJSON_Parse("{\"address\":\"smb://nas/photo\",\"directory\":\"\",\"username\":\"reader\",\"password\":\"secret-test\",\"enabled\":true,\"recursive\":true,\"mode\":\"sequential\",\"interval\":60}");
 assert(nas_configure(j,err,sizeof(err)));cJSON_Delete(j);assert(nas_enabled());
 cJSON *status=nas_status();char *json=cJSON_PrintUnformatted(status);assert(!strstr(json,"secret-test"));free(json);cJSON_Delete(status);
 assert(refresh(cfg,generation));assert(!strcmp(last,"a.jpg"));assert(displays==1);
 assert(refresh(cfg,generation));assert(!strcmp(last,"b.jpg"));
 assert(refresh(cfg,generation));assert(!strcmp(last,"c.jpg"));
 assert(refresh(cfg,generation));assert(!strcmp(last,"a.jpg"));
 bool colours[4]={};for(uint8_t b:result)for(int k=0;k<4;k++)colours[(b>>(k*2))&3]=true;for(bool b:colours)assert(b);
 assert(!cfg.cover&&stored_cover==0);
 // Decode real JPEGs through the same board callback, including EXIF rotation
 // and extreme aspect ratios that would overflow 32-bit cover mapping.
 for(int k=2;k<7;k++){
  
  fixture=argv[k];f=fopen(fixture,"rb");assert(f);fseek(f,0,SEEK_END);fixture_size=ftell(f);fclose(f);
  cfg.cover=false;assert(refresh(cfg,generation));assert(result.front()==0x55&&result.back()==0x55);
  cfg.cover=true;assert(refresh(cfg,generation));for(uint8_t b:result)assert(b==0);
 }
 fixture=argv[1];f=fopen(fixture,"rb");fseek(f,0,SEEK_END);fixture_size=ftell(f);fclose(f);cfg.cover=false;
 for(int orientation=1;orientation<=8;orientation++){Image im={};im.sw=80;im.sh=40;im.orientation=orientation;im.fw=768;im.fh=552;layout(&im,true);assert(im.dw>=552&&im.dh>=768);assert(im.ox==(552-im.dw)/2&&im.oy==(768-im.dh)/2);assert((int64_t)im.dw*(orientation>=5?80:40)==(int64_t)im.dh*(orientation>=5?40:80));}
 // New mode is round-tripped, survives restart, and omitted fields preserve it.
 j=cJSON_Parse("{\"address\":\"smb://nas/photo\",\"directory\":\"\",\"username\":\"reader\",\"enabled\":true,\"recursive\":true,\"mode\":\"sequential\",\"interval\":60,\"fit\":\"cover\"}");assert(nas_configure(j,err,sizeof(err)));cJSON_Delete(j);assert(cfg.cover&&stored_cover==1);nas_start();assert(cfg.cover);
 j=cJSON_Parse("{\"address\":\"smb://nas/photo\",\"directory\":\"\",\"username\":\"reader\",\"enabled\":true,\"recursive\":true,\"mode\":\"sequential\",\"interval\":60,\"fit\":\"stretch\"}");assert(!nas_configure(j,err,sizeof(err)));cJSON_Delete(j);assert(cfg.cover);
 // A failed manual upload resumes the saved enabled configuration.
 unsigned old=generation;nas_manual_begin();assert(!valid(old));running=true;worker(nullptr);assert(!running);int creates=task_creates;nas_manual_end(false);assert(nas_enabled()&&running&&task_creates==creates+1);
 many=100000;last[0]=attempted[0]=0;assert(refresh(cfg,generation));assert(total==100000);assert(!strcmp(last,"0000.jpg"));many=0;
 // Stop during JPEG header/read: cancelled auto work may not display afterwards.
 int before=displays;interrupt_read=true;assert(!refresh(cfg,generation));assert(!nas_enabled());assert(displays==before);
 Config stored={};size_t n=sizeof(stored);assert(!nvs_get_blob(1,"native_smb",&stored,&n));assert(!stored.enabled);
 // Re-enable then stop/save through the same API used by the page.
 j=cJSON_Parse("{\"address\":\"smb://nas/photo\",\"directory\":\"\",\"username\":\"reader\",\"enabled\":true,\"recursive\":true,\"mode\":\"random\",\"interval\":60}");assert(nas_configure(j,err,sizeof(err)));cJSON_Delete(j);
 assert(cfg.cover);for(int i=0;i<8;i++){std::string prior=last;assert(refresh(cfg,generation));assert(prior!=last);}
 j=cJSON_Parse("{\"address\":\"smb://attacker/photo\",\"directory\":\"\",\"username\":\"reader\",\"enabled\":true,\"recursive\":true,\"mode\":\"random\",\"interval\":60}");assert(!nas_configure(j,err,sizeof(err)));cJSON_Delete(j);
 j=cJSON_Parse("{\"address\":\"smb://nas/photo\",\"directory\":\"\",\"username\":\"reader\",\"enabled\":false,\"recursive\":true,\"mode\":\"random\",\"interval\":60}");assert(nas_configure(j,err,sizeof(err)));cJSON_Delete(j);assert(!nas_enabled());assert(nas_sleep_blocked());running=false;assert(!nas_sleep_blocked());
 // Simulate a pre-upgrade blob: the old padding byte is not a saved fit mode.
 nvs_blob[7]=0xff;stored_cover=-1;mutex=0;nas_init();assert(!cfg.cover&&!strcmp(cfg.user,"reader"));
 cfg.enabled=true;cfg.random=false;bad_count=0;attempted[0]=0;fixture=argv[7];f=fopen(fixture,"rb");fseek(f,0,SEEK_END);fixture_size=ftell(f);fclose(f);int shown=displays;
 assert(!refresh(cfg,generation));assert(bad_count==1&&!strcmp(attempted,"a.jpg"));assert(!refresh(cfg,generation));assert(bad_count==2&&!strcmp(attempted,"b.jpg"));assert(displays==shown);
 fixture=argv[1];f=fopen(fixture,"rb");fseek(f,0,SEEK_END);fixture_size=ftell(f);fclose(f);mixed=true;assert(refresh(cfg,generation));assert(!strcmp(last,"c.jpg"));assert(total==3&&ignored_heic==1&&ignored_video==2);mixed=false;
 bad_count=0;attempted[0]=0;fixture=argv[8];f=fopen(fixture,"rb");fseek(f,0,SEEK_END);fixture_size=ftell(f);fclose(f);shown=displays;assert(!refresh(cfg,generation));assert(strstr(message,"渐进式")&&bad_count==1&&displays==shown);
 // Removed experimental mode rejects stale clients and ignores its persisted flag.
 j=cJSON_Parse("{\"address\":\"smb://nas/photo\",\"directory\":\"\",\"username\":\"reader\",\"enabled\":false,\"recursive\":true,\"mode\":\"sequential\",\"interval\":60,\"colour\":\"recipe\"}");assert(!nas_configure(j,err,sizeof(err)));cJSON_Delete(j);stored_recipe=1;mutex=0;nas_init();cJSON *basic=nas_status();assert(!strcmp(cJSON_GetObjectItem(basic,"colour")->valuestring,"basic"));cJSON_Delete(basic);
 j=cJSON_Parse("{\"address\":\"smb://nas/photo\",\"directory\":\"\",\"username\":\"reader\",\"enabled\":false,\"recursive\":true,\"mode\":\"sequential\",\"interval\":60,\"colour\":\"invalid\"}");assert(!nas_configure(j,err,sizeof(err)));cJSON_Delete(j);
 assert(nvs_blob.size()==940);
 puts("PASS: native config, contain/cover + EXIF + extreme ratios, old-blob compatibility, credential isolation, 100000-file streaming scan, JPEG output and cancellation; removed experimental selection rejected and legacy flag ignored");
}
'''
def run(zig):
    with tempfile.TemporaryDirectory() as folder:
        d=Path(folder)
        source=(root/'src/nas.cpp').read_text(encoding='utf-8')
        start=source.index('#include "nas.h"');end=source.index('#include "JPEGDEC.h"')
        source=source[:start]+'#include "host.h"\n'+source[end:]
        # Compare optimized source intervals against the previous direct EXIF
        # coordinate calculation at every decoded source sample.
        reference=r"""
        int sx=d->x+x,sy=d->y+y,px=sx,py=sy;
        switch(im->orientation){case 2:px=im->sw-1-sx;break;case 3:px=im->sw-1-sx;py=im->sh-1-sy;break;case 4:py=im->sh-1-sy;break;case 5:px=sy;py=sx;break;case 6:px=im->sh-1-sy;py=sx;break;case 7:px=im->sh-1-sy;py=im->sw-1-sx;break;case 8:px=sy;py=im->sw-1-sx;break;}
        int rx0=ceil_div((int64_t)px*im->dw,ow),rx1=ceil_div((int64_t)(px+1)*im->dw,ow),ry0=ceil_div((int64_t)py*im->dh,oh),ry1=ceil_div((int64_t)(py+1)*im->dh,oh);
        if(rx0 < -im->ox)rx0=-im->ox;if(rx1>im->fh-im->ox)rx1=im->fh-im->ox;
        if(ry0 < -im->oy)ry0=-im->oy;if(ry1>im->fw-im->oy)ry1=im->fw-im->oy;
        if(x0!=rx0||x1!=rx1||y0!=ry0||y1!=ry1)abort();
        """
        source=source.replace('        if(x0>=x1||y0>=y1)continue;',reference+'        if(x0>=x1||y0>=y1)continue;')
        # Extern C declarations normally come from nas.h.
        header_full=header+'\nextern "C" {void nas_init();void nas_start();cJSON *nas_status();bool nas_configure(const cJSON*,char*,size_t);bool nas_enabled();}\n'
        (d/'host.h').write_text(header_full,encoding='utf-8');(d/'test.cpp').write_text(source+'\n'+main,encoding='utf-8')
        (d/'recipe_palette.h').write_bytes((root/'src/recipe_palette.h').read_bytes())
        image=Image.new('RGB',(40,60),'white');image.paste('black',(0,0,20,30));image.paste('yellow',(20,0,40,30));image.paste('red',(0,30,20,60));image.save(d/'fixture.jpg',quality=100,subsampling=0)
        cases=[]
        for name,size,orientation in [('portrait',(40,60),1),('landscape',(80,40),1),('rotated',(80,40),6),('wide',(8192,1),1),('tall',(1,8192),1)]:
            p=d/(name+'.jpg');img=Image.new('RGB',size,'black');
            if name=='landscape':
                img.paste('red',(0,0,24,40));img.paste('red',(56,0,80,40))
            exif=Image.Exif();exif[274]=orientation;img.save(p,quality=100,subsampling=0,exif=exif);cases.append(str(p))
        (d/'bad.jpg').write_bytes(b'not really a JPEG');Image.new('RGB',(80,40),'black').save(d/'progressive.jpg',progressive=True);cases.extend([str(d/'bad.jpg'),str(d/'progressive.jpg')])
        recipe=Image.new('RGB',(1600,2400),(213,176,181));recipe.paste((125,141,150),(800,0,1600,2400));recipe.save(d/'recipe.jpg',quality=95,subsampling=0);cases.append(str(d/'recipe.jpg'))
        for sampling in [1,2]:
            p=d/f'recipe-sampling-{sampling}.jpg';recipe.save(p,quality=95,subsampling=sampling);cases.append(str(p))
        gray=recipe.convert('L');gray.save(d/'recipe-grayscale.jpg',quality=95);cases.append(str(d/'recipe-grayscale.jpg'))
        target=['-target','x86-windows-gnu','-DESP_PLATFORM'] if sys.platform=='win32' else []
        subprocess.run([zig,'cc']+target+['-O1','-fno-sanitize=all','-c',str(root/'components/cjson/cJSON.c'),'-o',str(d/'json.o')],check=True)
        subprocess.run([zig,'c++']+target+['-std=c++17','-O1','-fno-sanitize=all','-I'+str(root/'components/cjson'),'-I'+str(root/'components/jpegdec'),str(d/'test.cpp'),str(root/'components/jpegdec/JPEGDEC.cpp'),str(d/'json.o'),'-o',str(d/'test.exe')],check=True)
        subprocess.run([str(d/'test.exe'),str(d/'fixture.jpg')]+cases,check=True)
if __name__=='__main__':run(sys.argv[1])
