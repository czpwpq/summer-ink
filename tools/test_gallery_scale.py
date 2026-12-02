"""Exercise actual gallery pagination/decoding against 5,000 files."""
from pathlib import Path
import sys,tempfile,threading,urllib.request,urllib.error,json,io,os,http.cookiejar,time
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'gallery'))
from server import Gallery,handler,ThreadingHTTPServer
from PIL import Image
with tempfile.TemporaryDirectory() as t:
 root=Path(t);folder=root/'photos';folder.mkdir();buf=io.BytesIO();Image.new('RGB',(8,12),'white').save(buf,'JPEG')
 for i in range(5000):(folder/f'{i:05}.jpg').write_bytes(buf.getvalue())
 Image.new('RGB',(4000,3000),'red').save(folder/'00000.jpg')
 os.environ['GALLERY_ADMIN_PASSWORD']='scale-test-admin-password-123'
 g=Gallery({'roots':[{'path':'photos','name':'全部'}],'device_auth':True},root);scan=g.scan_files;scans=[0]
 def counted(category):scans[0]+=1;return scan(category)
 g.scan_files=counted
 srv=ThreadingHTTPServer(('127.0.0.1',0),handler(g));threading.Thread(target=srv.serve_forever,daemon=True).start();url='http://127.0.0.1:'+str(srv.server_port)
 jar=http.cookiejar.CookieJar();admin=urllib.request.build_opener(urllib.request.ProxyHandler({}),urllib.request.HTTPCookieProcessor(jar));guest=urllib.request.build_opener(urllib.request.ProxyHandler({}))
 def call(path,client=admin,**kw):
  with client.open(urllib.request.Request(url+path,**kw),timeout=12) as r:return r.read()
 def get(path):return json.loads(call(path))
 try:
  call('/auth/login',data=json.dumps({'password':g.admin}).encode(),headers={'X-Requested-With':'SummerInk'})
  first=get('/api/photos');assert len(first['photos'])==48 and first['total']==5000 and first['photos'][0]['id']==1
  second=get('/api/photos?offset=48');assert len(second['photos'])==48 and second['photos'][0]['id']==49
  tail=get('/api/photos?offset=4992');assert len(tail['photos'])==8 and tail['photos'][-1]['id']==5000
  assert get('/api/photos?offset=999999')['offset']==4992
  assert len(get('/api/photos?limit=99999')['photos'])==96
  assert get('/api/photos?limit=-1&offset=-9')['limit']==1
  before=scans[0];a=call('/image?id=1');b=call('/image?id=1');assert a==b and len(g.thumbnail_cache)==1
  with Image.open(io.BytesIO(a)) as im:assert max(im.size)<=320
  assert scans[0]==before==1,scans
  Image.new('RGB',(20,20),'blue').save(folder/'00000.jpg');assert call('/image?id=1')!=a
  # Explicit refresh discovers additions; ordinary thumbnail requests reuse the index.
  (folder/'50000.jpg').write_bytes(buf.getvalue());assert get('/api/photos')['total']==5000
  get('/api/catalog');assert get('/api/photos')['total']==5001
  g.invalidate_index();assert len(g.files(''))==5001
  try:call('/image?id=1',guest);raise AssertionError('Unauthenticated thumbnail was exposed')
  except urllib.error.HTTPError as e:assert e.code==401
  issued=g.auth.mint('test','AABBCCDDEEFF',0)
  try:call('/api/photos',guest,headers={'Authorization':'Bearer '+issued['token'],'X-Device-ID':'AABBCCDDEEFF'});raise AssertionError('Device gained manager-only scope')
  except urllib.error.HTTPError as e:assert e.code==401
  print('PASS 5,000-file pagination, last-page IDs, limit cap, single scan reuse, 320px thumbnail cache/invalidation, additions and private auth scopes')
 finally:srv.shutdown();srv.server_close()
