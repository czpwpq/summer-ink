/* SIE1: signed requests and AES-256-GCM responses; never send device tokens.
 * Unauthenticated pixels may enter the staging framebuffer, but the draw callback
 * returns success only after the GCM tag, geometry and frame CRC all validate.
 */
#include "psa/crypto.h"
#include "mbedtls/platform_util.h"
#include "esp_random.h"
typedef struct {bool enabled;uint8_t key[32];char aad[1248];size_t aad_len;} GalleryCrypto;
static void gallery_identity(char id[13]);
static bool gallery_crypto_token(const char *token){
    if(strlen(token)!=64||strncmp(token,"xci_",4)||token[20]!='.')return false;
    for(int i=4;i<20;i++)if(!isxdigit((unsigned char)token[i]))return false;
    return true;
}
static void gallery_hex(const uint8_t *in,size_t n,char *out){static const char digits[]="0123456789abcdef";for(size_t i=0;i<n;i++){out[i*2]=digits[in[i]>>4];out[i*2+1]=digits[in[i]&15];}out[n*2]=0;}
static bool gallery_hmac(const uint8_t key[32],const void *msg,size_t n,uint8_t out[32]){
    psa_key_attributes_t a=PSA_KEY_ATTRIBUTES_INIT;mbedtls_svc_key_id_t k=0;size_t used=0;
    psa_set_key_type(&a,PSA_KEY_TYPE_HMAC);psa_set_key_bits(&a,256);psa_set_key_usage_flags(&a,PSA_KEY_USAGE_SIGN_MESSAGE);psa_set_key_algorithm(&a,PSA_ALG_HMAC(PSA_ALG_SHA_256));
    bool ok=psa_import_key(&a,key,32,&k)==PSA_SUCCESS&&psa_mac_compute(k,PSA_ALG_HMAC(PSA_ALG_SHA_256),msg,n,out,32,&used)==PSA_SUCCESS&&used==32;
    if(k)psa_destroy_key(k);
    psa_reset_key_attributes(&a);return ok;
}
static bool gallery_crypto_headers(esp_http_client_handle_t h,const char *url,const char *token,GalleryCrypto *s){
    memset(s,0,sizeof(*s));char id[13];gallery_identity(id);
    if(!gallery_crypto_token(token)){
        /* Compatibility for explicitly configured pre-device shared galleries. */
        if(token[0]){char value[140];snprintf(value,sizeof(value),"Bearer %s",token);esp_http_client_set_header(h,"Authorization",value);esp_http_client_set_header(h,"X-Device-ID",id);}return true;
    }
    const char *target=strstr(url,"://");if(!target)return false;target=strchr(target+3,'/');if(!target)target="/";
    uint8_t random[16],psk[32],auth[32],mac[32];char nonce[33],signature[65],ident[17];size_t used=0;
    if(psa_crypto_init()!=PSA_SUCCESS)return false;
    esp_fill_random(random,sizeof(random));gallery_hex(random,sizeof(random),nonce);memcpy(ident,token+4,16);ident[16]=0;
    int n=snprintf(s->aad,sizeof(s->aad),"GET\n%s\n%s\n%s",target,id,nonce);if(n<0||(size_t)n+48>=sizeof(s->aad))return false;s->aad_len=n;
    bool ok=psa_hash_compute(PSA_ALG_SHA_256,(const uint8_t*)token,strlen(token),psk,32,&used)==PSA_SUCCESS&&used==32
        &&gallery_hmac(psk,"SummerInk/auth/v1",17,auth)&&gallery_hmac(auth,s->aad,s->aad_len,mac);
    if(ok){
        static const char label[]="SummerInk/response/v1\n";size_t prefix=sizeof(label)-1;
        gallery_hex(mac,32,signature);
        /* Reuse bounded AAD storage instead of adding 1.2 KB to the worker stack. */
        memmove(s->aad+prefix,s->aad,s->aad_len);memcpy(s->aad,label,prefix);
        ok=gallery_hmac(psk,s->aad,s->aad_len+prefix,s->key);
        memmove(s->aad,s->aad+prefix,s->aad_len);
    }
    mbedtls_platform_zeroize(psk,sizeof(psk));mbedtls_platform_zeroize(auth,sizeof(auth));mbedtls_platform_zeroize(mac,sizeof(mac));if(!ok)return false;
    esp_http_client_set_header(h,"X-Ink-Key",ident);esp_http_client_set_header(h,"X-Ink-Nonce",nonce);esp_http_client_set_header(h,"X-Ink-Proof",signature);esp_http_client_set_header(h,"X-Device-ID",id);s->enabled=true;return true;
}
static bool gallery_aes_key(const GalleryCrypto *s,mbedtls_svc_key_id_t *key){
    psa_key_attributes_t a=PSA_KEY_ATTRIBUTES_INIT;psa_set_key_type(&a,PSA_KEY_TYPE_AES);psa_set_key_bits(&a,256);psa_set_key_usage_flags(&a,PSA_KEY_USAGE_DECRYPT);psa_set_key_algorithm(&a,PSA_ALG_GCM);
    bool ok=psa_import_key(&a,s->key,32,key)==PSA_SUCCESS;psa_reset_key_attributes(&a);return ok;
}
static uint32_t gallery_crypto_length(const uint8_t *b){return (uint32_t)b[16]<<24|(uint32_t)b[17]<<16|(uint32_t)b[18]<<8|b[19];}
static bool gallery_crypto_json(GalleryCrypto *s,char *buf,int *length){
    if(*length<36||memcmp(buf,"SIE1",4)||gallery_crypto_length((uint8_t*)buf)!=(unsigned)*length-36)return false;
    uint8_t iv[12];memcpy(iv,buf+4,12);memcpy(s->aad+s->aad_len,buf,20);memmove(buf,buf+20,*length-20);
    mbedtls_svc_key_id_t key=0;size_t size=0;bool ok=gallery_aes_key(s,&key)&&psa_aead_decrypt(key,PSA_ALG_GCM,iv,12,(uint8_t*)s->aad,s->aad_len+20,(uint8_t*)buf,*length-20,(uint8_t*)buf,*length-20,&size)==PSA_SUCCESS;
    if(key)psa_destroy_key(key);
    mbedtls_platform_zeroize(s->key,32);if(ok){*length=size;buf[size]=0;}return ok;
}
static bool gallery_read_exact(esp_http_client_handle_t h,uint8_t *buf,size_t size){
    size_t off=0;while(off<size){int n=esp_http_client_read(h,(char*)buf+off,size-off);if(n<=0)return false;off+=n;power_activity();}return true;
}
static bool gallery_plain_copy(uint8_t head[16],uint8_t *fb,size_t pixels,size_t *written,const uint8_t *part,size_t size){
    if(size>pixels+16-*written)return false;
    if(*written<16){size_t take=16-*written;if(take>size)take=size;memcpy(head+*written,part,take);*written+=take;part+=take;size-=take;}
    if(size){memcpy(fb+*written-16,part,size);*written+=size;}return true;
}
static bool gallery_crypto_frame(GalleryCrypto *s,esp_http_client_handle_t h,uint8_t head[16],uint8_t *fb,size_t pixels,bool(*active)(unsigned),unsigned generation){
    uint8_t envelope[20],input[512],output[528],tag[16];mbedtls_svc_key_id_t key=0;psa_aead_operation_t op=PSA_AEAD_OPERATION_INIT;
    size_t written=0,used=0;bool ok=false;
    if(!gallery_read_exact(h,envelope,20)||memcmp(envelope,"SIE1",4)||gallery_crypto_length(envelope)!=pixels+16)goto done;
    memcpy(s->aad+s->aad_len,envelope,20);
    if(!gallery_aes_key(s,&key)||psa_aead_decrypt_setup(&op,key,PSA_ALG_GCM)!=PSA_SUCCESS
       ||psa_aead_set_lengths(&op,s->aad_len+20,pixels+16)!=PSA_SUCCESS
       ||psa_aead_set_nonce(&op,envelope+4,12)!=PSA_SUCCESS
       ||psa_aead_update_ad(&op,(uint8_t*)s->aad,s->aad_len+20)!=PSA_SUCCESS)goto done;
    for(size_t remaining=pixels+16;remaining;){
        size_t chunk=remaining>sizeof(input)?sizeof(input):remaining;
        if(!active(generation)||!gallery_read_exact(h,input,chunk)||psa_aead_update(&op,input,chunk,output,sizeof(output),&used)!=PSA_SUCCESS
           ||!gallery_plain_copy(head,fb,pixels,&written,output,used))goto done;
        remaining-=chunk;
    }
    if(!gallery_read_exact(h,tag,16)||psa_aead_verify(&op,output,sizeof(output),&used,tag,16)!=PSA_SUCCESS
       ||!gallery_plain_copy(head,fb,pixels,&written,output,used)||written!=pixels+16||!active(generation))goto done;
    ok=true;
done:psa_aead_abort(&op);if(key)psa_destroy_key(key);mbedtls_platform_zeroize(s->key,32);return ok;
}
