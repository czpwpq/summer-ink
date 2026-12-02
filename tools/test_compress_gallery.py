from pathlib import Path
import sys,tempfile,hashlib,threading
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from compress_gallery import Options,batch,convert,PRESETS
from PIL import Image
with tempfile.TemporaryDirectory() as t:
 root=Path(t);src=root/'原始照片';src.mkdir();(src/'风景').mkdir();out=src/'输出'
 Image.new('RGB',(4000,3000),'#5b7d82').save(src/'风景/同名.jpg',quality=98)
 Image.new('RGBA',(30,40),(255,0,0,0)).save(src/'风景/同名.png')
 Image.new('RGB',(80,40),'red').save(src/'小图.jpg')
 exif=Image.Exif();exif[274]=6;Image.new('RGB',(80,40),'blue').save(src/'旋转.jpg',exif=exif)
 (src/'坏图.jpg').write_bytes(b'bad image')
 before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in src.rglob('*') if p.is_file()}
 r=batch(src,out);assert r['converted']==4 and r['failed']==1 and r['total']==5,r
 for p in out.rglob('*.jpg'):
  with Image.open(p) as im:assert max(im.size)<=1536 and not im.info.get('progressive') and not im.getexif()
 with Image.open(out/'风景/同名.jpg.jpg') as im:assert im.size==(1536,1152)
 with Image.open(out/'风景/同名.png.jpg') as im:assert im.size==(30,40) and min(im.getpixel((15,20)))>=250
 with Image.open(out/'旋转.jpg.jpg') as im:assert im.size==(40,80)
 assert batch(src,out)['skipped']==4
 assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items())
 for preset,size in list(PRESETS.items())[1:]:
  for fit in ['cover','contain']:
   target=root/(str(size)+fit+'.jpg');convert(src/'小图.jpg',target,Options(preset,fit))
   with Image.open(target) as im:assert im.size==size
 try:batch(src,src);raise AssertionError('same directory accepted')
 except ValueError:pass
 stop=threading.Event();stop.set();assert batch(src,root/'stopped',cancel=stop)['cancelled']
 assert r['output_bytes']<r['input_bytes']
 print('PASS: long-edge and all exact-size modes, EXIF rotation, transparency, Unicode folders, collision-safe names, corrupt-file isolation, repeated runs, nested output exclusion, cancellation and original hashes')
