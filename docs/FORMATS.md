# 本地文件格式（v1）

## 坐标和时间

所有图层共享尺寸、原点和标定比例。位置是第 0 层地图源图像坐标（左上角原点，+x 向右，+y 向下），即便处于地下层也不使用另一套像素尺度。图层编号从 0 开始。朝向以北为 0°、顺时针增加；在没有可靠箭头时，核心 API 可返回不可用。t 是从视频开头计的秒数，不是帧号。传送/失去定位/切层后另开 segment；绘制路径不得跨越 segment、layer 或不同影域标记。

## GMAP

小端序，64 字节头，紧接每图层 4 个从粗细关系明确定义的 32 字节索引记录（层优先；同一层图中 level 0 为原尺寸，此后每级约减半）。头包括魔数、版本、源图尺寸、层数、瓦片大小、每米源像素数、文件长度、索引完整性值。每 tile 存 4 字节校验值、128×128 灰度和 128×128 预计算梯度，无外部压缩库。索引记录有该级尺寸、瓦片格数、文件偏移与字节长度。超出实际图边缘的瓦片填入最邻近的图像边缘值。

由 `gmap-build` 生成：PNG、BMP、二进制 PPM/PGM。各输入图必须同尺寸、预对齐；按命令行顺序给 layer 编号。每米像素数应从已知游戏内距离校准。C++ 引擎只读文件；磁盘映射后校验索引，读到的瓦片校验后进入 9 槽缓存。不要原地改写正在映射的文件，应生成新文件再替换。

## GROUTE

单文件 ZIP_STORED。第一个条目必须是 UTF-8 的 route.json，其他条目是扁平的 thumbs/<ID>.webp。不能有绝对路径、上级路径、重复条目、加密或 ZIP64。允许所有包只有路线文本，不带图卡。运行时按需读取预览，核对 CRC、WebP 静态帧和尺寸上限。校对器导出仍保留其中可用的参考图。

- `format_version`: 1
- `map`: map.gmap 的便携文件名（只写文件名）
- `map_sha256`: 可选，地图文件 SHA-256（64 个小写十六进制字符）；学习端默认记录。运行端首次加载校验，不在跟踪循环计算哈希。
- `waypoints`: `[{x,y,layer,segment,t}]`。路径点和收集点可带 `realm:"shadow_realm"`、可选 `realm_index:1..5`；缺省表示未标记，不从标题位置猜测。数值 layer 仍是地图几何图层。
- `points`: 路线点，含上面五个字段，加 `id,kind,hint,thumbnail`；thumbnail 为空或为包内 WebP 路径。kind 取 chest、oculus、wingdrop、button、blueprint、mora、spincrystal、investigate 或 other。旧版四类仍可读。
- `title,source,stats` 与点的置信度/证据字段可选，不参与坐标定位。未知可选字段不改变上述含义。

上限：4097 个 ZIP 条目、8 MiB JSON、每张图 512 KiB、归档实体内容共 128 MiB、50000 个路径点、4096 个路线点。用 groute-check 同时验证 map 文件名、可选 SHA、layer 和范围；JSON Schema 只是其中一部分，不能检查 ZIP/CRC 或实际地图边界。

## 进度

状态 0 待完成、1 完成、2 跳过。以 route.json 的 SHA-256 隔离路线版本，不把更新前的不同路线误用为同一份进度。Windows 优先动态使用系统 winsqlite3.dll，Linux 检查工具使用系统 libsqlite3.so.0，启用 WAL。缺少系统 SQLite 时则使用同目录原子替换的按路线 JSON。不会从网络加载存储组件。

## 系列清单（R2）

路线可加 `series:{bvid,part}`。点位候选 `label` 与人工确认的 `collection_id` 独立；标题的编号不自动写入。系列清单和路线语义详见 [SERIES.md](SERIES.md) 与 [series-v1.schema.json](series-v1.schema.json)。
