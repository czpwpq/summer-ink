/* Shared weather/gallery worker: only one network display source owns the screen. */
static int gallery_save(void){nvs_handle_t h;int e=nvs_open("moink",NVS_READWRITE,&h);if(e)return e;e=nvs_set_blob(h,"gallery_cfg",&gallery,sizeof(gallery));if(!e)e=nvs_set_str(h,"gallery_token",gallery_token);if(!e)e=nvs_set_str(h,"gallery_select",gallery_selected);if(!e)e=nvs_commit(h);nvs_close(h);return e;}
static bool gallery_active(unsigned g){lock();bool ok=generation==g&&!hold;unlock();return ok;}
static void gallery_note(const char *s){lock();strlcpy(gallery_message,s,sizeof(gallery_message));unlock();}
static int gallery_draw(uint8_t *fb,void *arg){
    unsigned g=*(unsigned*)arg;Gallery c;lock();c=gallery;unlock();
    const epd_profile_t *p=epd_profile();char url[1024];char *cat=encode(gallery_selected[0]?gallery_selected:c.category);if(!cat)return -1;
    snprintf(url,sizeof(url),"%s/api/frame?category=%s&w=%u&h=%u&order=%s&fit=%s&after=%s&interval=%u",c.url,cat,p->w,p->h,c.random?"random":"sequential",c.cover?"cover":"contain",gallery_last,c.interval);free(cat);
    netif_network_lock();static const char *protocols[]={"http/1.1",NULL};esp_http_client_config_t hc={.url=url,.cert_pem=gallery_roots_pem,.timeout_ms=60000,.disable_auto_redirect=true,.buffer_size=1024,.buffer_size_tx=1024,.alpn_protos=protocols};
    esp_http_client_handle_t h=esp_http_client_init(&hc);int result=-1;esp_err_t opened=ESP_FAIL;uint8_t head[16];unsigned off=0;uint16_t crc=0xffff;
    if(!h){netif_network_unlock();return -1;}
    esp_http_client_set_header(h,"User-Agent","SummerInk/1.14.1");GalleryCrypto *secure=&gallery_secure;if(!gallery_crypto_headers(h,url,gallery_token,secure))goto done;
    opened=esp_http_client_open(h,0);if(opened!=ESP_OK||esp_http_client_fetch_headers(h)<0)goto done;
    gallery_http=esp_http_client_get_status_code(h);if(gallery_http!=200)goto done;
    if(secure->enabled){
        if(!gallery_crypto_frame(secure,h,head,fb,p->w*p->h/4,gallery_active,g))goto done;
    }else{
        while(off<16){int n=esp_http_client_read(h,(char*)head+off,16-off);if(n<=0)goto done;off+=n;}
    }
    {unsigned w=(head[4]<<8)|head[5],height=(head[6]<<8)|head[7];uint32_t bytes=((uint32_t)head[8]<<24)|((uint32_t)head[9]<<16)|(head[10]<<8)|head[11];
    if(head[0]!=0xa5||head[1]!=0x5a||head[2]!=(p->w==800?2:1)||w!=p->w||height!=p->h||bytes!=p->w*p->h/4)goto done;
    off=secure->enabled?bytes:0;while(off<bytes&&gallery_active(g)){int n=esp_http_client_read(h,(char*)fb+off,bytes-off>1024?1024:bytes-off);if(n<=0)goto done;for(int i=0;i<n;i++){crc^=(uint16_t)fb[off+i]<<8;for(int b=0;b<8;b++)crc=(crc&0x8000)?(crc<<1)^0x1021:crc<<1;}off+=n;power_activity();}
    if(secure->enabled)for(unsigned k=0;k<bytes;k++){crc^=(uint16_t)fb[k]<<8;for(int b=0;b<8;b++)crc=(crc&0x8000)?(crc<<1)^0x1021:crc<<1;}
    if(off!=bytes||crc!=((head[12]<<8)|head[13])||!gallery_active(g))goto done;
    snprintf(gallery_last,sizeof(gallery_last),"%04x",(head[14]<<8)|head[15]);result=0;}
done:if(!gallery_http){int tls=0,flags=0;esp_err_t api=esp_http_client_get_and_clear_last_tls_error(h,&tls,&flags);if(api==0x8001)strlcpy(network_error,"域名解析失败，请检查路由器DNS后重试",sizeof(network_error));else snprintf(network_error,sizeof(network_error),"连接 %d / TLS %04X / 底层 %d / 网络 %d",(int)opened,(unsigned)abs(tls),(int)api,esp_http_client_get_errno(h));}mbedtls_platform_zeroize(secure,sizeof(*secure));esp_http_client_close(h);esp_http_client_cleanup(h);netif_network_unlock();return result;
}
static bool gallery_run(unsigned g){
    gallery_http=0;gallery_note("正在下载图库图片");const epd_profile_t *p=epd_profile();
    int result=frame_render_display(p->w,p->h,gallery_draw,&g);
    if(result&&gallery_active(g)&&(gallery_http==0||gallery_http==200||gallery_http>=500)){gallery_note("传输暂时失败，正在重试（2/2）…");power_activity();vTaskDelay(pdMS_TO_TICKS(800));gallery_http=0;result=frame_render_display(p->w,p->h,gallery_draw,&g);}
    if(!result){gallery_note(gallery_crypto_token(gallery_token)?"加密图片已验证并更新":"图库图片已更新");return true;}
    else{char s[160];snprintf(s,sizeof(s),"图库更新失败（HTTP %d）：%.105s",gallery_http,gallery_http?"检查网址、图库服务和图片帧校验":network_error);gallery_note(s);return false;}
}
static cJSON *gallery_state(void){lock();cJSON *j=cJSON_CreateObject();cJSON_AddStringToObject(j,"catalog_status",gallery_catalog_message);cJSON_AddBoolToObject(j,"catalog_busy",gallery_catalog_pending);cJSON_AddBoolToObject(j,"multi_category",gallery_multi);cJSON_AddStringToObject(j,"selected_categories",gallery_selected);cJSON_AddBoolToObject(j,"sleep_paused",cfg.enabled||gallery.enabled||working||job);cJSON_AddBoolToObject(j,"photo_calendar",gallery_calendar);cJSON_AddBoolToObject(j,"token_set",gallery_token[0]!=0);char identity[13];gallery_identity(identity);cJSON_AddStringToObject(j,"device_id",identity);cJSON_AddBoolToObject(j,"enabled",gallery.enabled);cJSON_AddBoolToObject(j,"busy",working||job);cJSON_AddStringToObject(j,"url",gallery.url);cJSON_AddStringToObject(j,"category",gallery.category);cJSON_AddStringToObject(j,"order",gallery.random?"random":"sequential");cJSON_AddStringToObject(j,"fit",gallery.cover?"cover":"contain");cJSON_AddNumberToObject(j,"interval",gallery.interval);cJSON_AddStringToObject(j,"status",gallery_message);cJSON_AddNumberToObject(j,"http_status",gallery_http);cJSON_AddNumberToObject(j,"worker_stack_free",worker_stack_free);if(gallery_categories&&!working&&!job)cJSON_AddItemToObject(j,"categories",cJSON_Duplicate(gallery_categories,true));unlock();return j;}
static esp_err_t gallery_api(httpd_req_t *r){
    power_activity();if(r->method==HTTP_POST){if(!r->content_len||r->content_len>1024)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"length");char buf[1025];unsigned off=0;while(off<r->content_len){int n=httpd_req_recv(r,buf+off,r->content_len-off);if(n<=0)return ESP_FAIL;off+=n;}buf[off]=0;cJSON *j=cJSON_Parse(buf);const char *action=str(j,"action");
    if(!strcmp(action,"disable")){lock();bool old=gallery.enabled;gallery.enabled=false;int e=gallery_save();if(e)gallery.enabled=old;else{generation++;if(job==6||job==7)job=0;}unlock();cJSON_Delete(j);if(e)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"save failed");power_activity();gallery_note("网络图库已关闭，原休眠计时已恢复");goto response;}
    bool catalog_request=!strcmp(action,"configure")&&cJSON_IsTrue(cJSON_GetObjectItem(j,"load_categories"));lock();bool busy=working||job;unlock();if(busy&&!catalog_request){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"busy");}
    if(!strcmp(action,"configure")){Gallery next=gallery;const char *u=str(j,"url"),*cat=str(j,"category");cJSON *n=cJSON_GetObjectItem(j,"interval"),*on=cJSON_GetObjectItem(j,"enabled");
        bool valid=((!u[0]&&!cJSON_IsTrue(on))||!strncmp(u,"http://",7)||!strncmp(u,"https://",8))&&strlen(u)<sizeof(next.url)&&strlen(cat)<sizeof(next.category)&&!strchr(u,'?')&&!strchr(u,'#')&&!strchr(u,'@')&&cJSON_IsBool(on)&&cJSON_IsNumber(n)&&n->valuedouble>=60&&n->valuedouble<=86400;
        for(const char *q=u;*q;q++)if((unsigned char)*q<=32)valid=false;
        if(!valid){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"invalid gallery URL or interval (60-86400 seconds)");}
        strlcpy(next.url,u,sizeof(next.url));size_t l=strlen(next.url);while(l&&next.url[l-1]=='/')next.url[--l]=0;strlcpy(next.category,cat,sizeof(next.category));next.interval=n->valueint;next.enabled=cJSON_IsTrue(on);next.random=strcmp(str(j,"order"),"sequential")!=0;next.cover=strcmp(str(j,"fit"),"contain")!=0;
        char selected[272];strlcpy(selected,cat,sizeof(selected));const cJSON *selection=cJSON_GetObjectItem(j,"selected_categories");
        if(selection){if(!cJSON_IsString(selection)||strlen(selection->valuestring)>=sizeof(selected)){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"invalid selected categories");}strlcpy(selected,selection->valuestring,sizeof(selected));int count=0,width=0;bool valid_ids=true;for(const char *q=selected;*q;q++){if(*q==','){if(width!=16)valid_ids=false;width=0;count++;}else{if(!isxdigit((unsigned char)*q))valid_ids=false;width++;}}if(selected[0]&&(width!=16||count>=16))valid_ids=false;if(!valid_ids){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"select at most 16 valid categories");}if(count&&!gallery_multi&&strcmp(selected,gallery_selected)){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"update gallery server.py for category multi-select");}}
        char token[129];strlcpy(token,gallery_token,sizeof(token));const cJSON *credential=cJSON_GetObjectItem(j,"token");bool clear=cJSON_IsTrue(cJSON_GetObjectItem(j,"clear_token"));
        if(credential){if(!cJSON_IsString(credential)||strlen(credential->valuestring)<24||strlen(credential->valuestring)>128){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"invalid token");}for(const char *q=credential->valuestring;*q;q++)if(!isalnum((unsigned char)*q)&&*q!='_'&&*q!='-'&&*q!='.'){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"invalid token");}strlcpy(token,credential->valuestring,sizeof(token));}
        if(clear)token[0]=0;
        if(strcmp(next.url,gallery.url)&&gallery_token[0]&&!credential&&!clear&&!gallery_crypto_token(token)){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"旧版共享Token更换网址前需清除；设备Token可保留迁移");}
        lock();Gallery old=gallery;char previous[129],old_selection[272];strlcpy(old_selection,gallery_selected,sizeof(old_selection));strlcpy(gallery_selected,selected,sizeof(gallery_selected));strlcpy(previous,gallery_token,sizeof(previous));gallery=next;strlcpy(gallery_token,token,sizeof(gallery_token));int e=gallery_save();if(e){gallery=old;strlcpy(gallery_token,previous,sizeof(gallery_token));strlcpy(gallery_selected,old_selection,sizeof(gallery_selected));}else{generation++;gallery_last[0]=0;}if(!e&&next.enabled){cfg.enabled=false;save_config();}if(!e&&catalog_request){job=7;gallery_catalog_pending=true;strlcpy(gallery_catalog_message,"正在连接图库并加载分类…",sizeof(gallery_catalog_message));}unlock();if(e){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"save failed");}
        cJSON *epoch=cJSON_GetObjectItem(j,"epoch"),*tz=cJSON_GetObjectItem(j,"tz");if(cJSON_IsNumber(epoch)&&epoch->valuedouble>1700000000&&epoch->valuedouble<4102444800&&cJSON_IsNumber(tz)&&tz->valueint>=-840&&tz->valueint<=840){calendar_set_tz_minutes(tz->valueint);struct timeval tv={.tv_sec=(time_t)epoch->valuedouble+tz->valueint*60};settimeofday(&tv,NULL);}gallery_note(next.enabled?"网络图库自动更新已开启":"网络图库设置已保存，自动更新关闭");
    }else if(!strcmp(action,"refresh")||!strcmp(action,"catalog")){if(!gallery.url[0]){cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"configure URL first");}lock();job=!strcmp(action,"refresh")?6:7;unlock();}
    else{cJSON_Delete(j);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"action");}cJSON_Delete(j);launch();}
response:;cJSON *j=gallery_state();char *s=cJSON_PrintUnformatted(j);cJSON_Delete(j);if(!s)return ESP_FAIL;httpd_resp_set_type(r,"application/json");httpd_resp_set_hdr(r,"Cache-Control","no-store");int e=httpd_resp_sendstr(r,s);free(s);return e;
}
