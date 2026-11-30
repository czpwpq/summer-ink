"""Optional PC-only HEIC -> baseline JPEG copies. No NAS service or original edits."""
from pathlib import Path
import argparse,os
from PIL import Image,ImageOps
from pillow_heif import register_heif_opener
register_heif_opener(thumbnails=False)

def convert_one(source,destination,edge=2048,quality=90):
    if destination.exists():return False
    destination.parent.mkdir(parents=True,exist_ok=True)
    with Image.open(source) as opened:
        image=ImageOps.exif_transpose(opened)
        if image.mode=='RGBA':
            rgb=Image.new('RGB',image.size,'white');rgb.paste(image,mask=image.getchannel('A'));image=rgb
        else:image=image.convert('RGB')
        image.thumbnail((edge,edge),Image.Resampling.LANCZOS)
        # Exclusive creation: never overwrite an existing photo or previous copy.
        try:stream=destination.open('xb')
        except FileExistsError:return False
        try:
            with stream:image.save(stream,'JPEG',quality=quality,progressive=False,exif=b'')
        except BaseException:
            destination.unlink(missing_ok=True)
            raise
    return True

def batch(source,destination,edge=2048,quality=90,include_jpeg=False):
    source=source.resolve();destination=destination.resolve()
    if not source.is_dir():raise ValueError('输入路径必须是照片文件夹')
    if source==destination:raise ValueError('请选择不同的输出文件夹，保留原照片')
    extensions={'.heic','.heif'}|({'.jpg','.jpeg'} if include_jpeg else set())
    counts={'converted':0,'existing':0,'failed':0}
    for current,dirs,files in os.walk(source,followlinks=False):
        dirs[:]=[d for d in dirs if (Path(current)/d).resolve()!=destination]
        for name in files:
            p=Path(current)/name
            if p.suffix.lower() not in extensions:continue
            dest=destination/p.relative_to(source).with_suffix('.jpg')
            try:
                changed=convert_one(p,dest,edge,quality)
                counts['converted' if changed else 'existing']+=1
                print(('已转换 ' if changed else '已存在，跳过 ')+str(p.relative_to(source)))
            except Exception as e:counts['failed']+=1;print('转换失败 '+str(p.relative_to(source))+': '+str(e))
    print('完成：'+str(counts));return counts

if __name__=='__main__':
    parser=argparse.ArgumentParser(description='在电脑上生成适合 MoInk 的普通 JPEG 副本，保留子目录与原文件')
    parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    parser.add_argument('--include-jpeg',action='store_true',help='同时规范化 JPG/JPEG，便于处理渐进式 JPEG')
    parser.add_argument('--edge',type=int,default=2048);parser.add_argument('--quality',type=int,default=90)
    a=parser.parse_args()
    if not 128<=a.edge<=8192 or not 30<=a.quality<=95:parser.error('edge 范围 128–8192，quality 范围 30–95')
    try:result=batch(a.source,a.destination,a.edge,a.quality,a.include_jpeg)
    except ValueError as e:parser.error(str(e))
    raise SystemExit(1 if result['failed'] else 0)
