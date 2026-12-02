"""Python AES-GCM -> actual cloud.c streaming decrypt using native PSA crypto."""
from pathlib import Path
import binascii, hashlib, importlib.util, json, subprocess, sys, tempfile
from psa_host_support import options
root=Path(__file__).resolve().parents[1];sys.path.insert(0,str(root/'gallery'))
from secure_transport import canonical, proof, response_key, seal
spec=importlib.util.spec_from_file_location('cloud_test',root/'tools/test_cloud_host.py');m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)
token='xci_0123456789abcdef.'+'A'*43;psk=hashlib.sha256(token.encode()).digest();nonce=bytes(range(16)).hex();hardware='AABBCCDDEEFF'
target='/api/frame?category=&w=768&h=552&order=random&fit=cover&after=&interval=900'
message=canonical(target,hardware,nonce);pixels=bytes([0x55])*105984;crc=binascii.crc_hqx(pixels,0xffff)
frame=bytes([0xa5,0x5a,1,1,3,0,2,0x28,0,1,0x9e,0,crc>>8,crc&255,0,1])+pixels
wire=seal(response_key(psk,message),message,frame)
catmsg=canonical('/api/catalog',hardware,nonce);cat=json.dumps({'calendar':True,'categories':[{'id':'1','name':'风景'}]}).encode();catalog=seal(response_key(psk,catmsg),catmsg,cat)
header=m.header.replace('static char graph_url[1024],large_json[5000];','static unsigned char test_frame[120100];static int binary_size,fragment=1024;static bool binary_response;static char proof_header[65];static char graph_url[1024],large_json[5000];')
header=header.replace(' if(large_response){',' if(binary_response){h->response=(char*)test_frame;return binary_size;}\n if(large_response){')
header=header.replace('int left=strlen(h->response)-h->off;','int left=(binary_response?binary_size:(int)strlen(h->response))-h->off;if(n>fragment)n=fragment;')
header=header.replace('if(!strcmp(k,"Authorization"))','if(!strcmp(k,"X-Ink-Proof"))strlcpy(proof_header,v,sizeof(proof_header));if(!strcmp(k,"Authorization"))')
main=r'''
#include <assert.h>
#undef assert
#define assert(x) do {if(!(x)){fprintf(stderr,"CHECK FAILED %d: %s\n",__LINE__,#x);exit(1);}} while(0)
static void load(const char *name){FILE *f=fopen(name,"rb");assert(f);binary_size=fread(test_frame,1,sizeof(test_frame),f);fclose(f);}
int main(void){cloud_start();strcpy(gallery.url,"http://test");strcpy(gallery_token,TOKEN);gallery.interval=900;binary_response=true;load("frame.bin");
 uint8_t *fb=malloc(105984);unsigned g=generation;
 for(int n=1;n<=1024;n*=4){fragment=n;gallery_last[0]=0;assert(gallery_draw(fb,&g)==0);assert(!strcmp(gallery_last,"0001"));assert(!strcmp(proof_header,PROOF));for(int i=0;i<105984;i++)assert(fb[i]==0x55);}
 gallery_last[0]=0;test_frame[binary_size-1]^=1;assert(gallery_draw(fb,&g)!=0);test_frame[binary_size-1]^=1;
 test_frame[30]^=1;assert(gallery_draw(fb,&g)!=0);test_frame[30]^=1;
 binary_size--;assert(gallery_draw(fb,&g)!=0);binary_size++;
 gallery_token[63]='B';assert(gallery_draw(fb,&g)!=0);gallery_token[63]='A';
 unsigned stale=g-1;assert(gallery_draw(fb,&stale)!=0);free(fb);
 load("catalog.bin");int status=0;cJSON *j=https_json_once("http://test/api/catalog",&status);assert(j&&status==200&&cJSON_IsTrue(cJSON_GetObjectItem(j,"calendar")));cJSON_Delete(j);
 test_frame[binary_size-1]^=1;j=https_json_once("http://test/api/catalog",&status);assert(!j&&status==0);
 httpd_req_t r={.method=HTTP_POST,.body="{\"action\":\"configure\",\"url\":\"https://migrated.test:13004\",\"enabled\":false,\"interval\":900}"};r.content_len=strlen(r.body);assert(gallery_api(&r)==0&&!strcmp(gallery_token,TOKEN));
 puts("PASS actual C/PSA interoperates with Python AES-GCM: signed proof, 106KB streaming, 1-1024 byte fragments, JSON, tamper/key/truncation/cancellation rejection, Token-preserving URL migration");return 0;}
'''.replace('TOKEN',json.dumps(token)).replace('PROOF',json.dumps(proof(psk,message)))
with tempfile.TemporaryDirectory() as t:
    d=Path(t);inc,libs=options(d);(d/'frame.bin').write_bytes(wire);(d/'catalog.bin').write_bytes(catalog)
    source=(root/'src/cloud.c').read_text('utf8');source=source[source.index('typedef struct {uint32_t version;'):]
    (d/'test.c').write_text(header+'\n'+source+'\n'+main,'utf8')
    subprocess.run([sys.argv[1],'cc','-std=c11','-O1','-fno-sanitize=all',*inc,'-I'+str(root/'src'),'-I'+str(root/'components/cjson'),str(d/'test.c'),str(root/'components/cjson/cJSON.c'),*libs,'-o',str(d/'test.exe')],check=True)
    subprocess.run([str(d/'test.exe')],cwd=d,check=True)
