#!/usr/bin/env python3
"""MoInk LAN discovery + shared-folder slideshow. Python 3.10+, Node 18+."""
import argparse
import io
import ipaddress
import json
import logging
import os
from pathlib import Path
import random
import socket
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlsplit, unquote
from urllib.request import Request, build_opener, ProxyHandler

PORT=42132
EXT={'.jpg','.jpeg','.png','.webp','.bmp','.tif','.tiff'}
MAX_IMAGE=32*1024*1024
HTTP=build_opener(ProxyHandler({}))

def device_ip(value):
    ip=ipaddress.IPv4Address(value)
    if not ip.is_private or ip.is_loopback or ip.is_multicast or ip.is_unspecified:
        raise ValueError('请输入局域网 IPv4 地址')
    return str(ip)

def api(ip,path,body=None):
    ip=device_ip(ip)
    headers={}
    if isinstance(body,dict): body=json.dumps(body).encode();headers['Content-Type']='application/json'
    elif body is not None: headers['Content-Type']='application/octet-stream'
    req=Request('http://'+ip+path,data=body,headers=headers)
    with HTTP.open(req,timeout=20) as r:
        data=r.read(1024*1024)
    return json.loads(data) if body is None else data

def discover(targets=(),seconds=1.5):
    found={}
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:
        s.setsockopt(socket.SOL_SOCKET,socket.SO_BROADCAST,1)
        s.bind(('',0));s.settimeout(.2)
        for host in {'255.255.255.255',*targets}:
            try:s.sendto(b'MOINK_DISCOVER_V1',(host,PORT))
            except OSError:pass
        deadline=time.monotonic()+seconds
        while time.monotonic()<deadline:
            try:
                data,(ip,_)=s.recvfrom(2048);j=json.loads(data)
                if not isinstance(j,dict) or j.get('product')!='MoInk' or not isinstance(j.get('id'),str):continue
                # Use the sender address, never a URL supplied in the datagram.
                j['ip']=device_ip(ip);found[j['id']]=j
            except (OSError,ValueError,TypeError):continue
    return list(found.values())

class Photos:
    def __init__(self,roots=(),smb_hosts=()):
        self.roots=[Path(x).resolve() for x in roots]
        self.smb_hosts=set(smb_hosts)

    def source(self,folder):
        if folder.startswith('smb://'):
            u=urlsplit(folder)
            if u.username or u.password:raise ValueError('SMB 凭据请放在环境变量中')
            if u.hostname not in self.smb_hosts:raise ValueError('SMB 主机未通过 --smb-host 授权')
            parts=unquote(u.path).strip('/').split('/')
            if not parts[0] or any(x in {'.','..'} or '\\' in x for x in parts):raise ValueError('无效 SMB 路径')
            import smbclient
            smbclient.register_session(u.hostname,username=os.environ.get('MOINK_SMB_USER'),password=os.environ.get('MOINK_SMB_PASSWORD'))
            return smbclient,'\\\\'+u.hostname+'\\'+'\\'.join(parts)
        if '://' in folder:raise ValueError('NFS 请先挂载，再填写本地挂载路径')
        p=Path(folder).resolve()
        if not any(p==r or r in p.parents for r in self.roots):raise ValueError('目录未通过 --allow-root 授权')
        return None,str(p)

    def files(self,folder,recursive=True):
        client,base=self.source(folder)
        out=[]
        if client:
            def walk(parent,depth=0):
                if depth>32:raise ValueError('子目录层数超过 32')
                with client.scandir(parent) as entries:
                    for ent in entries:
                        name=parent+'\\'+ent.name
                        if ent.is_symlink():continue
                        if ent.is_dir(follow_symlinks=False) and recursive:walk(name,depth+1)
                        elif ent.is_file(follow_symlinks=False) and Path(ent.name).suffix.lower() in EXT:out.append(name)
                        if len(out)>50000:raise ValueError('照片数量超过 50000')
            walk(base)
        else:
            for parent,dirs,files in os.walk(base,followlinks=False):
                if not recursive:dirs[:]=[]
                for name in files:
                    p=Path(parent)/name
                    if not p.is_symlink() and p.suffix.lower() in EXT:out.append(str(p))
                if len(out)>50000:raise ValueError('照片数量超过 50000')
        return sorted(out,key=lambda x:(x.casefold(),x))

    def read(self,folder,name):
        client,base=self.source(folder)
        if client:
            stream=client.open_file(name,mode='rb')
        else:
            # Recheck at read time in case a directory was replaced by a symlink.
            p=Path(name).resolve()
            if not any(p==r or r in p.parents for r in self.roots):raise ValueError('照片超出授权目录')
            stream=p.open('rb')
        with stream as f:data=f.read(MAX_IMAGE+1)
        if len(data)>MAX_IMAGE:raise ValueError('单张照片超过 32 MiB')
        return data

def render(data,info):
    from PIL import Image,ImageOps
    w,h=(800,600) if info.get('panel')=='A1' and info.get('a1_mode')==2 else (768,552)
    with Image.open(io.BytesIO(data)) as source:
        source=ImageOps.exif_transpose(source)
        # Flatten transparency onto white, then use the page's portrait geometry.
        rgba=source.convert('RGBA');bg=Image.new('RGBA',rgba.size,'white');bg.alpha_composite(rgba)
        rgb=ImageOps.fit(bg.convert('RGB'),(h,w),method=Image.Resampling.LANCZOS).tobytes()
    result=subprocess.run(['node',str(Path(__file__).with_name('lan_render.js')),str(w),str(h),'1' if info.get('panel')=='A1' else '0'],input=rgb,stdout=subprocess.PIPE,stderr=subprocess.PIPE,timeout=90,check=True)
    if len(result.stdout)!=16+w*h//4:raise ValueError('图像帧长度错误')
    return result.stdout

def choose(files,mode,last):
    if not files:raise ValueError('文件夹内没有支持的照片')
    if mode=='random':return random.choice([p for p in files if p!=last] or files)
    return files[(files.index(last)+1)%len(files)] if last in files else files[0]

class Bridge:
    def __init__(self,args):
        self.args=args;self.photos=Photos(args.allow_root,args.smb_host)
        self.lock=threading.Lock();self.devices={};self.state={};self.stop=threading.Event();self.wake=threading.Event()
        self.manual=set(map(device_ip,args.device));self.last_scan=0

    def snapshot(self):
        with self.lock:return [dict(v) for v in self.devices.values()]

    def scan(self):
        rows=discover(self.args.broadcast)
        for ip in list(self.manual):
            try:
                row=api(ip,'/api/discovery')
                if row.get('product')=='MoInk':row['ip']=ip;rows.append(row)
            except Exception:logging.debug('Manual device unavailable: %s',ip)
        with self.lock:
            for row in rows:
                old=self.devices.get(row['id'],{});old.update(row);old['seen']=time.time();self.devices[row['id']]=old

    def tick(self,row,now):
        ident=row['id'];ip=row['ip'];state=self.state.setdefault(ident,{})
        if now<state.get('retry',0):return
        try:
            cfg=api(ip,'/api/library')
            if not cfg.get('enabled'):
                row['status']='共享相册未启用';state.clear();return
            interval=int(cfg.get('interval',300))
            if not 60<=interval<=86400:raise ValueError('换图间隔无效')
            if cfg!=state.get('cfg'):
                state.update(cfg=cfg,next=0,last=None)
            if now<state.get('next',0):return
            files=self.photos.files(cfg['folder'],cfg.get('recursive',True))
            photo=choose(files,cfg.get('mode','sequential'),state.get('last'))
            info=api(ip,'/api/info')
            if api(ip,'/api/carousel/list').get('on'):raise ValueError('请先关闭设备内置轮播')
            if api(ip,'/api/time').get('on'):raise ValueError('请先关闭设备日历，避免覆盖共享相册')
            frame=render(self.photos.read(cfg['folder'],photo),info)
            api(ip,'/api/frame',frame)
            state.update(last=photo,next=time.monotonic()+interval)
            row['status']='已推送：'+Path(photo).name+'（'+str(len(files))+' 张）'
        except Exception as e:
            state['retry']=time.monotonic()+30
            row['status']='等待重试：'+str(e)
            logging.warning('%s: %s',ip,e)
        finally:
            with self.lock:
                if ident in self.devices:self.devices[ident]['status']=row.get('status','等待')

    def run(self):
        while not self.stop.is_set():
            now=time.monotonic()
            if now-self.last_scan>30 or self.wake.is_set():
                self.wake.clear();self.scan();self.last_scan=now
            for row in self.snapshot():self.tick(row,time.monotonic())
            self.stop.wait(3)

HTML='''<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>MoInk 设备搜索</title><style>body{font:16px system-ui;max-width:800px;margin:40px auto;padding:20px;background:#faf7f2}article{padding:20px;background:white;border-radius:15px;margin:15px 0}button,input{font:inherit;padding:10px}a{color:#306552}</style><h1>MoInk 局域网设备</h1><p>电脑和开发板须在同一局域网。设备启用家庭 WiFi 后持续在线。</p><button id="scan">重新搜索</button><input id="ip" placeholder="手动添加设备 IP"><button id="add">添加</button><p id="msg"></p><div id="devices"></div><script>
async function action(path,body){let r=await fetch(path,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body||{})});document.getElementById('msg').textContent=await r.text();}
document.getElementById('scan').onclick=()=>action('/scan');document.getElementById('add').onclick=()=>action('/add',{ip:document.getElementById('ip').value});
async function refresh(){try{let rows=await(await fetch('/devices')).json(),box=document.getElementById('devices');box.replaceChildren();for(let d of rows){let a=document.createElement('article'),link=document.createElement('a'),p=document.createElement('p');link.href='http://'+d.ip+'/';link.target='_blank';link.rel='noopener';link.textContent=d.name+' · '+d.ip;p.textContent=(Date.now()/1000-d.seen>65?'最近未发现 · ':'')+(d.status||'等待状态')+' · '+d.id;a.append(link,p);box.append(a);}if(!rows.length)box.textContent='尚未发现设备。等待几秒后重搜；检查防火墙、AP 隔离，或手动添加 IP。';}catch(e){document.getElementById('msg').textContent=e.message;}}
refresh();setInterval(refresh,3000);</script>'''

def handler(bridge):
    class Handler(BaseHTTPRequestHandler):
        def reply(self,status,data,kind='text/plain; charset=utf-8'):
            data=data.encode() if isinstance(data,str) else data
            self.send_response(status);self.send_header('Content-Type',kind);self.send_header('Content-Length',str(len(data)));self.send_header('Cache-Control','no-store');self.end_headers();self.wfile.write(data)
        def do_GET(self):
            if self.path=='/':self.reply(200,HTML,'text/html; charset=utf-8')
            elif self.path=='/devices':self.reply(200,json.dumps(bridge.snapshot()),'application/json')
            else:self.reply(404,'Not found')
        def do_POST(self):
            # Only our same-origin local UI may mutate the helper.
            host=self.headers.get('Host','')
            if host not in {f'127.0.0.1:{bridge.args.port}',f'localhost:{bridge.args.port}'} or self.headers.get('Origin',f'http://{host}')!=f'http://{host}':self.reply(403,'Origin rejected');return
            try:
                length=int(self.headers.get('Content-Length','0'))
                if not 0<=length<=1024:raise ValueError('length')
                body=json.loads(self.rfile.read(length) or b'{}')
                if self.path=='/add':bridge.manual.add(device_ip(body['ip']))
                elif self.path!='/scan':self.reply(404,'Not found');return
                bridge.wake.set();self.reply(200,'正在搜索，请稍候…')
            except (ValueError,KeyError,TypeError) as e:self.reply(400,str(e))
        def log_message(self,*args):pass
    return Handler

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--port',type=int,default=8787)
    parser.add_argument('--allow-root',action='append',default=[],help='allow this local/mounted photo directory (repeatable)')
    parser.add_argument('--smb-host',action='append',default=[],help='allow this SMB host (repeatable)')
    parser.add_argument('--broadcast',action='append',default=[],help='additional subnet broadcast address, e.g. 192.168.1.255')
    parser.add_argument('--device',action='append',default=[],help='manual device IPv4 address (repeatable)')
    args=parser.parse_args();logging.basicConfig(level=logging.INFO,format='%(asctime)s %(message)s')
    bridge=Bridge(args);worker=threading.Thread(target=bridge.run,daemon=True);worker.start()
    server=ThreadingHTTPServer(('127.0.0.1',args.port),handler(bridge))
    print(f'MoInk: http://127.0.0.1:{args.port} (Ctrl+C to stop)',flush=True)
    try:server.serve_forever()
    except KeyboardInterrupt:pass
    finally:bridge.stop.set();server.server_close()

if __name__=='__main__':main()
