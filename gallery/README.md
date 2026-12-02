> R1.17.0 的设备授权加密版请先看 [加密传输与升级说明](加密传输与升级说明.md)，群晖部署请看 [群晖部署说明](群晖部署说明.md)。下文旧共享密钥方式不提供 SIE1 加密。

# 夏日照片日历 · VPS / 宝塔部署包

按552×768竖屏设计，清晰大日期和星期，不显示语录。提供大日期页眉、底部日历栏、紧凑日期栏，黑/黄/红点缀。服务器读取图片并转换四色帧，开发板不需要运行浏览器。网页预览是原图排版，实际上屏为黑白黄红四色。

## 安装（Debian / Ubuntu VPS，含宝塔服务器）

1. 把此文件夹放到 `/www/wwwroot/summer-calendar`。不要直接把整个代码目录作为公开静态网站目录。
2. 安装运行环境：

```sh
sudo apt update
sudo apt install python3-venv nodejs fonts-noto-cjk fonts-dejavu-core
cd /www/wwwroot/summer-calendar
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
cp config.vps.json config.json
```

Node需18或更新版本；用 `node --version` 检查。图片默认在此目录的 `photos/`，首次启动自动建立：风景、动物、食物、人物、动漫、游戏、科技、儿童、AI、成人。文件夹名称仅为分类，不自动下载外站图片；全部由你上传。

3. 生成两段独立随机密码并写入权限600的本地环境文件（不提交到代码）：

```sh
.venv/bin/python -c "import secrets; print('GALLERY_READ_TOKEN='+secrets.token_urlsafe(32)); print('GALLERY_ADMIN_PASSWORD='+secrets.token_urlsafe(32))" > .env
chmod 600 .env
set -a
. ./.env
set +a
.venv/bin/python server.py --host 127.0.0.1 --port 8844
```

4. 在宝塔创建域名网站，申请HTTPS证书，将该站点反向代理到 `http://127.0.0.1:8844`，保留完整请求路径。不要剥离 `/s/密钥`。设置上传限制至少20m。建议使用Let's Encrypt证书，设备保留证书校验。

Nginx代理片段（放在该站点server中，避免与原有location重复）：

```nginx
client_max_body_size 21m;
location / {
    access_log off;
    proxy_pass http://127.0.0.1:8844;
    proxy_set_header Host $host;
    proxy_read_timeout 90s;
}
```

5. 浏览器打开 `https://你的域名/s/GALLERY_READ_TOKEN的值`。此完整网址就是开发板填写的服务网址。展开“上传与模板管理”，填写独立的管理密码，即可批量上传、保存模板和配色。访问网址相当于图库阅读钥匙，管理密码单独保管。
6. 后台常驻可用宝塔进程守护，工作目录为本目录，命令为 `.venv/bin/python server.py --host 127.0.0.1 --port 8844`，并配置上述两个环境变量。也可使用附带的systemd服务示例，修改运行用户、目录后安装。不要把.env作为静态文件公开。

## 开发板

使用R1.13.0，在设备设置→网络图库，填写上述完整服务网址，加载分类、选择分类及每天/每小时/4小时/12小时，开启并保存。VPS无需知道设备IP；开发板主动拉取。无需保持电脑或手机网页打开。公网VPS部署需要有家庭WiFi联网。

时间按中国标准时间UTC+8。每日在零点换图，小时档对齐整点、4小时对齐0/4/8/12/16/20点、12小时对齐0/12点。首次开启立即显示当前时段图片。同一时段重新连接不跳图；数量不足时按文件名排序循环，重启仍按当前时段选图。365张不是必须，1张也能每天更新日期。图片新增/移除在下次请求中自动纳入，改变总数可能改变当前时段的图片。

上传图片归一为JPEG，不修改已有文件。也可通过宝塔直接把JPG/PNG/WebP等放入 `photos/分类名/`，用001.jpg、002.jpg控制顺序。HEIC不支持。单张上传最多20 MiB，解码最多5000万像素。建议使用接近竖向比例的清晰原图。

开启网络图库会保持设备联网，并停止其他自动上屏来源；关闭后沿用之前的休眠设置。定时换图与低功耗深睡是不同工作模式。本版仍使用常联网方式。请求失败保留屏幕现有画面，约60秒后重试，避免失败后等整天。

## 接口与兼容

私有前缀下：`api/catalog`返回分类；`api/photos`返回图片；`preview`返回日期合成预览；`api/frame`返回原有16字节头+2bpp帧（含载荷CRC）。开发板传入 `interval` 秒数。旧版固件未传入时按每天一张。

`POST api/upload?category=分类ID` 使用原始图片请求体；`POST api/settings` 接受style和accent。两者均需 `X-Admin-Key` 管理密码，网页不保存密码。读取密钥与管理密码分离，未提供管理密码时写接口关闭。模板只扫描配置的目录，不读取任意路径。

普通旧图库配置不含 `photo_calendar:true` 时保留原有纯图片选择方式。照片处理复用原控制页算法。正式部署前按此说明配置HTTPS、守护进程和备份照片目录。


设备改名、设备用户独立上传和模板配置见 [设备用户后台说明](设备用户后台说明.md)。
