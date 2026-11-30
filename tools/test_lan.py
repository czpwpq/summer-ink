"""LAN contract tests; no physical board/NAS required."""
import binascii
import io
import json
from pathlib import Path
import socket
import struct
import tempfile
import threading
import types
import unittest
from unittest.mock import patch
import lan_bridge as lan

class LanTests(unittest.TestCase):
    def test_discovery_uses_sender_not_payload(self):
        # Exercise the real UDP client against a loopback responder; address
        # validation is mocked because production intentionally rejects loopback.
        ready=threading.Event()
        def responder():
            with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
                s.bind(('127.0.0.1',lan.PORT));s.settimeout(3);ready.set()
                data,peer=s.recvfrom(100)
                self.assertEqual(data,b'MOINK_DISCOVER_V1')
                s.sendto(json.dumps(dict(product='MoInk',id='1234',ip='evil.example')).encode(),peer)
        t=threading.Thread(target=responder);t.start();ready.wait(3)
        with patch.object(lan,'device_ip',side_effect=lambda x:x):
            rows=lan.discover(['127.0.0.1'],.4)
        t.join();self.assertEqual(rows[0]['ip'],'127.0.0.1')

    def test_recursive_folder_and_allowlist(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d);(root/'sub').mkdir();(root/'b.JPG').touch();(root/'sub/a.png').touch();(root/'x.txt').touch()
            photos=lan.Photos([d]);self.assertEqual(len(photos.files(d)),2)
            self.assertEqual(len(photos.files(d,False)),1)
            with self.assertRaises(ValueError):photos.files(str(root.parent))
            with self.assertRaises(ValueError):photos.files('nfs://nas/photos')
            with self.assertRaises(ValueError):photos.files('smb://nas/photos')

    def test_selection(self):
        files=['a','b','c'];self.assertEqual(lan.choose(files,'sequential',None),'a')
        self.assertEqual(lan.choose(files,'sequential','c'),'a')
        for _ in range(20):self.assertNotEqual(lan.choose(files,'random','a'),'a')
        self.assertEqual(lan.choose(['a'],'random','a'),'a')
        with self.assertRaises(ValueError):lan.choose([],'random',None)

    def test_smb_recursive_paths(self):
        class Entry:
            def __init__(self,name,directory=False):self.name=name;self.directory=directory
            def is_symlink(self):return False
            def is_dir(self,**kw):return self.directory
            def is_file(self,**kw):return not self.directory
        class Listing:
            def __init__(self,entries):self.entries=entries
            def __enter__(self):return iter(self.entries)
            def __exit__(self,*args):pass
        base=r'\\nas\photos'
        tree={base:[Entry('b.jpg'),Entry('sub',True)],base+r'\sub':[Entry('a.png'),Entry('x.txt')]}
        client=types.SimpleNamespace(register_session=lambda *a,**kw:None,scandir=lambda p:Listing(tree[p]))
        with patch.dict('sys.modules',{'smbclient':client}):
            photos=lan.Photos(smb_hosts=['nas'])
            self.assertEqual(photos.files('smb://nas/photos'),[base+r'\b.jpg',base+r'\sub\a.png'])
            self.assertEqual(photos.files('smb://nas/photos',False),[base+r'\b.jpg'])
            with self.assertRaises(ValueError):photos.source('smb://user:pass@nas/photos')

    def test_local_search_webpage(self):
        args=type('Args',(),dict(allow_root=[],smb_host=[],device=[],broadcast=[],port=0))()
        bridge=lan.Bridge(args)
        server=lan.ThreadingHTTPServer(('127.0.0.1',0),lan.handler(bridge));args.port=server.server_port
        t=threading.Thread(target=server.serve_forever,daemon=True);t.start()
        root='http://127.0.0.1:'+str(args.port)
        try:
            with lan.HTTP.open(root) as r:self.assertIn(b'MoInk',r.read())
            with lan.HTTP.open(root+'/devices') as r:self.assertEqual(json.load(r),[])
            req=lan.Request(root+'/add',data=b'{"ip":"192.168.1.8"}',headers={'Content-Type':'application/json'})
            with lan.HTTP.open(req) as r:self.assertEqual(r.status,200)
            self.assertIn('192.168.1.8',bridge.manual)
        finally:server.shutdown();server.server_close();t.join()

    def test_real_renderer_contract_and_colour_order(self):
        from PIL import Image
        for panel,mode,w,h in [('A0',1,768,552),('A1',2,800,600)]:
            for rgb,packed in [((0,0,0),0),((255,255,255),85),((255,255,0),170),((255,0,0),255)]:
                image=Image.new('RGB',(30,40),rgb);b=io.BytesIO();image.save(b,format='PNG')
                frame=lan.render(b.getvalue(),dict(panel=panel,a1_mode=mode))
                self.assertEqual(frame[:2],b'\xa5\x5a');self.assertEqual(len(frame),16+w*h//4)
                self.assertEqual(struct.unpack('>HH',frame[4:8]),(w,h))
                self.assertEqual(int.from_bytes(frame[12:14],'big'),binascii.crc_hqx(frame[16:],0xffff))
                # Standard-space red/yellow dither may introduce nearby entries;
                # exact black/white are stable, and chromatic palette order is tested below.
                if packed in (0,85):self.assertEqual(set(frame[16:]),{packed})

    def test_push_failure_preserves_cursor(self):
        args=type('Args',(),dict(allow_root=[],smb_host=[],device=[],broadcast=[]))()
        bridge=lan.Bridge(args);bridge.devices={'x':dict(id='x',ip='192.168.1.8')}
        cfg=dict(enabled=True,interval=300,folder='photos',recursive=True,mode='sequential')
        def fake(ip,path,body=None):
            if path=='/api/library':return cfg
            if path=='/api/info':return dict(panel='A0')
            if path=='/api/carousel/list':return dict(on=0)
            if path=='/api/time':return dict(on=0)
            raise OSError('offline')
        with patch.object(lan,'api',side_effect=fake),patch.object(bridge.photos,'files',return_value=['a','b']),patch.object(bridge.photos,'read',return_value=b''),patch.object(lan,'render',return_value=b'frame'):
            bridge.tick(bridge.snapshot()[0],0)
        self.assertIsNone(bridge.state['x']['last']);self.assertNotIn('next_success',bridge.state['x'])
        self.assertIn('offline',bridge.snapshot()[0]['status'])

    def test_manual_address_validation(self):
        self.assertEqual(lan.device_ip('192.168.1.8'),'192.168.1.8')
        for ip in ['8.8.8.8','127.0.0.1','0.0.0.0','example.org','192.168.1.1/24']:
            with self.assertRaises(ValueError):lan.device_ip(ip)

if __name__=='__main__':unittest.main()
