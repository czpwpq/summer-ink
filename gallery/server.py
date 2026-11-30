"""XcInk read-only, dynamic directory gallery. Python 3.10+, Pillow, Node 18+."""
from pathlib import Path
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from urllib.parse import urlsplit, parse_qs
from PIL import Image, ImageOps
import argparse, hashlib, json, random, subprocess, threading, io, os, secrets, hmac, time
from collections import OrderedDict
from datetime import datetime
from calendar_face import compose, slot, ZONE, STYLES
from device_auth import DeviceAuth

ROOT=Path(__file__).resolve().parent
EXT={'.jpg','.jpeg','.png','.webp','.bmp','.tif','.tiff'}
Image.MAX_IMAGE_PIXELS=50_000_000
class Gallery:
    def __init__(self, config, base=ROOT):
        self.roots=[((base/Path(r['path']).expanduser()).resolve(),r.get('name','照片')) for r in config['roots']]
        self.index_lock=threading.Lock();self.index_cache=OrderedDict();self.thumbnail_cache=OrderedDict();self.thumbnail_bytes=0;self.render_lock=threading.Lock();self.cache={};self.base=Path(base);self.config=config;self.state_path=self.base/'calendar-settings.json';self.settings={'style':'daily','accent':'yellow'}
        if self.state_path.exists():self.settings.update(json.loads(self.state_path.read_text(encoding='utf8')))
        self.calendar=config.get('photo_calendar',False);self.token=os.environ.get('GALLERY_READ_TOKEN','');self.admin=os.environ.get('GALLERY_ADMIN_PASSWORD','');self.device_auth=config.get('device_auth',False);self.auth=None
        if self.device_auth:
            if len(self.admin)<16 or self.admin.startswith('REPLACE_'):raise ValueError('请设置自己生成的至少16字符管理密码')
            self.token='';self.auth=DeviceAuth(self.base/'auth.sqlite3',self.admin)
        if self.calendar:
            for folder,_ in self.roots:
                folder.mkdir(parents=True,exist_ok=True)
                for name in ['风景','动物','食物','人物','动漫','游戏','科技','儿童','AI','成人']:(folder/name).mkdir(exist_ok=True)
    def categories(self):
        result={}
        for folder,name in self.roots:
            if not folder.is_dir():continue
            result[self.key(folder)]=(folder,name)
            for p in sorted(folder.iterdir()):
                if p.is_dir() and not p.is_symlink() and p.resolve().is_relative_to(folder):result[self.key(p)]=(p,p.name)
        return result
    def key(self,p):return hashlib.sha256(str(p).encode()).hexdigest()[:16]
    def invalidate_index(self):
        with self.index_lock:self.index_cache.clear()
    def files(self,category):
        selection=','.join(sorted(set(category.split(',')))) if category else ''
        with self.index_lock:
            now=time.monotonic();cached=self.index_cache.get(selection)
            if cached and now-cached[0]<30:
                self.index_cache.move_to_end(selection);return cached[1]
            files=tuple(self.scan_files(selection));self.index_cache[selection]=(now,files)
            self.index_cache.move_to_end(selection)
            while len(self.index_cache)>16 or (len(self.index_cache)>1 and sum(len(v[1]) for v in self.index_cache.values())>200000):self.index_cache.popitem(last=False)
            return files
    def checked_path(self,path):
        resolved=path.resolve()
        if not any(resolved.is_relative_to(root) for root,_ in self.roots) or not resolved.is_file():raise ValueError('图片不存在')
        return resolved
    def thumbnail(self,path):
        path=self.checked_path(path);stat=path.stat();key=(str(path),stat.st_mtime_ns,stat.st_size)
        # Serialize decoding with frame rendering; a browser cannot launch dozens
        # of full-resolution decodes alongside the device's renderer.
        with self.render_lock:
            if key in self.thumbnail_cache:
                self.thumbnail_cache.move_to_end(key);return self.thumbnail_cache[key]
            with Image.open(path) as src:
                src.draft('RGB',(320,320));src.thumbnail((320,320))
                im=ImageOps.exif_transpose(src).convert('RGB');buf=io.BytesIO();im.save(buf,'JPEG',quality=75);body=buf.getvalue()
            self.thumbnail_cache[key]=body;self.thumbnail_bytes+=len(body)
            while len(self.thumbnail_cache)>128 or self.thumbnail_bytes>8*1024*1024:
                _,removed=self.thumbnail_cache.popitem(last=False);self.thumbnail_bytes-=len(removed)
            return body
    def scan_files(self,category):
        cats=self.categories()
        if not cats:return []
        selected=sorted(set(category.split(','))) if category else [self.key(p) for p,_ in self.roots if p.is_dir()]
        if len(selected)>16 or any(k not in cats for k in selected):raise ValueError('分类不存在或超过16个，请重新加载分类')
        out={}
        for key in selected:
            folder=cats[key][0]
            for p in folder.rglob('*'):
                if p.suffix.lower() in EXT and p.is_file():
                    resolved=p.resolve()
                    if resolved.is_relative_to(folder):out[resolved]=resolved
                    if len(out)>=65535:break
            if len(out)>=65535:break
        return sorted(out.values())
    def frame(self,q):
        w,h=int(q.get('w','768')),int(q.get('h','552'))
        if (w,h) not in [(768,552),(800,600)]:raise ValueError('不支持的屏幕尺寸')
        files=self.files(q.get('category',''))
        if not files:raise ValueError('目录内没有支持的图片')
        after=int(q.get('after','0') or '0',16)
        now=datetime.now(ZONE);interval=int(q.get('interval','86400'))
        if self.calendar and interval not in (3600,14400,43200,86400):raise ValueError('请选择1/4/12/24小时间隔')
        if self.calendar:index=slot(now,interval)%len(files)
        elif q.get('order')=='sequential':index=after%len(files)
        else:
            choices=[i for i in range(len(files)) if i+1!=after];index=random.choice(choices or [0])
        p=self.checked_path(files[index]);stat=p.stat();key=(str(p),stat.st_mtime_ns,stat.st_size,w,h,q.get('fit','cover'),now.date().isoformat() if self.calendar else '',self.settings['style'],self.settings['accent'])
        with self.render_lock:
            if key not in self.cache:
                with Image.open(p) as src:
                    image=ImageOps.exif_transpose(src).convert('RGB')
                    if self.calendar:image=compose(image,(h,w),now,self.settings['style'],self.settings['accent'],q.get('fit','cover'))
                    elif q.get('fit')=='contain':image=ImageOps.pad(image,(h,w),method=Image.Resampling.LANCZOS,color='white')
                    else:image=ImageOps.fit(image,(h,w),method=Image.Resampling.LANCZOS)
                    rgb=image.tobytes()
                frame=subprocess.run(['node',str(ROOT/'render.js'),str(w),str(h),'1'],input=rgb,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=60,check=True).stdout
                if len(frame)!=16+w*h//4 or frame[:2]!=b'\xa5\x5a':raise ValueError('渲染器返回无效图片帧')
                if len(self.cache)>=4:self.cache.pop(next(iter(self.cache)))
                self.cache[key]=frame
            frame=bytearray(self.cache[key]);frame[14:16]=(index+1).to_bytes(2,'big');return frame

def handler(gallery):
    class Handler(BaseHTTPRequestHandler):
        def send(self,body,kind='application/json; charset=utf-8',status=200):
            self.send_response(status);self.send_header('Content-Type',kind);
            for k,v in getattr(self,'extra_headers',{}).items():self.send_header(k,v)
            self.extra_headers={}
            self.send_header('Content-Length',str(len(body)));self.send_header('Cache-Control','no-store');self.send_header('Referrer-Policy','no-referrer');self.send_header('X-Content-Type-Options','nosniff');self.end_headers();self.wfile.write(body)
        def log_message(self,fmt,*args):pass # Do not log private access URLs.
        def route(self,path):
            if not gallery.token:return path
            prefix='/s/'+gallery.token
            return path[len(prefix):] or '/' if path==prefix or path.startswith(prefix+'/') else None
        def is_admin(self):return bool(gallery.auth and gallery.auth.session(self.headers.get('Cookie','')))
        def auth_post(self,route):
            if self.headers.get('X-Requested-With')!='SummerInk':return False
            origin=self.headers.get('Origin')
            if origin and urlsplit(origin).netloc!=self.headers.get('Host'):return False
            return True
        def do_POST(self):
            self.connection.settimeout(30)
            u=urlsplit(self.path);route=self.route(u.path)
            if route is None:return self.send(b'Not found','text/plain',404)
            if gallery.device_auth:
                if not self.auth_post(route):return self.send(b'Forbidden','text/plain',403)
                if route!='/auth/login' and not self.is_admin():return self.send(b'Unauthorized','text/plain',401)
            elif not gallery.admin or not hmac.compare_digest(self.headers.get('X-Admin-Key',''),gallery.admin):return self.send(b'Unauthorized','text/plain',401)
            try:
                n=int(self.headers.get('Content-Length','0'))
                if n<=0 or n>20*1024*1024:return self.send(b'Upload limit 20 MiB','text/plain',413)
                body=self.rfile.read(n)
                if len(body)!=n:raise ValueError('Incomplete body')
                if route=='/auth/login' and gallery.device_auth:
                    j=json.loads(body);session=gallery.auth.login(j.get('password'),self.client_address[0])
                    if not session:return self.send(b'Unauthorized or rate limited','text/plain',401)
                    secure='; Secure' if self.headers.get('X-Forwarded-Proto')=='https' else ''
                    self.extra_headers={'Set-Cookie':'summer_session='+session+'; Path=/; HttpOnly; SameSite=Strict; Max-Age=43200'+secure}
                elif route=='/auth/logout' and gallery.device_auth:
                    gallery.auth.logout(self.headers.get('Cookie',''));self.extra_headers={'Set-Cookie':'summer_session=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0'}
                elif route=='/api/devices' and gallery.device_auth:
                    j=json.loads(body);issued=gallery.auth.mint(j.get('name'),j.get('device_id',''),j.get('days',0));return self.send(json.dumps(issued).encode())
                elif route=='/api/devices/revoke' and gallery.device_auth:
                    j=json.loads(body)
                    if not gallery.auth.revoke(j.get('id','')):raise ValueError('Unknown device')
                elif route=='/api/settings':
                    j=json.loads(body);style=j.get('style');accent=j.get('accent')
                    if style not in STYLES or accent not in ('yellow','red','black'):raise ValueError('Invalid theme')
                    with gallery.render_lock:
                        settings={'style':style,'accent':accent};tmp=gallery.state_path.with_suffix('.tmp');tmp.write_text(json.dumps(settings),encoding='utf8');os.replace(tmp,gallery.state_path);gallery.settings=settings;gallery.cache.clear()
                elif route=='/api/upload':
                    q=parse_qs(u.query);category=q.get('category',[''])[0];cats=gallery.categories()
                    if category not in cats:raise ValueError('Invalid category')
                    folder=cats[category][0]
                    with Image.open(io.BytesIO(body)) as im:
                        im.load();image=ImageOps.exif_transpose(im).convert('RGB')
                        name='upload-'+secrets.token_hex(10)+'.jpg';tmp=folder/(name+'.tmp');image.save(tmp,'JPEG',quality=95);os.replace(tmp,folder/name);gallery.invalidate_index()
                else:return self.send(b'Not found','text/plain',404)
                return self.send(b'{"ok":true}')
            except (ValueError,OSError,Image.DecompressionBombError):return self.send(b'{"error":"Invalid image or settings"}',status=400)
        def do_GET(self):
            u=urlsplit(self.path);q={k:v[0] for k,v in parse_qs(u.query).items()}
            route=self.route(u.path)
            if route is None:return self.send(b'Not found','text/plain',404)
            try:
                if gallery.device_auth:
                    admin=self.is_admin()
                    if route=='/' and not admin:return self.send((ROOT/'login.html').read_bytes(),'text/html; charset=utf-8')
                    if not admin and (route not in ('/api/catalog','/api/frame') or not gallery.auth.authorize(self.headers.get('Authorization',''),self.headers.get('X-Device-ID',''))):return self.send(b'Unauthorized','text/plain',401)
                    if route=='/api/devices':return self.send(json.dumps({'devices':gallery.auth.devices()}).encode())
                if route=='/':return self.send((ROOT/'index.html').read_bytes(),'text/html; charset=utf-8')
                if route=='/api/catalog':
                    gallery.invalidate_index()
                    cats=[{'id':key,'name':v[1],'is_root':any(v[0]==p for p,_ in gallery.roots),'count':len(gallery.files(key))} for key,v in gallery.categories().items()]
                    return self.send(json.dumps({'version':3,'multi_category':True,'title':'夏日照片日历','calendar':gallery.calendar,'device_auth':gallery.device_auth,'settings':gallery.settings,'categories':cats},ensure_ascii=False).encode())
                if route=='/api/photos':
                    offset=max(0,int(q.get('offset','0')));limit=min(96,max(1,int(q.get('limit','48'))));files=gallery.files(q.get('category',''));total=len(files)
                    if total:offset=min(offset,((total-1)//limit)*limit)
                    else:offset=0
                    photos=[{'id':offset+i+1,'name':p.name} for i,p in enumerate(files[offset:offset+limit])]
                    return self.send(json.dumps({'photos':photos,'total':total,'offset':offset,'limit':limit},ensure_ascii=False).encode())
                if route=='/api/frame':return self.send(gallery.frame(q),'application/octet-stream')
                if route=='/api/settings':return self.send(json.dumps(gallery.settings).encode())
                if route=='/preview':
                    files=gallery.files(q.get('category',''));i=max(0,int(q.get('id','1'))-1)
                    if i>=len(files):raise ValueError('图片不存在')
                    with gallery.render_lock,Image.open(gallery.checked_path(files[i])) as src:
                        im=compose(src,(552,768),datetime.now(ZONE),q.get('style',gallery.settings['style']),q.get('accent',gallery.settings['accent']));b=io.BytesIO();im.save(b,'PNG')
                    return self.send(b.getvalue(),'image/png')
                if route=='/image':
                    files=gallery.files(q.get('category',''));i=int(q.get('id','0'))-1
                    if i<0 or i>=len(files):raise ValueError('图片不存在')
                    return self.send(gallery.thumbnail(files[i]),'image/jpeg')
                return self.send(b'Not found','text/plain',404)
            except (ValueError,OSError,subprocess.SubprocessError,Image.DecompressionBombError,KeyError) as e:
                # Keep filesystem paths and renderer internals out of public responses.
                print(type(e).__name__,str(e),flush=True);return self.send(json.dumps({'error':'图库读取失败：请检查分类、图片格式与服务端日志'},ensure_ascii=False).encode(),status=400)
    return Handler

if __name__=='__main__':
    a=argparse.ArgumentParser();a.add_argument('--config',type=Path,default=ROOT/'config.json');a.add_argument('--host',default='127.0.0.1');a.add_argument('--port',type=int,default=8844);args=a.parse_args()
    g=Gallery(json.loads(args.config.read_text(encoding='utf-8-sig')),args.config.resolve().parent)
    if g.calendar and not g.device_auth and (len(g.token)<24 or len(g.admin)<16):raise SystemExit('请设置 GALLERY_READ_TOKEN（至少24字符）和 GALLERY_ADMIN_PASSWORD（至少16字符）')
    print(f'XcInk gallery http://{args.host}:{args.port} (read-only directories)',flush=True)
    ThreadingHTTPServer((args.host,args.port),handler(g)).serve_forever()
