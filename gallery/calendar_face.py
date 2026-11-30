"""Crisp photo-calendar composition in the panel's portrait editing space."""
from datetime import datetime, timezone, timedelta
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, ImageOps
ZONE=timezone(timedelta(hours=8))
STYLES={'daily':'大日期页眉','footer':'底部日历栏','compact':'紧凑日期栏'}
def font(size, chinese=False):
    candidates=([str(Path(__file__).parent/'fonts/NotoSansCJK-Regular.ttc'),'/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc','C:/Windows/Fonts/msyh.ttc'] if chinese else [])+['/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf','C:/Windows/Fonts/arial.ttf']
    for p in candidates:
        if Path(p).is_file():return ImageFont.truetype(p,size)
    raise ValueError('请安装字体 fonts-noto-cjk 和 fonts-dejavu-core')
def slot(now,interval):
    local=now.astimezone(ZONE)
    # Anchor to Jan 1, so a 365-photo collection starts at 001 on New Year.
    start=local.replace(month=1,day=1,hour=0,minute=0,second=0,microsecond=0)
    return int((local-start).total_seconds())//interval

def compose(src,size,now,style='daily',accent='yellow',fit='cover'):
    w,h=size;scale=w/552;bar=round((128 if style=='compact' else 184)*scale)
    canvas=Image.new('RGB',size,'white');photo_size=(w,h-bar)
    image=ImageOps.exif_transpose(src).convert('RGB')
    image=(ImageOps.pad(image,photo_size,color='white',method=Image.Resampling.LANCZOS) if fit=='contain' else ImageOps.fit(image,photo_size,method=Image.Resampling.LANCZOS))
    bottom=style=='footer';canvas.paste(image,(0,0 if bottom else bar));y=h-bar if bottom else 0
    d=ImageDraw.Draw(canvas);s=lambda n:round(n*scale);color={'yellow':'#ffe600','red':'#e60000','black':'#000000'}[accent]
    # The date remains black on white for maximum legibility on a four-inch panel.
    date=now.astimezone(ZONE);weekday='星期'+'一二三四五六日'[date.weekday()]
    d.rectangle((s(24),y+s(24),s(30),y+bar-s(24)),fill=color)
    d.text((s(46),y+s(28)),date.strftime('%Y / %m'),font=font(s(25)),fill='black')
    d.text((s(46),y+s(77)),weekday,font=font(s(32),True),fill='black')
    if style!='compact':d.text((s(46),y+s(132)),date.strftime('%B').upper(),font=font(s(16)),fill='black')
    d.text((w-s(27),y+s(10 if style=='compact' else 16)),date.strftime('%d'),font=font(s(96 if style=='compact' else 132)),fill='black',anchor='ra')
    line=y if bottom else y+bar-3;d.rectangle((0,line,w,line+2),fill='black')
    return canvas
