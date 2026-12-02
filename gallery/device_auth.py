"""Device credentials. Stored digests are SIE1 PSKs and must remain private."""
import hashlib, hmac, secrets, sqlite3, time, re, threading
from pathlib import Path
from http.cookies import SimpleCookie, CookieError
from contextlib import contextmanager
from secure_transport import canonical, proof, response_key

def device_id(value):
    if not isinstance(value,str):raise ValueError('设备ID格式无效')
    value=value.replace(':','').replace('-','').strip().upper()
    if not re.fullmatch(r'[0-9A-F]{12}',value):raise ValueError('设备ID应为12位十六进制字符')
    return value

class DeviceAuth:
    def __init__(self,path,password):
        self.path=Path(path);self.path.parent.mkdir(parents=True,exist_ok=True)
        self.salt=secrets.token_bytes(16);self.password=hashlib.scrypt(password.encode(),salt=self.salt,n=16384,r=8,p=1)
        self.user_sessions={};self.sessions={};self.lock=threading.Lock();self.attempts={}
        with self.db() as db:db.execute('CREATE TABLE IF NOT EXISTS devices (id TEXT PRIMARY KEY,name TEXT,device_id TEXT,digest TEXT UNIQUE,created INTEGER,expires INTEGER,revoked INTEGER DEFAULT 0,last_seen INTEGER DEFAULT 0)')
        with self.db() as db:db.execute('CREATE TABLE IF NOT EXISTS users (hardware TEXT PRIMARY KEY,salt BLOB NOT NULL,password BLOB NOT NULL)')
        try:self.path.chmod(0o600)
        except OSError:pass
    @contextmanager
    def db(self):
        connection=sqlite3.connect(self.path,timeout=15)
        try:
            with connection:yield connection
        finally:connection.close()
    def mint(self,name,hardware,days=0):
        if not isinstance(name,str) or not name.strip() or len(name)>80:raise ValueError('请填写80字以内的设备名称')
        hardware=device_id(hardware)
        if type(days)!=int or not 0<=days<=3650:raise ValueError('有效天数应在0至3650之间')
        ident=secrets.token_hex(8);token='xci_'+ident+'.'+secrets.token_urlsafe(32);now=int(time.time());digest=hashlib.sha256(token.encode()).hexdigest()
        with self.db() as db:db.execute('INSERT INTO devices(id,name,device_id,digest,created,expires) VALUES(?,?,?,?,?,?)',(ident,name.strip(),hardware,digest,now,now+days*86400 if days else 0))
        return {'id':ident,'token':token,'device_id':hardware}
    def devices(self):
        with self.db() as db:
            db.row_factory=sqlite3.Row
            return [dict(r) for r in db.execute('SELECT id,name,device_id,created,expires,revoked,last_seen FROM devices ORDER BY created DESC,rowid DESC')]
    def revoke(self,ident):
        if not isinstance(ident,str) or not re.fullmatch('[0-9a-f]{16}',ident):return False
        with self.db() as db:return db.execute('UPDATE devices SET revoked=1 WHERE id=?',(ident,)).rowcount==1
    def delete(self,ident):
        if not isinstance(ident,str) or not re.fullmatch('[0-9a-f]{16}',ident):return False
        with self.db() as db:return db.execute('DELETE FROM devices WHERE id=?',(ident,)).rowcount==1
    def rename(self,ident,name):
        if not isinstance(name,str) or not name.strip() or len(name)>80:raise ValueError('请填写80字以内的设备名称')
        with self.db() as db:return db.execute('UPDATE devices SET name=? WHERE id=?',(name.strip(),ident)).rowcount==1
    def active(self,hardware):
        with self.db() as db:return bool(db.execute('SELECT 1 FROM devices WHERE device_id=? AND revoked=0 AND (expires=0 OR expires>?)',(hardware,int(time.time()))).fetchone())
    def user_exists(self,hardware):
        with self.db() as db:return bool(db.execute('SELECT 1 FROM users WHERE hardware=?',(hardware,)).fetchone())
    def set_user(self,hardware,password):
        hardware=device_id(hardware)
        if not self.active(hardware):raise ValueError('设备没有有效授权')
        if not isinstance(password,str) or not 12<=len(password)<=256:raise ValueError('登录密码需为12至256字符')
        salt=secrets.token_bytes(16);digest=hashlib.scrypt(password.encode(),salt=salt,n=16384,r=8,p=1)
        with self.db() as db:db.execute('INSERT OR REPLACE INTO users VALUES(?,?,?)',(hardware,salt,digest))
        with self.lock:self.user_sessions={k:v for k,v in self.user_sessions.items() if v[1]!=hardware}
    def user_login(self,hardware,password,ip):
        now=time.time()
        with self.lock:
            self.attempts={k:v for k,v in self.attempts.items() if now-v[0]<600}
            started,count=self.attempts.get(ip,(now,0))
            if count>=10 or sum(v[1] for v in self.attempts.values())>=100:return None
            self.attempts[ip]=(started,count+1)
        try:hardware=device_id(hardware)
        except ValueError:return None
        if not isinstance(password,str) or len(password)>256:return None
        with self.db() as db:row=db.execute('SELECT salt,password FROM users WHERE hardware=?',(hardware,)).fetchone()
        if not row or not self.active(hardware):return None
        if not hmac.compare_digest(hashlib.scrypt(password.encode(),salt=row[0],n=16384,r=8,p=1),row[1]):return None
        token=secrets.token_urlsafe(32)
        with self.lock:
            self.attempts.pop(ip,None);self.user_sessions={k:v for k,v in self.user_sessions.items() if v[0]>now};self.user_sessions[hashlib.sha256(token.encode()).hexdigest()]=(now+43200,hardware)
        return token
    def user_session(self,cookie):
        try:c=SimpleCookie();c.load(cookie);key=hashlib.sha256(c['summer_session'].value.encode()).hexdigest()
        except (KeyError,ValueError,CookieError):return None
        with self.lock:row=self.user_sessions.get(key)
        return row[1] if row and row[0]>time.time() and self.active(row[1]) else None
    def signed(self,headers,target):
        """Return response key and AAD, never the original credential."""
        ident=headers.get('X-Ink-Key','');nonce=headers.get('X-Ink-Nonce','');signature=headers.get('X-Ink-Proof','')
        if not re.fullmatch('[0-9a-f]{16}',ident) or not re.fullmatch('[0-9a-f]{64}',signature):return None
        try:
            hardware=device_id(headers.get('X-Device-ID',''));message=canonical(target,hardware,nonce)
        except (ValueError,UnicodeError):return None
        now=int(time.time())
        with self.db() as db:
            row=db.execute('SELECT device_id,expires,revoked,digest FROM devices WHERE id=?',(ident,)).fetchone()
            if not row or row[2] or row[1] and now>=row[1] or row[0]!=hardware:return None
            psk=bytes.fromhex(row[3])
            if not hmac.compare_digest(proof(psk,message),signature):return None
            db.execute('UPDATE devices SET last_seen=? WHERE id=?',(now,ident))
        return response_key(psk,message),message
    def authorize(self,authorization,hardware):
        if not authorization.startswith('Bearer ') or len(authorization)>160:return False
        try:hardware=device_id(hardware)
        except (ValueError,AttributeError):return False
        digest=hashlib.sha256(authorization[7:].encode()).hexdigest();now=int(time.time())
        with self.db() as db:
            row=db.execute('SELECT id,device_id,expires,revoked FROM devices WHERE digest=?',(digest,)).fetchone()
            if not row or row[3] or row[2] and now>=row[2] or row[1]!=hardware:return False
            db.execute('UPDATE devices SET last_seen=? WHERE id=?',(now,row[0]));return True
    def login(self,password,ip):
        now=time.time()
        with self.lock:
            self.attempts={k:v for k,v in self.attempts.items() if now-v[0]<600}
            started,count=self.attempts.get(ip,(now,0))
            if count>=10:return None
            # A global bound also limits spoofed forwarding-header variations.
            if sum(v[1] for v in self.attempts.values())>=100:return None
            self.attempts[ip]=(started,count+1)
        if not isinstance(password,str) or len(password)>256:return None
        digest=hashlib.scrypt(password.encode(),salt=self.salt,n=16384,r=8,p=1)
        if not hmac.compare_digest(digest,self.password):return None
        token=secrets.token_urlsafe(32)
        with self.lock:
            self.attempts.pop(ip,None);self.sessions={k:v for k,v in self.sessions.items() if v>now};self.sessions[hashlib.sha256(token.encode()).hexdigest()]=now+43200
        return token
    def session(self,cookie):
        try:c=SimpleCookie();c.load(cookie);token=c['summer_session'].value
        except (KeyError,ValueError,CookieError):return False
        with self.lock:return self.sessions.get(hashlib.sha256(token.encode()).hexdigest(),0)>time.time()
    def logout(self,cookie):
        try:c=SimpleCookie();c.load(cookie);key=hashlib.sha256(c['summer_session'].value.encode()).hexdigest()
        except (KeyError,ValueError,CookieError):return
        with self.lock:self.sessions.pop(key,None);self.user_sessions.pop(key,None)
