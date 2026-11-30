"""Build MoInk's bounded-memory CJK font asset from bundled Unifont hex source."""
from pathlib import Path
import argparse,gzip,zlib,struct,hashlib
import zopfli.zlib
root=Path(__file__).resolve().parents[1]
def build(source,destination):
    glyphs={}
    for line in gzip.decompress(source.read_bytes()).decode().splitlines():
        cp,data=line.split(':');raw=bytes.fromhex(data)
        if len(raw)==16:raw=b''.join(bytes([b,0]) for b in raw)
        if len(raw)==32:glyphs[int(cp,16)]=raw
    cps=list(range(0x20,0x80))+list(range(0x3000,0x3040))+list(range(0x4e00,0xa000))+list(range(0xff00,0xff60))
    raw=b''.join(glyphs.get(cp,glyphs.get(0x25a1,bytes(32))) for cp in cps)
    banks=[]
    for i in range(0,len(raw),8192):
        original=raw[i:i+8192]
        # Group each glyph's left and right byte columns. Adjacent CJK glyphs
        # share radicals, so this compresses better while keeping an 8 KB bank.
        v=b''.join(original[k:k+32:2]+original[k+1:k+32:2] for k in range(0,len(original),32))
        restored=b''.join(bytes(b for pair in zip(v[k:k+16],v[k+16:k+32]) for b in pair) for k in range(0,len(v),32))
        assert restored==original
        compressed=zopfli.zlib.compress(v,numiterations=10)[2:-4];assert zlib.decompress(compressed,-15)==v
        banks.append((compressed,zlib.crc32(v)))
    offset=24+len(banks)*12;table=b'';payload=b''
    for bank,crc in banks:
        table+=struct.pack('<III',offset,len(bank),crc);payload+=bank;offset+=len(bank)
    header=struct.pack('<4sIIIII',b'MKF3',256,len(cps),len(banks),offset,zlib.crc32(table+payload))
    assert offset<=0x60000
    destination.write_bytes(header+table+payload)
    print(f'{destination}: {offset}/393216 bytes, {len(cps)} glyphs, SHA256 {hashlib.sha256(header+table+payload).hexdigest()}')
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('output',type=Path);p.add_argument('--source',type=Path,default=root/'assets/fonts/unifont-16.0.04.hex.gz');a=p.parse_args();build(a.source,a.output)
