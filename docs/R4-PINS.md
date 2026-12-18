# R4 已配准点位辅助学习

点位表不是录像，也不能替代地图。它只帮助对齐**已经从录像观察到的候选**。没有录像或没有可靠定位时，不会凭标题、点位或攻略时间表生成宝箱、路径、截图、编号或完成记录。

## 使用

需要使用者有权处理的本地录像、对应的 GMAP v1 地图和已配准的 JSON 点位表。没有点位表时可以留空，走原来的录像学习流程。程序不内置或自动抓取米游社数据，也不能替你确认一个来源是否官方。

- 首页进入「高级设置 → 学习本地录像」，选择视频夹、学习地图及可选点位表。核实地图比例、图层和采集框后开始。新学习默认截取最接近事件的实际缓冲帧。
- 既有 .groute 或系列可用 snap-pins 生成**新副本**。输入文件、原时间、图层、路线、WebP 文件及缩略图时间不改写。系列输出目录不包含地图副本，仍需保留原地图。
- 一次把需要联合去重的分 P 全部传入同一批。不同批次、不同输出目录之间没有共享点位占用状态。每次重做请从原始未吸附路线开始。
- 最终逐点校对。尚未配到的点位不代表漏收，已吸附的也不代表已经收集。

示例命令（Windows 便携包请从程序目录调用 runtime-python\python.exe 替代 python）：

    python -m learner learn-series --videos videos --parts 2-29 --map atlas.gmap --core gtrack_core.dll --pins calibrated.json --event-thumbnails -o learned
    python -m learner learn P02.mp4 --map atlas.gmap --core gtrack_core.dll --pins calibrated.json --event-thumbnails -o P02.groute
    python -m learner snap-pins learned-original/series.json --map atlas.gmap --pins calibrated.json -o aligned
    python -m learner snap-pins P02-original.groute --map atlas.gmap --pins calibrated.json -o P02-aligned.groute
    python -m learner validate aligned/series.json --map atlas.gmap

--event-thumbnails 选择最接近事件的缓存帧，仍须检查画面是否拍到了开箱；CLI 不加此选项时沿用约提前两秒的参考图。t 是视频解码采样时间，thumbnail_t 是实际选中的图像采样时间，二者可能不同。--no-thumbnails 则不输出图片。以上选项不能用于事后改造原图。

## 表格格式

下列是**结构示例**，不是官方点位；占位摘要必须替换为实际地图文件的小写 SHA-256。map 只写文件名。输入为本地 UTF-8 JSON，≤32 MiB，1 至 120,000 行点位，每个对象只接受下列字段。

~~~json
{
  "format_version": 1,
  "map": "atlas.gmap",
  "map_sha256": "0000000000000000000000000000000000000000000000000000000000000000",
  "coordinate_system": "gmap_pixels",
  "source": "本地已核对的示例，非真实坐标",
  "pins": [
    {"id":"c001","kind":"chest","x":200.5,"y":102.4,"layer":0},
    {"id":"o029","kind":"oculus","x":321.2,"y":285.1,"layer":1},
    {"id":"w019","kind":"wingdrop","x":118.0,"y":182.0,"layer":0},
    {"id":"s003","kind":"shrine","x":290,"y":285,"layer":0},
    {"id":"t008","kind":"teleport","x":320,"y":100,"layer":0}
  ]
}
~~~

- gmap_pixels 表示已校准到地图像素，左上为原点，x 向右、y 向下。必须满足 0 ≤ x < 宽，0 ≤ y < 高，图层号从 0 开始。不能把其他地图的原点、投影、比例或层号直接套用。
- 若原始点与地图间确实是仿射关系，可用 coordinate_system 取值 affine，并在顶层加入 controls。每行为 [原 x, 原 y, 地图 x, 地图 y]。前三个分布良好、不共线的控制点确定变换；至少再提供一个不同点独立检验，所有检验误差必须 ≤2 地图像素。最多 256 行。不代表局部变形或控制区之外的误差也有保证。不同投影、分层坐标系请先分开配准。比如一个纯演示翻转缩放：

    [[0,0,10,390],[100,0,210,390],[0,100,10,190],[100,100,210,190]]

- source 为可选的来源描述，不作联网请求或真实性认证。每个 id 只允许字母、数字、下划线和连字符，最长 96 字符。同类同层同域同坐标的多条记录或重复 id 需先核查合并，不能任意择一。不同采集物若共用一种类型与坐标，先补足图层、影域等区别再入表。
- kind 支持 chest 宝箱、oculus 神瞳、wingdrop 影生翼滴、button 纽扣、blueprint 蓝图、mora 摩拉、spincrystal 玉帛、investigate 调查、shrine 地灵龛、teleport 传送锚点。仅在已观测宝箱的提示明确为地灵龛或该路线标题以地灵龛开头时匹配 shrine；不会另造一个宝箱。teleport 仅可在已观测路径段起点记录附近锚点候选，不推断传送或解锁，不改写路径。
- 影域点另带 "realm":"shadow_realm" 和可选的 "realm_index":1 至 5，必须与实录候选逐项一致，未标影域不跨域吸附。
- 若点表属于指定系列，顶层可加 "bvid":"BV1BMgj6MEz4"。该模式下的点可选加 "part":2 限定分 P，另可加 "t":143.25 限定这段视频内的秒数。系列的带时间点必须同时有 bvid、part；普通不含视频时间的点表不必加这些字段。真正独立、没有系列身份的单段录像可单独用 t。不要给没有时间的点猜造时间。

## 匹配、输出及边界

只考虑带有计数器 +1 或“交互提示消失且出现奖励行”证据的未审候选。事件与点位先按地图名、摘要、图层、影域、类别、可选分 P 过滤。然后检查同一连续路径段中的实测轨迹点。默认半径 r=6 米（按 GMAP 每米像素换算），时间窗 w=1.5 秒。观测坐标与候选点的距离、支持轨迹点与候选点的距离均不能超过 r；轨迹时间与事件时间之差不能超过 w。若点自带视频时间，亦须在事件的 w 以内。

对每条允许的边，记 d 为事件距点位的距离除以 r，u 为点表时间与事件时间之差除以 w（无时间时为 0）。对同段每个支持样本，记 d_s、v_s 分别为其到点位的归一化距离和到事件的归一化时间差。代价为

    0.60 d² + 0.25 min_s(d_s² + v_s²) + 0.15 u²

每个候选可用 0.88 代价拒绝匹配。分连通分量作一对一最小代价分配，再逐条禁止选中边重算；替代总成本增加不足或等于 0.025 时放弃有歧义的边。任一侧超过 32 个顶点的密集分量保留原状等待人工校对。可调参数 --pin-radius-m、--pin-window-s 和 --pin-margin。混乱或过大的输入可能被拒绝，应缩小区域、校准误差或时窗后重试。代价不是概率，不能作为实机准确率。

输出 route.json 的 pin_snap 记录表格摘要、参数和核销计数；点位的 pin_match 保留原坐标、匹配 ID、支持时间、偏移米数、代价。未配对的原始观测不删除。人审过的点不会自动移动；吸附不改 collection_id、label、reviewed，也不会用官方点表 ID 冒充攻略编号。nearby_anchor 只在已有路径点上记录候选。核对时仍需留意漏检、错类、相邻同类与剪辑跳段。

复验：

    python -B -m unittest learner.tests.test_r4_pins
    python -B tests/r4_pin_scale.py
    python -B tests/r4_pins_e2e.py --bin <Linux构建的bin目录> --fixture <tests/r2_series_e2e.py生成的目录>

规模测试是人工生成的 90,000 条栅格点和 500 个已知事件，验证容量和程序行为，不是官方点表或实际影月月视频的召回率。

