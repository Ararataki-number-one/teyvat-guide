# R5 使用与复验

R5 发布两个小包。**Windows 二进制更新包只有六个文件**，不包含浏览器前端、地图、演示或 Python。关闭正在运行的引导后，解压到自己选定的已有便携目录中替换同名程序；不要动你的进度。只换二进制可测试 R5 原生定位和游戏内提示。要同步 R5 桌面页，在同一便携目录另覆盖 R5 源码包的 `launcher.py`、`launcher_tk.py` 与 `learner/`。R6 再交付不需要拷贝文件的完整便携版。

## 真实资料与实战质量

输入的 28 份档案通过文件、地图和坐标边界核验，不等于 28 条能保证照跑的攻略。P02 75 秒校准位置与包里邻近轨迹相差约 4180 地图像素，P02 的宝箱候选也比标题少 5 个。R5 未凭这些数字改动推测位置。启动页所显示的余量是档案中的候选点数，不代表原攻略全量。参考图片可能是观察时刻或之前的画面，并非每张都核实为开箱瞬间。未人工复核的导入内容使用待复核提示和手动试跑，不将观察候选自动记成已完成。

如果要复现完整测试版，把合法的用户供给数据放在单独目录再打包：

```sh
gmap-build --output data/snezhnaya_7_0/snezhnaya_7_0.gmap --pixels-per-meter 2.0 snezhnaya_7_0_luma.png
tg-series-check data/snezhnaya_7_0/series.json data/snezhnaya_7_0/snezhnaya_7_0.gmap
python3 scripts/package_r5.py portable r5-full-test.zip \
  --bin build-win/bin --demo demo --runtime-python runtime-python --player-start player_start.exe \
  --real-data data/snezhnaya_7_0 --series-check build/bin/tg-series-check
python3 scripts/check_r5_zip.py r5-full-test.zip
```

预置清单和 28 条路线共享同一个地图摘要，缩放默认 1.43，而本次 140/184 像素录像校准点源于 1.65 的素材。不要将两个值强行互换，也不要把这一帧结果外推到所有分辨率。源码交付不夹带原始实录、全幅亮度图、编译地图、路线档案或你的进度。源码里的 `docs/evidence/` 含逐 P 核销和 Chromium 截图；运行态截图通过隔离 Linux 探针进入，不是 Windows 游戏截图。
