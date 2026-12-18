# R8 大小地图更新

这是 Windows x64 的**原地更新包**，不是带游戏、地图和路线的便携包。
完全退出旧助手（包括托盘里的引导）后，把 ZIP 中 `TeyvatGuide_R8_Update/`
内的文件合并到现有助手目录。**不要删除或替换整个 `data/`、`demo/`、
`runtime-python/` 或收集进度目录。** 保留一份旧程序和启动器以便回退。
更新不需要重新下载地图或路线。解包、校验后，双击「打开荒泷派宝箱助手」，
选你想跑的分集再启动引导。不要把“启动器首页打开”误认为“引导已经开始”。

在支持的至冬区域，普通游戏画面使用小地图定位；按 M 打开大地图后，
先对齐游戏画面再显示标记。大地图不确定时隐藏标记，以免显示在错误位置。
小地图的锁定环表示定位成功，目标在可见范围外时边缘指向目标或传送锚点。
补充点位来自用户提供的 725 条侧车数据，仅用于提示，不代表账号收集状态，
也不参加自动标记。只有与当前地图匹配时才加载；保留原来的同目录
`series.json`、路线及 `snezhnaya_7_0.gmap`。可在助手中关闭补充点。

如果画面采集被系统限制，不应关闭游戏或 Windows 的安全保护。
可用普通方式退出再启动助手。仅在自己愿意时使用助手明确标出的管理员启动，
让 Windows 处理权限确认。没有定位不等于没有路线。

## 离线验收

将用户提供的 R8 fixtures、R7 live snow fixtures 解压到同一测试目录。
按原 R7 文档用 `gmap-build --output /path/snezhnaya_7_0.gmap --pixels-per-meter 2.0 /path/snezhnaya_7_0_luma.png` 复建地图。
配置 `-DGT_R8_FIXTURES=/path/to/fixtures -DGT_R8_FULL_MAP=/path/to/snezhnaya_7_0.gmap`，
然后运行 `ctest --test-dir build -R real_genshin7_bigmap_full -V`。
R7 附加验证可以另传 `GT_R7_LIVE_DIR`、`GT_R7_FULL_MAP`、`GT_R5_FULL_MAP`。
专用 `tg-r8-live FIXTURE_DIR GMAP --enforce-latency` 会把超 120/5 ms 计为失败，
默认 CTest 会逐项报告延迟并强制检查精度与负对照，避免把机器负载误报为代码失败。

交叉编译的 Windows 工件只通过静态 PE 检查，不能替代真机 WGC、DPI 和点击穿透验收。
