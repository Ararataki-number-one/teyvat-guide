# R4 至冬路线数据发布约定（维护者）

玩家不需要执行本文步骤。当已授权的实录路线准备好后，由维护者验包并重新发行，玩家解压后直接选 P。

## 内容和验证边界

当前 R4 只有目录和三 P 合成演示时，保持 `data/snezhnaya_7_0/` 不存在。不要把目录、参考点表或合成训练样本写成“已预学路线”。右键或快捷键启动的演示与实战进度隔离。

产线数据建议采用下面的目录，文件名与路包头部一致：

```text
snezhnaya_7_0/
  series.json                # BV1BMgj6MEz4；P1–P31 元数据，P2–P29 每集真实路包
  snezhnaya_7_0.gmap         # 与所学坐标对齐的地图
  P02.groute ... P29.groute  # 收集候选、轨迹、原视频时间、可授权的观察截图
```

`series.json` 中 `map` / `map_sha256` 绑定该地图；各路包声明同一地图及本集 BV/P 身份。跟地形同一原点、分辨率、方向、楼层与影域。不同分辨率的地图不能靠改文件名通用。官方点位不能独立生成时间、截图或用户一次输入也没有做过的进度。

* 在标题已知、路线缺失时，只展示目录，禁用开始当前分集，提供独立演示。
* 实际分集存在时，Python 和 C++ 双验地图摘要、关联合规、坐标边界、数量/缺号核销和 WebP 可读性。摘要匹配不等于校准正确，更不等于全收集已实证；真人必须抽查地图、锚点和关键时刻。
* 程序不下载地图、视频或点表，不启动游戏、不接管输入。实际游戏窗口出现后等待识别，不向游戏进程注入内容。
* 仅分发有权转发的资产；如只获个人使用权限，保持用户私有资料，不公开发布。

## 自动签出安装包

```sh
python3 scripts/package_r4.py portable teyvat_guide_r4_win64_portable.zip \
  --bin /path/to/windows/bin --demo /path/to/demo --runtime-python /path/to/runtime-python \
  --player-start /path/to/player_start.exe \
  --real-data /path/to/snezhnaya_7_0 --series-check /path/to/linux/bin/tg-series-check
python3 scripts/check_r4_zip.py teyvat_guide_r4_win64_portable.zip
```

未传 `--real-data` 时只打包目录和演示。此开关要求完整主路线，不接受伪装成正式路线的演示或缺少配准资料的文件夹。
