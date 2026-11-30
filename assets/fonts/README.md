# MoInk CJK16 字体资源

来源：[GNU Unifont 16.0.04](https://unifoundry.com/unifont.html)。原始文件：
https://unifoundry.com/pub/unifont/unifont-16.0.04/font-builds/unifont-16.0.04.hex.gz

原 glyph 数据未改绘，选取 ASCII、基本 CJK、部分中英文标点，以分块原始 DEFLATE 编码转换为 MoInk-CJK16.mkf。21248 个字形、256 字形一块，83 块（MKF3，8 KB 解压缓存，使用 Zopfli 构建）；每块及整体携带 CRC32。

字体由 Roman Czyborra、Paul Hardy、Qianqian Fang、Andrew Miller、Johnnie Weaver 及 GNU Unifont 项目贡献者创作。遵循随附 LICENSE-Unifont.txt，选择 SIL Open Font License 1.1；其中公有领域字形的许可详见该文件。此衍生资源以 MoInk CJK16 命名。

先安装 tools/font_requirements.txt。重建：`python tools/make_cloud_font.py MoInk-CJK16.mkf`（在项目根运行）。

源文件 SHA256：f9c8c7802453f47be02677176aeac2342ee96d354fad7a26cedcce48e68e1d9f

MKF3 按每个字形的左 16 字节、右 16 字节排列；像素内容不变。构建时验证该排列可逆。
