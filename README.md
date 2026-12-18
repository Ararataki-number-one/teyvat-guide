# TeyvatGuide R14｜荒泷派至冬宝箱助手

现有 Windows x64 安装请按 [R14 更新说明](docs/R14-UPDATE.md)操作，验证范围见 [R14 验收报告](DELIVERY_REPORT_R14.md)。下文保留旧版本安装记录。

Windows 上解压后，将已有的 `snezhnaya_7_0.gmap` 放到 `data/snezhnaya_7_0/`，再双击 **打开荒泷派宝箱助手.exe**。选一集、点 **管理员启动引导**（或旁边的普通启动）、切回《原神》。历史版 R6 的 Windows 交付包已带 V3 的 P02–P29 全部 28 条路线；仅地图需放入，不需要重学视频或另装 Python。

- [快速上手](快速上手指南.md)：热键、演示、放地图后的复验与首次试跑。
- [R6 交付报告](DELIVERY_REPORT_R6.md)：整图实录、同核尾延迟、路线抽查、Win64 交叉编译、便携包验收。
- `docs/evidence/`：逐 P 报告、四张新版启动器截图和测试记录。路线文件通过结构与地图校验，P02 的一个时间锚点通过；不等同逐点准确或全分集实战验证。
- 自动标记默认关闭。建议先用手动 F9 确认导航；需要时再选择自动档。

## R4 与更早版本说明


**给玩家：**解压 Windows 便携包，先双击 **打开荒泷派宝箱助手.exe**。在首页选想跑的一集，再点 **管理员启动引导**；也可普通启动。没有实战路线时卡片会如实显示不可开跑；可直接双击 **一键体验演示模式.bat** 看三集独立练习，不影响你的进度。游戏不会被程序代为启动或操作。

先看[快速上手指南](快速上手指南.md)。构建与验收见[本轮交付报告](DELIVERY_REPORT_R6.md)。放入已学成的真实路线由维护者按[路线数据发布说明](docs/R4-DATA-PACK.md)完成，不需要玩家在首页填文件。包内 31P 标题目录 != 31 条真实攻略路线。

- 玩家页和高级设置只在自己的电脑上打开，不上传进度，不要求登录，不接管原神。
- 自动标记默认关闭，建议先选录制条件与自己一致的一 P，确认路线和位置再从基础档开始试。
- 实验录像、测试数量和实战结果分开统计。合成素材不代表真实关卡已支持。

## 历史与开发参考

以下是 R3 保留的工作流和命令，给维护者查阅；普通玩家走上面的入口就行。各轮现状以相应交付报告为准。


Windows 原神路线参考伴侣与离线视频路线学习工具。本仓库提供源码和无版权素材依赖的合成测试；**不附带原神地图、攻略视频、真实拾取训练集或登录资料**。项目非米哈游官方软件。应遵守游戏及素材平台的规则；普通 Windows 捕获与透明叠加也不等于反作弊兼容保证。

## Windows 便携包先怎么用

完整解压后双击 **一键体验演示模式.bat**，不需要 Python、FFmpeg 或先打开原神。体验窗口、演示地图和三 P 路线都是本地原创合成数据；实际运行后才知道当前显卡、DPI 和热键是否兼容。双击 **打开荒泷派宝箱助手.exe** 打开桌面启动器（优先 Edge 应用窗口）。Win64 便携包随带 Python/Tk 和学习器的 Python 依赖；FFmpeg/FFprobe 以及可选公开拉取工具不自动安装。更多见 `快速上手指南.md`。

原生伴侣自动标记默认 `off`。`core` 只允许核心类别，`all` 也允许新类别，均可用 F9 手动和 Alt+Z 四秒撤销。真实上手建议就用 `off`。托盘支持导出/导入进度；备份或换版前先保留旧路包，再以新版登记旧点位。只有匹配证据可靠时才继承已完成项，不猜测旧进度。

## 目录

| 路径 | 内容 |
|---|---|
| core/ | C++20 地图编译、内存映射定位、C ABI、测试与基准 |
| runtime/ | Windows 捕获、悬浮层、拾取标记、存储与托盘 |
| learner/ | Python 离线视频学习、路线包和本地校对器 |
| tests/ | 合成视频闭环、独立 C ABI 和路线格式验证 |
| scripts/ | Windows 构建脚本与 Linux 集成测试命令 |
| docs/ | 原始设计目标、路线 JSON 结构、Windows 真机复测清单 |
| third_party/ | 内嵌轻量依赖、固定版本与许可证 |
| DELIVERY_REPORT_R3.md | R3 双交付、四代复测与真机待验项 |
| DELIVERY_REPORT_R2.md | R2 历史对照 |
| DELIVERY_REPORT_R1.md | R1 历史基线 |
| DELIVERY_REPORT_R0.md | 原始交付备忘，非本轮结果 |

## 快速开始：可复现的本地合成测试

工具：CMake、C/C++ 编译器、Python 3.11+、FFmpeg 和 FFprobe。离线端依赖列表在 learner/requirements.txt。建议使用虚拟环境。网络下的 B 站流程另用 yt-dlp；本地文件与合成测试不需要网络、账号或下载。

    python3.11 -m venv .venv
    .venv/bin/python -m pip install -r learner/requirements.txt
    PATH="$PWD/.venv/bin:$PATH" ./scripts/verify_r2.sh

更换构建目录或验收输出目录：
    
    ./scripts/verify_r2.sh /absolute/new-build-dir

只运行 AVX2 调度路径，可用 `./scripts/verify_linux.sh /absolute/build-dir /absolute/empty-results-dir`。

独立测本机 L1，不包括视频解码、捕获、叠加，也不拿合成误差代替真实地图误差：

    python -m pip install -r learner/requirements.txt
    python tests/core_probe.py --bin build-linux/bin --frames 160 --json core-probe.json

## 地图和离线路线

准备自己有权使用的、同样大小与同一坐标原点的地图分层图片。第一张为编号 0（地表）。坐标为地图源像素，原点左上；+x 向右、+y 向下。pixels-per-meter 是地图标定值，不应直接把 1 当作真实比例。

    build-linux/bin/gmap-build --output map.gmap --pixels-per-meter 1 surface.png underground.png
    python -m learner learn input.mp4 --subtitles input.srt --map map.gmap \
      --core build-linux/bin/libgtrack_core.so --output route.groute
    python -m learner validate route.groute
    python -m learner review route.groute -o review.html

不同分辨率和剪辑布局需指定 ROI，运行 python -m learner learn --help 查看参数。合成素材测试只用于验证对接和确定性表现，不能替代真实录像校准。校对 HTML 在本地浏览器打开；在加载与导出时不需要服务器。

.groute 是 ZIP 包，route.json 使用 UTF-8，图卡位于 thumbs/。路线包不含完整地图，Windows 和学习端要使用同一几何坐标与同一地图版本。不要把出处未明的路线/图卡用于再发布。

## 至冬系列索引与多 P 批处理

`docs/catalog/BV1BMgj6MEz4.series.json` 是 **31P 标题目录**，不是 31 条可导航路线。原始附件与 B 站公开元数据一致，标题数字仅用于核销。P31 是已覆盖宝箱的参考，不增加总数；不从标题硬填视频路线上未看到的点位。

先准备有权处理的分 P 视频（例如 `P02.mp4`、`P03.mkv`，相同文件主名的 SRT/VTT 可一并导入）和与视频小地图配准的 `.gmap`，再运行：

    python -m learner learn-series BV1BMgj6MEz4 --videos ./clips --parts 2-29 \
      --map map.gmap --core build-linux/bin/libgtrack_core.so -o ./series-output

默认完全离线；`--allow-public-download` 才允许访问公开素材，仍受平台访问限制。没有视频、地图错配、分 P 文件歧义均不得输出虚构坐标。纠错建议使用同一地图版本复核编号、类型、图层和点位；`expected` 与 `actual` 中的数量不是本机已收集进度。

`examples/synthetic_three_p/` 是随包原创合成示例，含三条独立路包和对应地图。它不是影月月实录。在 Windows 端可直接指定系列清单；打开单条路包时可发现同目录清单：

    TeyvatGuide.exe --series examples/synthetic_three_p/series.json --map examples/synthetic_three_p/series-demo.gmap

F7 体感上是“确认建议分 P / 下一未完成 P”，不静默切换；F8 是系列进度和当前未做/已跳过清单。F9 只写本机进度。**跳过不等于收集**，只有确认完成的项目才扣减未做数量。

## Windows 源码构建

安装 CMake 与以下工具链之一：Visual Studio 的“使用 C++ 的桌面开发”工作负荷（Windows SDK），或 x86_64 MinGW-w64。应优先用 MSVC 测试 WGC；构建过程中没有安装器或驱动。用 PowerShell 查看参数并构建：

    Get-Help .\scripts\build_windows.ps1
    .\scripts\build_windows.ps1

构建产物和可用后端以交付报告为准。启用悬浮层前先运行自己的路线文件并验证窗口选取、焦点、缩放和点击穿透。自动写入应先在测试路线验证。核心、Windows Runtime 和 Python 不共享进程；Windows 运行端不需要常驻 Python。

Linux 上如已安装 MinGW-w64，也可交叉构建（这不会在 Linux 上运行 Windows 捕获）：

    cmake -S . -B build-win -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
      -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc \
      -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ \
      -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres \
      -DCMAKE_BUILD_TYPE=Release -DGT_BUILD_RUNTIME=ON
    cmake --build build-win --parallel

运行时可将 .groute 和路线指向的 .gmap 放到同一目录，双击 EXE 选路线，或命令行：
    
    TeyvatGuide.exe --route route.groute --map map.gmap --calibrate --theme itto

默认主题为荒泷一斗；托盘可切换，或启动时指定 `--theme minimal`。F7 分 P、F8 进度面板、F9 标记、Alt+Z 撤销（4 秒）、F10 跳过、F11 隐藏/恢复。自动标记未用真实游戏数据校准，默认关闭；仅在确需试用时加 --auto-mark 或从托盘开启。

## R3 复验与校准

AVX2 调度与强制标量均支持 Release 测试（后者配置 `-DGT_ENABLE_AVX2=OFF`）。用 `scripts/compare_l1.py --help` 查看如何用同一台机、同一份合成负载重测两轮尾延迟。独立角度探针与验证记录见测试和交付报告。

独立视野角通过兼容扩展 `gt_view_yaw` 读取，原 `gt_pose` 的大小和 ABI 版本不变；无法用颜色可靠分割时角度不可用，不以角色朝向代替。该估计不是任意游戏 HUD 的可靠朝向来源。

校对器为单文件离线页面，有荒泷一斗和极简主题；编辑、拖拽、撤销、路线包再导出均只在本地。Windows 拾取模型可通过 `--detector <FILE>` 指定；模型与代码算术一致性由合成/回放验证，不代表真实玩家素材上的识别率。

    python -m learner.train_pickup_int8 --output /absolute/new-model-dir

`learner/models/r3/detector.tgint8` 是本轮的混合合成校准权重；内置与外置两种加载方式在同一组黄金向量上验证。R1 的对照权重和 R2 的配置分开保存；R3 的事件回放门槛及局限见 `DELIVERY_REPORT_R3.md`。

## 安全与性能口径

程序只使用系统支持的画面捕获与外部叠加，不读取游戏内存、不注入、不安装驱动、不生成键鼠事件。注册快捷键仅用于软件自己的进度操作。捕获被拒绝时不可绕过系统或游戏限制。

“6–8 Hz 捕获”“60 Hz 视觉外推”和“从取得 ROI 到 GPU/CPU 处理完的延迟”是三个独立指标。帧间的新事件不能靠外推预测。Windows GPU、HDR、跨屏互操作、真实拾取与游戏 FPS 的实测步骤见 docs/WINDOWS_QA.md。不要把云端的合成测试当作零掉帧或全平台兼容的承诺。

## R10：官方补充点位

在 M 大地图按住 Alt 点官方图标，可以勾选或取消收集，最近一次可在 4 秒内撤销。点「藏已清」可同时清理大小地图，不会隐藏当前导航目标。官方勾选单独保存与备份，不改变分 P 进度。更新步骤与 Windows 真机复核边界见 [R10 更新说明](docs/R10-UPDATE.md)。

## R11：荒泷派立绘、官方分类统计与提示音

启动器和原生 HUD 均可使用随包的一斗、阿丑和鬼兜虫透明图。启动页把官方补充点位按类别分开统计；只清官方勾选不会动分 P 进度。轻提示音默认开，可在启动器、托盘或游戏中按住 Alt 关闭。详见 [R11 更新与操作](docs/R11-UPDATE.md)。

### R12：实时地形导航

默认「智能实时寻路」沿用贴合的原视频路线；在偏离实录、实录只有方向提示、或导航到官方补充点位时，尝试地表寻路。打开大地图并按住 Alt，右键补充点自由导航，左键勾选。按 Alt+N 找最近的未收集目标；可在高级设置切换导航模式。冰青线表示地形导航，赤金线表示实录路线。传送建议只作参考，不会操作游戏。

地形格网、传送点和补充点严格绑定随路线使用的同一地图。遇到洞窟、缺少定位、无连通路段或搜索达到预算时，实时导航可能没有可用路径；不把隔海直线当成路线。更新方式见 [R12 更新说明](docs/R12-UPDATE.md)。

### R13：影月月实录路网

默认从现有 28 集路线生成路网，不会调用地形估算。赤金实线表示按实录方向连接的采样段；接驳、逆向和末段提示用虚线区分。如果附近没有实录，助手只提示方向与附近锚点，不画虚构步行线。详见 [R13 更新说明](docs/R13-UPDATE.md)。

### R14：恢复识别与点击

16:9、16:10、宽屏和 4K 统一使用实测小地图取样框。没定位时按 Alt 也能点「绿框校准」；按住 Alt 点「固定按钮」可让控件保持显示，Esc 或切出游戏会恢复穿透。顶栏区分采集失败、等定位、已定位和大地图对齐。Windows 正式路线首选「管理员启动引导」；演示仍普通运行。详见 [R14 更新说明](docs/R14-UPDATE.md)。
