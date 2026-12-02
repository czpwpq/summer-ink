"""Real HTTP/SQLite/AES-GCM tests; uses temporary credentials and photos only."""
from pathlib import Path
import hashlib, http.cookiejar, json, os, secrets, sys, tempfile, threading
import urllib.request, urllib.error
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'gallery'))
from server import Gallery, handler, ThreadingHTTPServer
from secure_transport import canonical, proof, response_key
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.exceptions import InvalidTag
from PIL import Image

def run():
    with tempfile.TemporaryDirectory() as t:
        root=Path(t);(root/'photos').mkdir();Image.new('RGB',(16,20),'yellow').save(root/'photos/a.jpg')
        os.environ['GALLERY_ADMIN_PASSWORD']='test-only-secure-admin-password'
        g=Gallery({'roots':[{'path':'photos'}],'photo_calendar':True,'device_auth':True},root)
        issued=g.auth.mint('test board','AABBCCDDEEFF');token=issued['token'];psk=hashlib.sha256(token.encode()).digest()
        srv=ThreadingHTTPServer(('127.0.0.1',0),handler(g));threading.Thread(target=srv.serve_forever,daemon=True).start()
        base='http://127.0.0.1:'+str(srv.server_port)
        guest=urllib.request.build_opener(urllib.request.ProxyHandler({}))
        admin=urllib.request.build_opener(urllib.request.ProxyHandler({}),urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()))
        def call(path,headers=None,data=None,client=guest):
            with client.open(urllib.request.Request(base+path,headers=headers or {},data=data),timeout=30) as r:return r.read()
        def denied(path,headers=None,data=None,client=guest):
            try:call(path,headers,data,client);raise AssertionError('Access allowed: '+path)
            except urllib.error.HTTPError as e:assert e.code==(403 if data and not headers else 401),e.code
        def signed(target,nonce=None):
            msg=canonical(target,'AABBCCDDEEFF',nonce or secrets.token_hex(16))
            return {'X-Ink-Key':issued['id'],'X-Device-ID':'AABBCCDDEEFF','X-Ink-Nonce':msg.decode().split('\n')[-1],'X-Ink-Proof':proof(psk,msg)},msg
        def decode(wire,msg):
            assert wire[:4]==b'SIE1' and int.from_bytes(wire[16:20],'big')==len(wire)-36
            return AESGCM(response_key(psk,msg)).decrypt(wire[4:16],wire[20:],msg+wire[:20])
        try:
            denied('/api/catalog');denied('/api/frame')
            denied('/api/catalog',{'Authorization':'Bearer '+token,'X-Device-ID':'AABBCCDDEEFF'})
            headers,msg=signed('/api/catalog');wire=call('/api/catalog',headers);catalog=json.loads(decode(wire,msg));assert catalog['encrypted_transport']=='SIE1'
            assert token.encode() not in str(headers).encode() and b'categories' not in wire
            # Reusing a signed read is safe: response IVs are always fresh.
            again=call('/api/catalog',headers);assert wire[4:16]!=again[4:16];assert decode(again,msg)==decode(wire,msg)
            for changed in (wire[:-1]+bytes([wire[-1]^1]),wire[:25]+bytes([wire[25]^1])+wire[26:]):
                try:decode(changed,msg);raise AssertionError('Tampering accepted')
                except InvalidTag:pass
            _,other=signed('/api/catalog')
            for key,message in [(response_key(psk,other),other),(bytes(32),msg)]:
                try:AESGCM(key).decrypt(wire[4:16],wire[20:],message+wire[:20]);raise AssertionError('Wrong key/nonce accepted')
                except InvalidTag:pass
            denied('/api/catalog',dict(headers,**{'X-Device-ID':'112233445566'}));denied('/api/catalog?changed=1',headers)
            denied('/api/photos',headers);denied('/api/devices',headers);denied('/image?id=1',headers)
            # Render actual device payload and exercise all new server intervals.
            for interval in (900,1800,3600):
                target=f'/api/frame?w=768&h=552&interval={interval}'
                h,m=signed(target);frame=decode(call(target,h),m);assert len(frame)==106000 and frame[:2]==b'\xa5\x5a'
            call('/auth/login',{'X-Requested-With':'SummerInk'},json.dumps({'password':g.admin}).encode(),admin)
            # CSRF guard, deletion of live and revoked records, immediate invalidation.
            denied('/api/devices/delete',data=json.dumps({'id':issued['id']}).encode())
            assert issued['id'] in [r['id'] for r in json.loads(call('/api/devices',client=admin))['devices']]
            call('/api/devices/delete',{'X-Requested-With':'SummerInk'},json.dumps({'id':issued['id']}).encode(),admin)
            denied('/api/catalog',headers);assert not g.auth.delete(issued['id'])
            old=g.auth.mint('revoked','AABBCCDDEEFF');assert g.auth.revoke(old['id']) and g.auth.delete(old['id'])
            assert not g.auth.devices()
            print('PASS signed requests, encrypted catalog/real frames, fresh IVs, tamper/key/nonce/identity/path/scope checks, 15/30/60-minute slots, admin-only deletion and immediate invalidation')
        finally:srv.shutdown();srv.server_close()

if __name__=='__main__':run()
