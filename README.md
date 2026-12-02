# 夏日墨笺 · Summer Ink

把喜欢的瞬间，留在四色墨水屏上。

ESP32-C3 + 华为拆机四色墨水屏的网页相框固件，支持手机传图、日历天气、待办、设备内轮播与私有网络图库。当前发行版 **R1.18.1**；R1.16.0 为首个公开发行版，版本号沿用开发阶段编号。

## 功能

- 手机、电脑浏览器选图、裁剪、文字排版和四色预览，无需安装 App。
- 保留原项目的照片处理算法；支持 A0/A1，A1 默认 768×552 顺序驱动。
- 日历与天气模板，可选择版式、强调色和底色；天气需连接可上网的 Wi-Fi。
- 待办清单和最多 8 张设备内相册，支持离线轮播。
- 原生 SMB 共享读取，另提供群晖 / Docker 私有照片日历服务。
- 网络图库支持多分类合并、去重和循环，15分钟、30分钟、每小时、4小时、12小时或每天换图。
- 管理后台分页浏览，默认每页48张，320像素缩略图和有界缓存；已用5000张测试文件验证。
- 管理员登录、逐设备 Token、一次性显示、撤销和设备 ID 软绑定。绑定 ID 不能替代防克隆硬件认证。
- 所有已登录用户和授权设备共用照片；设备用户使用独立密码登录，模板和配色按设备保存，支持设备改名、撤销和删除。
- 分类与设备图片使用 AES-256-GCM 加密，设备请求签名；管理员与用户的上传、预览需使用由源站终止的 HTTPS。
- 自动网络图库更新开启时暂停休眠，关闭后恢复原休眠倒计时。

## 安装

在 [Releases](https://github.com/czpwpq/summer-ink/releases) 下载：

| 文件 | 用途 |
|---|---|
| `SummerInk-R1.18.1-Firmware.zip` | 固件、完整镜像、字体、刷机脚本与说明 |
| `SummerInk-R1.18.1-Synology.zip` | 群晖 Container Manager / Docker 部署源文件 |
| `SHA256SUMS.txt` | 下载校验和 |

首次安装用完整镜像；已有兼容分区的设备升级可用 app 镜像。完整镜像包含空白填充区域，**会覆盖部分现有设置/数据**；请先阅读 [安装与部署](docs/安装与部署.md)。不要将完整镜像用于保留配置的增量升级。

首次连接设备热点 `XcInk-XXXX`（后缀随 MAC 变化），浏览器打开 `http://192.168.4.1`。也可在设备设置配置家庭2.4GHz Wi-Fi，用获得的局域网 IP 访问。

## 群晖图库

支持 Docker 的群晖可部署 `gallery/`。管理照片和模板在群晖网页完成；播放分类、换图间隔及自动更新开关在开发板设置。关闭浏览器不影响后台换图，但服务器和网络入口需要持续运行。

Cloudflare Tunnel 是可选的公网入口，不属于图库容器。使用时需要保持 cloudflared 连接器在线；Error 1033 通常表示隧道连接不可用。Token 不应放在公开网址中。

## 相册批量压缩

提供Windows独立工具与Python源码：保留原图和分类目录，默认长边1536，也可生成精确屏幕尺寸。见[批量压缩说明](docs/相册批量压缩.md)。

## 构建与验证

```sh
python -m pip install platformio -r tools/page_requirements.txt -r tools/font_requirements.txt
python tools/make_welcome_header.py
python tools/make_index_header.py
pio run -e moink
```

使用 PlatformIO `espressif32@8.0.0` / ESP-IDF，Node 22 用于配套服务的固定图像帧渲染，Pillow 用于服务器端图片与日历合成。源码中的原始帧协议版本为2，分区布局见 `partitions.csv`。

服务端测试：安装 `gallery/requirements.txt` 后执行 `python tools/test_gallery_scale.py`。固件主机测试使用 Zig C 编译器：`python tools/test_gallery_host.py /path/to/zig`、`python tools/test_cloud_host.py /path/to/zig`、`python tools/test_power_host.py /path/to/zig`。

当前发行固件已在 ESP32-C3 + A1 上验证；其他拆机屏批次、各种路由器与 NAS 配置仍可能需要适配。**本版不包含 Apple/小米日历或 Outlook 同步功能。**

## 来源与许可

基于 [mccding/huaweimoink（MoInk）](https://github.com/mccding/huaweimoink) 二次开发，保留原项目版权和 [GPL-3.0](LICENSE)。感谢原作者及依赖库作者。原项目介绍见 [上游 README](docs/UPSTREAM_README.md)。

第三方组件保留各自许可文件；中文字体使用 GNU Unifont，分发许可和来源位于 `assets/fonts/`。本项目与华为无官方关联。
