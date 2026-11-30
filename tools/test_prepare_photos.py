from pathlib import Path
import tempfile,hashlib
from PIL import Image
from prepare_photos import batch
with tempfile.TemporaryDirectory() as folder:
    d=Path(folder);source=d/'source';source.mkdir();(source/'album').mkdir()
    p=source/'album/test.heic';Image.new('RGB',(400,300),'red').save(p,format='HEIF',quality=90)
    original=hashlib.sha256(p.read_bytes()).hexdigest();out=source/'copies'
    result=batch(source,out,128);assert result=={'converted':1,'existing':0,'failed':0}
    target=out/'album/test.jpg';saved=target.read_bytes()
    with Image.open(target) as image:assert image.size==(128,96) and not image.info.get('progressive') and image.getpixel((64,48))[0]>200
    assert batch(source,out,128)=={'converted':0,'existing':1,'failed':0}
    assert target.read_bytes()==saved and hashlib.sha256(p.read_bytes()).hexdigest()==original
    Image.new('RGB',(256,128),'blue').save(source/'progressive.jpg',progressive=True)
    assert batch(source,out,128,include_jpeg=True)['converted']==1
    with Image.open(out/'progressive.jpg') as image:assert not image.info.get('progressive')
    try:batch(source,source)
    except ValueError:pass
    else:raise AssertionError('same output directory must be rejected')
print('PASS: real HEIC decode, baseline JPEG copy, resize, recursive folders, original unchanged, no overwrite, nested output excluded, progressive JPEG conversion')
