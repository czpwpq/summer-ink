"""Real HTTP regression for per-device owners, uploads, templates and credentials."""
from pathlib import Path
import sys,os,tempfile,threading,json,io,http.cookiejar,urllib.request,urllib.error,hashlib,secrets
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'gallery'))
from server import Gallery,handler,ThreadingHTTPServer
from secure_transport import canonical,proof,response_key
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from PIL import Image

def run():
 with tempfile.TemporaryDirectory() as temp:
  root=Path(temp);os.environ['GALLERY_ADMIN_PASSWORD']='admin-test-password-only';g=Gallery({'roots':[{'path':'shared'}],'photo_calendar':True,'device_auth':True},root)
  one=g.auth.mint('one','AABBCCDDEEFF');two=g.auth.mint('two','112233445566')
  srv=ThreadingHTTPServer(('127.0.0.1',0),handler(g));threading.Thread(target=srv.serve_forever,daemon=True).start();base='http://127.0.0.1:'+str(srv.server_port)
  def client():return urllib.request.build_opener(urllib.request.ProxyHandler({}),urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
  admin,u1,u2,guest=client(),client(),client(),client()
  def req(c,path,data=None,raw=None,headers=None):
   h=headers or {};body=raw
   if data is not None:body=json.dumps(data).encode()
   if body is not None:h=dict(h,**{'X-Requested-With':'SummerInk'})
   with c.open(urllib.request.Request(base+path,data=body,headers=h),timeout=60) as r:return r.read()
  def j(c,path,data=None):return json.loads(req(c,path,data))
  def deny(c,path,data=None,raw=None,codes=(400,401,403)):
   try:req(c,path,data,raw);raise AssertionError('Allowed '+path)
   except urllib.error.HTTPError as e:assert e.code in codes,e.code
  def signed(issued,path):
   token=issued['token'];key=hashlib.sha256(token.encode()).digest();msg=canonical(path,issued['device_id'],secrets.token_hex(16))
   h={'X-Ink-Key':issued['id'],'X-Device-ID':issued['device_id'],'X-Ink-Nonce':msg.decode().split('\n')[-1],'X-Ink-Proof':proof(key,msg)}
   wire=req(guest,path,headers=h);assert wire[:4]==b'SIE1';return AESGCM(response_key(key,msg)).decrypt(wire[4:16],wire[20:],msg+wire[:20])
  try:
   j(admin,'/auth/login',{'password':g.admin})
   j(admin,'/api/devices/rename',{'id':one['id'],'name':'客厅新名称'});assert g.auth.devices()[1]['name']=='客厅新名称'
   for issued in (one,two):j(admin,'/api/devices/user',{'device_id':issued['device_id'],'password':'user-test-password'})
   deny(guest,'/auth/login',{'role':'device','device_id':one['device_id'],'password':one['token']})
   for c,issued in ((u1,one),(u2,two)):j(c,'/auth/login',{'role':'device','device_id':issued['device_id'],'password':'user-test-password'})
   a=j(u1,'/api/catalog');b=j(u2,'/api/catalog');assert a['role']=='device' and a['scope']!=b['scope']
   ca=a['categories'][0]['id'];cb=b['categories'][0]['id'];assert ca==cb
   img=io.BytesIO();Image.new('RGB',(40,60),'blue').save(img,'PNG')
   req(u1,'/api/upload?category='+ca,raw=img.getvalue());assert j(u1,'/api/photos?category='+ca)['total']==1
   assert j(u2,'/api/photos?category='+cb)['total']==1
   req(u2,'/api/upload?category='+cb,raw=img.getvalue())
   assert req(u2,'/image?category='+ca+'&id=1')
   assert req(u2,'/preview?category='+ca+'&id=1')
   assert j(admin,'/api/photos?category='+ca)['total']==2
   assert j(u1,'/api/photos?category='+ca)['total']==2
   # A user-supplied device selector cannot change their authenticated ownership.
   assert j(u1,'/api/catalog?device='+two['device_id'])['scope']==one['device_id']
   for route in ('/api/devices','/api/devices/rename','/api/devices/user','/api/devices/delete','/api/devices/revoke'):
    deny(u1,route,{'id':two['id'],'name':'bad','device_id':two['device_id'],'password':'attacker-password'})
   deny(u1,'/api/devices')
   j(u1,'/api/settings',{'style':'footer','accent':'red'});j(u2,'/api/settings',{'style':'compact','accent':'black'})
   assert g.settings=={'style':'daily','accent':'yellow'}
   assert json.loads(signed(one,'/api/catalog'))['settings']=={'style':'footer','accent':'red'}
   assert json.loads(signed(two,'/api/catalog'))['settings']=={'style':'compact','accent':'black'}
   path='/api/frame?interval=900';frame=signed(one,path);assert len(frame)==106000
   assert frame==g.profile(one['device_id']).frame({'interval':'900'})
   assert frame!=signed(two,path), 'Different device templates produced the same frame'
   assert j(admin,'/api/catalog?device='+one['device_id'])['settings']['style']=='footer'
   legacy=root/'users'/one['device_id']/'photos'/'旧分类';legacy.mkdir(parents=True);Image.new('RGB',(10,10),'red').save(legacy/'old.jpg')
   reloaded=Gallery(g.config,root);assert reloaded.auth.user_exists(one['device_id']);assert reloaded.profile(one['device_id']).settings['style']=='footer';assert len(reloaded.profile(one['device_id']).files(''))==3
   assert len(reloaded.profile(two['device_id']).files(''))==3
   assert (legacy/'old.jpg').exists()
   assert reloaded.profile(one['device_id']).key(legacy) in reloaded.categories()
   j(admin,'/api/devices/user',{'device_id':one['device_id'],'password':'new-user-password'});deny(u1,'/api/photos')
   j(u1,'/auth/login',{'role':'device','device_id':one['device_id'],'password':'new-user-password'});j(admin,'/api/devices/revoke',{'id':one['id']});deny(u1,'/api/photos');deny(u1,'/auth/login',{'role':'device','device_id':one['device_id'],'password':'new-user-password'})
   assert j(u2,'/api/settings')['style']=='compact'
   print('PASS rename retains Token; two-user and admin shared uploads, independent templates; signed encrypted frame routing; restart persistence; no admin escalation; password reset/revoke invalidate sessions')
  finally:srv.shutdown();srv.server_close()
if __name__=='__main__':run()
