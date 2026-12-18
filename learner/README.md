# groute-learner · 本地视频学习与路线校对

把有权处理的攻略视频转换成一个 .groute 包。**只有真实的 gtrack_core ABI v1 结果可以生成坐标**，不会根据字幕、合成数据文件或猜测补齐失踪轨迹。学习器是单独的 Python 进程，游戏伴侣不加载 Python。本工具不连接游戏、不读游戏进程，也不发送键鼠输入。

## R3：免命令行入口

Win64 便携包完整解压后双击「启动荒泷派宝箱助手.bat」。GUI 只依赖 Python 3.11 标准库（含 tkinter），不导入 NumPy、Pillow 或原生 DLL。录像学习在独立 python.exe 子进程运行，另需 NumPy、Pillow、FFmpeg、FFprobe 与可信 gtrack_core。详见 [快速上手指南](../快速上手指南.md)。只有 GUI 中的单次确认才会为缺失的分 P 追加 --allow-public-download 和受限的 --public-parts；本地默认路径不调用下载器。启动器自检可用 python -B -S launcher.py --self-test，真实桌面可用 --ui-smoke 走四页布局与目录勾选。后者不验证游戏或 Windows 捕获。

R3 的实际发布权重为重训交互头与保留的 R2 奖励头，另有双头重训的诊断对照。详见 [R3 模型卡](models/r3/README.md)。

## 起步

从项目根目录执行。需要 Python 3.11+、Pillow（带 WebP）、NumPy、PATH 中的 FFmpeg 和 ffprobe，以及项目原生构建出的 gmap-build、gtrack_core.dll 或 libgtrack_core.so。Python 和本地动态库须同架构。Windows 示例按二进制位于 build\bin 编写；如果实际位于 Release 子目录，替换相应路径。

~~~powershell
py -3.11 -m pip install -r learner\requirements.txt
py -3.11 -m learner --help
build\bin\gmap-build.exe --output demo.gmap --pixels-per-meter 1 surface.png underground.png
py -3.11 -m learner calibrate guide.mp4 --at 8 -o hud.png
py -3.11 -m learner learn guide.mp4 --map demo.gmap --core build\bin\gtrack_core.dll --subtitles guide.srt --fps 4 --telemetry samples.ndjson --review review.html -o demo.groute
py -3.11 -m learner validate demo.groute --map demo.gmap
~~~

- 也可先安装 `python -m pip install ./learner`，然后用 `groute-learner` 或 `python -m groute_learner` 代替 `python -m learner`。仅验证、校对不需要动态库或 FFmpeg。已有输出默认不覆盖，可显式用 `--force`。
- 输入地图必须与视频小地图实际纹理、比例、地图层对应，并有使用权。不同图层同尺寸、同原点；坐标单位是第一层原图像素，原点左上，X 向右、Y 向下。`--pixels-per-meter 1` 只是演示值。切勿把地图像素直接当游戏米数。真实地图必须自行校准比例。
- 没有素材时可以运行本文最后的合成回归。不要把示例地图用于真实游戏。
- 建议先对前 1 分钟做短跑：`--fps 4 --limit 240`，看校准图、跟踪率和轨迹后再跑完整视频。
- 最终包内有地图文件名与 SHA-256、轨迹、候选点、字幕提示及可选预览。不会打包原始视频、整个地图或本地文件夹路径。**预览来自完整视频画面，可能包含 UID、昵称和水印**；对外分享前先确认授权和隐私。`--no-thumbnails` 可禁用，`--title` 可替代本地文件名生成的标题。

## R2：系列清单

详见 [31 P 解析、命令及核对规则](../docs/SERIES.md) 和 [系列 Schema](../docs/series-v1.schema.json)。仅解析标题不需要 FFmpeg、动态库、视频或联网。随包的真实 31 P 清单没有实录坐标，不是假装已经学完 31 P 的路线集。

~~~powershell
py -3.11 -m learner series-catalog BV1BMgj6MEz4 -o catalog/series.json
py -3.11 -m learner review catalog/series.json -o catalog/reviewer.html
py -3.11 -m learner learn-series BV1BMgj6MEz4 --videos clips --parts 2-29 --map demo.gmap --core build/bin/gtrack_core.dll --telemetry --review output/reviewer.html -o output
py -3.11 -m learner validate output/series.json --map demo.gmap
~~~

本地视频使用 P02.mp4、P03.mkv 等文件名；每个有可靠定位的 P 输出独立路线。支持宝箱、冰神瞳、影生翼滴、纽扣、枪械蓝图、摩拉堆、玉帛、调查与其他，并支持人工标注影域。校对器中“导入系列”可同时选择清单和路线。按 P 显示的是网页内的路线核对进度，不读取玩家的游戏进度或 Windows 自动标记。

## 四个区域和定位参数

校准图给出视频像素坐标。对未加黑边的 1920×1080 素材，初始估值如下。尺寸按 min(W/1920, H/1080) 缩放，小地图和拾取区靠左，编号靠右，交互区相对画面中心。校准时把同一组参数传给 calibrate 和 learn。下表不是对视频作者排版的保证。

| 参数 | 左上 X,Y,宽,高 | 调整原则 |
|---|---|---|
| --minimap | 48,30,240,240 | 正方形，准星位于中心，尽量保留地形而不含外框文字 |
| --counter | 1724,134,144,56 | 只框当前编号；总数、斜线和计时器需排除 |
| --prompt | 1120,504,300,120 | 交互栏左侧的亮色 F 键帽和附近文字 |
| --loot | 56,440,300,200 | 左侧奖励图标及同一行的文字 |

后三项可用 `off` 禁用。带黑边、裁切、剪辑、超宽屏、移动端或 UI 缩放变化时手动指定；更换相机比例或小地图旋转设置的片段应分别处理。

~~~powershell
py -3.11 -m learner calibrate guide.mp4 --at 10 --minimap 48,30,240,240 --counter 1712,126,100,58 -o checked.png
py -3.11 -m learner learn guide.mp4 --map demo.gmap --core build\bin\gtrack_core.dll --minimap 48,30,240,240 --counter 1712,126,100,58 --scale 1 --rotation 0 --layer -1 --epsilon 1.5 --hwaccel auto -o checked.groute
~~~

- `--scale` 为每个小地图像素对应的原图像素数；`--rotation` 为从小地图转向原图的固定顺时针角。最新版核心也接受 `--rotation auto` 自动估计旋转（较慢，旧核心可能不支持）；优先使用固定朝北。`--layer -1` 允许在所有图层重定位，或给出从零开始的图层编号。已知起点时可用 `--seed X,Y,LAYER`。
- 默认 4 Hz，支持 1–30 Hz。`--hwaccel auto` 交给 FFmpeg 自选，**不等于已启用硬解**；可指定 cuda、qsv、d3d11va、dxva2、vaapi、videotoolbox 或 none。硬件路径报错时从头以 CPU 重解并跳过已经发出的采样，避免时间重复。解码顺序按原始像素，不自动应用视频旋转元数据。
- 画面超过 93% 为近黑/近白时断段并重置原生跟踪器。图层变化、可靠采样间隔超过 `--max-gap 1.5` 秒或单步跳过 `--max-jump 100` 原图像素时也断段。`--min-score 0.45` 以下、丢失或纯预测结果均不进入路线。失锁时 `--relocalize-interval 0.75` 限制全局搜索频率。全片无可靠坐标会明确报错；指定了 NDJSON 时仍可检查原因。
- 分段 Douglas–Peucker 抽稀，`--epsilon` 默认 1.5 原图像素，0 保留全部采样。保留端点和事件对应的路径点；不会跨段或跨层连线。
- `--telemetry` 输出每个采样的时间和状态（black / white / weak / lost / local / global），有效样本还带坐标、匹配分数、朝向、缩放、编号、交互和拾取证据。R1 对 ABI v1 可选符号 gt_view_yaw 做运行时检测。角色箭头 heading 与相机视野 view_yaw 分开，后者按地图正北顺时针计度，伴随 view_yaw_confidence。旧 DLL、缺失、非有限角度或无有效置信度时返回 null 和 0；不借用上帧、预测值或角色朝向。视野是视觉估计，可能误检。它仅进入遥测，不修改 v1 路线坐标或 C 结构体。跟踪率低时先检查裁剪、比例、旋转和底图，不建议直接降低分数门槛。

## 视频、字幕与语音

本地视频默认无网络访问。自动识别同名 .zh.srt、.srt、.zh.vtt、.vtt，也可指定 `--subtitles`（UTF-8 SRT / VTT、B 站 CC JSON 的 body 数组或 Whisper JSON 的 segments 数组）。`--no-subtitles` 关闭自动选取。`--chapters chapters.json` 接受 [{"start_time":0,"end_time":60,"title":"第一段"}] 或含 chapters 键的对象。未指定时读取下载元数据或容器章节。章节是辅助上下文，不会只因字幕提及宝箱就创建点。

B 站导入使用可选的 [yt-dlp](https://github.com/yt-dlp/yt-dlp)；仅当视频为公开内容、平台允许且你有下载和处理授权时才使用。以下编号用于演示命令格式，不代表已测试该视频。

~~~powershell
py -3.11 -m pip install "./learner[bili]"
py -3.11 -m learner bili-url BV1ab4y1X7zz
py -3.11 -m learner learn "https://www.bilibili.com/video/BV1ab4y1X7zz/?p=2" --allow-public-download --map demo.gmap --core build\bin\gtrack_core.dll -o public.groute
~~~

- `bili-url` 只做本地解析。只允许 BV 号或 B 站视频直链；默认取第一分 P，可显式传 ?p=N。忽略推广参数，不接受短链、任意站点、账号 Cookie 或登录参数。不配置下载授权开关则不发起联网。只尝试公开视频、可用 CC / 自动字幕和章节；遇到限制请改用自己的本地录屏。真实分 P 标题可由随包分页表解析；这不是实录下载、解码或坐标识别验收。网络导入与平台接口可用性有关，CC/AI 字幕也可能根本不公开。
- 若允许在自己的电脑上运行本地语音识别，安装 `python -m pip install "./learner[speech]"`，附加 `--speech-model D:\models\whisper-ct2 --language zh`。须预先准备可用的本地 faster-whisper CTranslate2 模型目录（至少有 model.bin 和 tokenizer.json）；以 CPU int8 和 local_files_only 运行，不附带模型，不自动下载，不发送音频。未提供模型时不会自行启用语音转写。模型推理精度未在本次合成测试中验证；也可直接导入自己已转写的 Whisper JSON。

## 事件证据与人工校对

1. 内建 OCR 按亮色数字分割、字体模板对齐；连续两次稳定识别的 N→N+1 为编号证据。可用 `--digit-font path.ttf` 增补同款授权字体，或 `--ocr tesseract` 使用 PATH 中的 Tesseract 与 eng 字库。默认不是为某位作者训练的模型。
2. 图像探针寻找浅色深字 F 键帽消失，以及其前 0.4 秒至后 2 秒出现的「奖励图标 + 字形行」。这是形状证据，不等价于读到原石。若安装对应语言包，`--loot-language chi_sim+eng` 可进一步要求 Tesseract 同时读出奖励关键词。还可用 `--prompt-template`、`--loot-template` 指定对应完整 ROI 的正例小图做归一化相似度判断。视觉误报和漏报仍须人工校对。
3. 单个可靠编号跳变或一组交互＋拾取形成候选；同段 1.6 秒内的互补信号合并。`--strict` 要求两类证据同时存在。附近字幕/语音中的宝箱、神瞳、仙灵、挑战、火把、方碑、调查等关键词生成简短提示，章节标题仅作兜底。confidence 是证据排序分数，不是经真实视频标定的概率。零候选但有可靠轨迹时仍可导出并人工补录。
4. 默认使用**同段最靠近事件前 2 秒**的真实采样帧生成 480×270 WebP，非 16:9 使用补边；段首不足 2 秒时取该段最近可用帧，绝不从上一个传送段取图。实际时间记录在 thumbnail_t。每秒最多缓存约 8 张预览帧，与完整视频时长无关。
5. 在浏览器打开 `learner/groute_learner/reviewer.html` 导入 .groute，或 `python -m learner review demo.groute -o review.html` 生成已内嵌路线的单文件。可按层检查、滚轮缩放、拖动平移或移动点、编辑坐标／时间／类型／提示、补录、删除或撤销。表单先点「保存并核对」，再点「导出 .groute」。浏览器生成 reviewed.groute；修改不会写回原文件。用 validate 核对后再交给伴侣端。修改事件时间不会重新抓取缩略图。坐标图只显示来源轨迹，不加载地图纹理。

## 荒泷派摸箱工作台 · Itto Edition

打开本地 reviewer.html 或已嵌入路线的 review.html 即可使用。顶部在「荒泷一斗萌系」和「暗夜极简」间切换。切换不会提交或抹掉表单，也不清除撤销记录。浏览器允许时只记住主题名；路线、缩略图和改动不进本地存储，刷新前须导出。可点选文件或直接拖入。鬼兜虫表示全部收集点的校对进度，不是游戏内的收集进度。圆点待核对，菱形已核对。「下一处待核对」只在当前可见地图层内查找。

- 拖动收集点会清除它的已核对标记。点「保存并核对」后再导出；修改路径点不计入收集进度。页面最多保留 25 步撤销。Ctrl/⌘+S 导出，焦点不在输入框时 Ctrl/⌘+Z 撤销，Esc 退出补录。
- 牛角、阿丑和鬼兜虫是文件内原创 SVG。无外部资源、字体、脚本依赖或网络调用。CSP 将两段脚本和一段样式按 SHA-256 固定，图片仅允许当前页面创建的 blob URL。内嵌路线以 Base64 放在惰性 template 中，不参与脚本哈希。更改脚本或样式后，先审核差异，再用下列命令更新哈希并测试。日常运行无须 Python 或浏览器扩展。

~~~powershell
py -3.11 tests\r1_learner_csp.py --write
py -3.11 tests\r1_learner_csp.py
py -3.11 tests\r1_learner_reviewer.py .\sample-lossless --chromium "C:\path\to\chromium.exe"
~~~

最后一条使用本文下方生成的合成样本和另外安装的 Playwright。它启动独立的离线 Chromium，实际导入、改动、拖拽、撤销、下载后重新导入，并调用 Python 验证地图摘要。测试还覆盖损坏文件、脚本注入及 320 至 1280 像素的八种视口。

## 合成拾取门控实验

[R2 模型卡与复现命令](models/r2/README.md) 说明如何从 RGB 图块训练、量化，检查 Python/C++ 一致性，并分别复跑两种留出集与时序实验。这个小模型服务于桌面端的候选判定，不替换离线学习器原有的编号、字幕、奖励文字或几何探针。旧 R1 模型在 72 个挑战正例中只识别 23 个；R2 全类型新冬季回放仍未满足整体事件误报目标。**不能依赖它自动核销全部收集点**。请保留人工复核。

## 文件与测试

- `groute_learner/bilibili.py`：本地与公开输入；`video_pipeline.py`：FFmpeg；`gtrack_binding.py`：C ABI；`yingyueyue_parser.py`：视觉探针；`captions.py`：字幕与本地 ASR；`motion.py`：切段、融合、抽稀；`pipeline.py`：编排；`groute_io.py`：安全归档；`cli.py`：命令行。
- [v1 JSON Schema](../docs/groute-v1.schema.json)。不解压到磁盘。仅支持本项目的简单 ZIP_STORED 容器：首项 route.json，其他仅限 thumbs/安全编号.webp；最多 4097 项、总计 128 MiB、JSON 8 MiB、单图 512 KiB，禁用加密、压缩、ZIP64、额外字段和分卷。命令行读取会核对 CRC、成员名、JSON、引用一致性和 WebP 尺寸。浏览器读取不受信任文本时用 textContent；仍只应运行来自可信来源的 HTML 和本地动态库。

~~~powershell
py -3.11 -m unittest discover -s learner\tests -v
py -3.11 tests\e2e\run.py --bin build\bin --output .\sample-lossless
py -3.11 tests\e2e\run.py --bin build\bin --output .\sample-lossy --lossy --hwaccel cuda
~~~

回归需要新建或空的输出目录。会生成两层原创地图、64 帧合成 HUD 视频、字幕和章节，再实际运行 gmap-build、FFmpeg、动态库、学习和校验 CLI。真值只在提取结束后比对；没有把坐标、编号或事件注入学习器。可选的浏览器回归使用已安装的 Playwright 与 Chromium：

~~~powershell
python tests\e2e\reviewer_smoke.py .\sample-lossless --chromium "C:\path\to\chromium.exe"
~~~

合成回归不代表真实游戏、真实视频作者、线上下载、不同显卡硬解或任意 HUD 的准确率与性能。真机验收应先看个人录屏的误检、漏检、跟踪覆盖率及地图配准误差。

**原生句柄生命周期：** 每个 Tracker 只有一个处理线程。track 只返回实测坐标；predict 仅供独立预览。较新 ABI v1 的 seed_pose 和 cancel 为可选扩展，旧版缺失时明确报 NotImplementedError。只有 cancel 可以与 track 并发，取消是终止操作；等待处理线程退出后才能 close，恢复需重新打开。
