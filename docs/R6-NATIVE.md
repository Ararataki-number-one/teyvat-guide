# R6 原生端：复测与边界

## 自动标记默认关闭

正式 V3 包核对了 P02 的一个定位锚点，不代表 28 集、436 个目标已逐个核对，也不代表已在游戏里验证自动标记。即使旧版 `config.json` 保存的是 `all`，直接启动本版本也不会因此自动标记。玩家可在托盘选择本次模式，或显式传入 `--auto-mark-mode core` / `--auto-mark-mode all`。换包时不携带本次选择。旧简写 `--auto-mark` 不作为 V3 授权。演示及 R5 待核对路线仍禁用自动标记。

原生端把“允许玩家选择”与“本次已经开启”分开。要让该系列可选，需同时满足：

- `review_status=anchor_verified_v3`、`evidence=v3_supplied_video_routes_anchor_checked`、`auto_mark_allowed=true`、`auto_mark_requires_opt_in=true`。标记为 `reviewed` 也不能绕过下列校验。
- 系列 BV、地图名、地图实测 SHA-256 和清单声明匹配；默认尺度为 1.43。P01、P30、P31 保持元数据，P02–P29 均通过路线、坐标和图层校验。
- 按 P02 至 P29 排列各 ZIP 内 `route.json` 的小写十六进制 SHA-256，将其直接拼接成 ASCII 字符串，再取 SHA-256，必须等于 `a092fca18784f7b5e9a00c3563baf2626995063c5fa93574234d4aba366b169c`。这校验的是路线内容，既不替代整包哈希，也不是作者签名。

负控：单独更改 P29 的一个提示，并重新打包成有效 ZIP。通过系列入口或直接指定 P02，仍可列出 28 集、436 点，但原生端拒绝自动标记资格。读取状态不创建进度库。

## 定位改动

1. BGRA 解包逐行同步计算亮度和候选行。只有整行均低于 224 时，才跳过该行的白图标中心扫描；相邻行、暗侧探测、膨胀范围和抽样步长都不变。
2. AVX2 在独立编译单元处理每组 16 像素。青箭头按源图坐标逐像素区分中心弱青与外围饱和青。灰度、RGB/BGR、标量回退及 SIMD 尾部使用相同判据。普通与缩放/旋转路径均覆盖。
3. 必须存在两个中心支撑像素，才继续估计青箭头方向。白箭头常用整数偏移缓存原有角度分箱。精修三行共享系数广播，每行保留原样本累加次序。
4. 同图层、相同尺寸的小幅局部移动复用灰度和梯度交集。新进入的两条边仍交给原始地图读取器校验；大跳、切层或尺寸变化则整块读取。更新前使旧缓存标签失效。未更改定位阈值、歧义判定、搜索半径、基准输入、计时器或分位数定义。

## 复现命令（Linux x86-64）

在源码根目录执行。将 `DATA` 指向本机已校验的 V3 数据目录；只跑源码自带测试可省略两个数据目录参数，不会自动下载地图。

```sh
set -eu
DATA="$PWD/data/snezhnaya_7_0"
for arch in ON OFF; do
    dir="build-r6-$arch"
    cmake -S . -B "$dir" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
        -DGT_ENABLE_AVX2="$arch" \
        -DGT_R5_FULL_MAP="$DATA/snezhnaya_7_0.gmap" -DGT_R6_V3_DIR="$DATA"
    cmake --build "$dir" -j 3
    ctest --test-dir "$dir" --output-on-failure
done
```

- `core-r6-mask-parity`：672 组独立全图标量参考对照，包含随机亮行、边界值、奇数步长、青色中心和 2048 像素边界；另有 108 次地图平移与完整读取逐字节比对。在支持 AVX2 的启用构建上，再对 16,777,216 种 RGB 颜色逐一验证三种判据，覆盖 2,184 组行尾测试，并比对三行精修与单行结果。
- `runtime-r6`：托盘文案、卡片边界、旧设置、显式选择、跳过、F7 顺序与重启恢复；`runtime-r6-v3` 额外检查完整 V3、缺失 P29、过期证据和伪造审核状态。
- 真实图回归取自同一帧的两种裁剪。尺度 1.65、固定北向、无位置先验时，补丁图与全图的两种误差均为 0.76922 / 0.78360 px。16 个既定负控均未锁定。白色宝箱提示和玫红拾取为静态视觉证据；冻结回放 72+120 次正确触发、576 个负例未误标，属于合成时序测试。

### 坐标逐字节对照（不计时）

`R5BIN` 必须指向用同一工具链生成的 R5 Release AVX2 库目录。此工具只对照行为，不改动计时基准。

```sh
set -eu
: "${R5BIN:?set R5BIN to the R5 Release bin directory}"
dir=build-r6-ON
g++ -O3 -DNDEBUG -std=c++20 -Icore/tests core/tests/r6_pose_stream.cpp \
    "$dir/libgt_writer.a" "$dir/libgt_engine.a" -L"$dir/bin" -lgtrack_core -o "$dir/pose-stream"
LD_LIBRARY_PATH="$R5BIN" "$dir/pose-stream" > "$dir/r5.dat"
LD_LIBRARY_PATH="$dir/bin" "$dir/pose-stream" > "$dir/r6.dat"
test "$(wc -c < "$dir/r6.dat")" -eq 216000
cmp "$dir/r5.dat" "$dir/r6.dat"
sha256sum "$dir/r5.dat" "$dir/r6.dat"
```

固定 10 帧预热，再连续取 3,000 帧，逐帧写出 56 字节 `gt_pose`、8 字节视角和 8 字节置信度。本次 GCC 14.2、Linux x86-64、AVX2 两份输出的 SHA-256 均为 `256ec015b1698c69b00be8e2213adbac789f413ac2332d86d3241cb3b186bf69`。这个哈希不能跨工具链代替同机比对。

### 计时

```sh
: "${CPU:?set CPU to one available logical CPU}"
taskset -c "$CPU" "$R5BIN/gtrack-bench" 3000
taskset -c "$CPU" build-r6-ON/bin/gtrack-bench 3000
taskset -c "$CPU" build-r6-ON/bin/gtrack-winter 1000
```

使用同一逻辑核、同一 Release 配置；交替先后顺序并保留所有正式测次。上面的计时是跟踪调用的墙钟时间，不是 CPU 时间。共享环境中的抢占会计入 p99，不能剔除尖峰或挑最快一轮当达标依据。独立的姿态比对不作为耗时数据。

## Windows 静态检查与待实机项目

MinGW-w64 交叉构建 `TeyvatGuide.exe`、`gtrack_core.dll`、`gmap-build.exe`、`groute-check.exe`、`tg-series-check.exe` 和 `player_start.exe`。静态检查覆盖 PE32+ x64、子系统、直接导入、核心库 14 个公开导出、启动器资源和新版中文提示。交叉编译和 PE 检查不能证明 Windows 上已运行。

仍需在 Windows 桌面验证：启动时游戏不在前台只显示一次含实际 P 号的通知；切回游戏后检查 100% / 150% / 200% DPI 及跨屏缩放；确认缩略卡不越界、清完后出现星星眼、F7 按顺序跳过不可用或已完成的分集，重启恢复所选 P；全部可用分集完成后不再提示 F7。最后检查采集后端、透明层、托盘、热键冲突与实际游玩中的误标情况。

