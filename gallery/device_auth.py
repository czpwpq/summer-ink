"""Per-device credentials: only digests are stored; mint responses reveal once."""
import hashlib, hmac, secrets, sqlite3, time, re, threading
from pathlib import Path
from http.cookies import SimpleCookie, CookieError
from contextlib import contextmanager

def device_id(value):
    if not isinstance(value,str):raise ValueError('设备ID格式无效')
    value=value.replace(':','').replace('-','').strip().upper()
    if not re.fullmatch(r'[0-9A-F]{12}',value):raise ValueError('设备ID应为12位十六进制字符')
    return value

class DeviceAuth:
    def __init__(self,path,password):
        self.path=Path(path);self.path.parent.mkdir(parents=True,exist_ok=True)
        self.salt=secrets.token_bytes(16);self.password=hashlib.scrypt(password.encode(),salt=self.salt,n=16384,r=8,p=1)
        self.sessions={};self.lock=threading.Lock();self.attempts={}
        with self.db() as db:db.execute('CREATE TABLE IF NOT EXISTS devices (id TEXT PRIMARY KEY,name TEXT,device_id TEXT,digest TEXT UNIQUE,created INTEGER,expires INTEGER,revoked INTEGER DEFAULT 0,last_seen INTEGER DEFAULT 0)')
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
        with self.lock:self.sessions.pop(key,None)
