# TeyvatGuide 第 0 轮：复测手册

## Windows 真机矩阵

每次测试记录 Windows build、GPU/驱动、游戏帧率上限、采集后端、DPI、显示分辨率、HDR、客户端区坐标和小地图设置。不得用 Linux 的核心基准推断 Windows 游戏开销。

| 组别 | 运行设置 | 需要记录 |
|---|---|---|
| 基准组 | Win10 1903+，单屏 1080p SDR，固定朝北，无边框 | 前台启动、打开路线、悬浮层位置、托盘退出、一次手动标记/撤销/重启恢复 |
| 高分组 | Win11，2K / 4K，125% / 150% DPI | 将窗口跨屏移动并缩放，核对小地图圆框与路线锚点，不以桌面左上角代替客户区坐标 |
| 宽屏组 | 16:10 / 21:9 / 32:9 | 逐个核对小地图、交互条和拾取条 ROI；失败时关闭自动标记而非写入错误进度 |
| HDR 组 | Win11 HDR 开关，主屏/副屏切换 | 色阶是否失真、选择的 DXGI 格式、捕获丢帧重建、Win10/11 是否自动退回到明确可用的后端 |
| 双卡组 | Intel/AMD 核显加独显、外接显示器 | 分别记录游戏所在显示器的 adapter LUID 和采集设备，故障测试包括显示器拔插、锁屏及恢复 |
| 长跑组 | 录制或真实路线至少 30 分钟 | CPU 时间、工作集/私有字节、丢帧、采集 ROI 字节/次、p50/p95/p99；窗口后台和游戏菜单期间分别统计 |
| 交互组 | 已知真实宝箱/神瞳、拾花/NPC/调查、高亮任务图标 | 标注真实正负样本，分别报告漏报和误报；一次触发不得写多个点；中断和撤销应可复现 |
| 比较组 | 同一游戏画质、路线与 FPS 上限，伴侣开/关交替 | 用 PresentMon 或等价工具报告样本量、平均 FPS、1% low、p95/p99 帧时间；不能从一次跑图断言零掉帧 |

官方 API 依据：[WGC 窗口捕获（1903+）](https://learn.microsoft.com/en-us/windows/win32/api/windows.graphics.capture.interop/nf-windows-graphics-capture-interop-igraphicscaptureiteminterop-createforwindow)、[WGC 系统捕获提示与同意](https://learn.microsoft.com/en-us/uwp/apps/develop/media-authoring-processing/screen-capture)、[DirectComposition 合成交换链](https://learn.microsoft.com/en-us/windows/desktop/api/dxgi1_2/nf-dxgi1_2-idxgifactory2-createswapchainforcomposition)。保留系统控制的采集提示，Windows 禁止采集的窗口不绕过限制。测试路线与实录应由用户有权使用的素材生成，不在仓库夹带游戏地图、视频或登录信息。

## 分开测三种延迟

1. **核心 L1 处理时间**：从已准备的 ROI 到定位结果。报告输入大小、搜索半径、调用数、CPU、Release/AVX2 状态、均值与百分位。排除地图构建与 I/O。
2. **已采集帧到叠加提交**：从捕获帧时间戳到定位/绘制提交。统计后端拷贝、排队、视觉处理与呈现各阶段，不能将提交时间当作屏幕实际可见。
3. **游戏事件到屏幕可见**：真实事件发生到标记出现，包含等待下一次采样。6–8 Hz 的采样周期是约 125–167 ms；60 Hz 位置外推只改善平滑度，不会让尚未采到的新事件在 15 ms 内被识别。把“<15 ms”限定为明确测试的处理链路，或者单独设计可测量的高频事件采集路径。

## 误差定义

像素误差为估计的世界地图像素与生成真值的二维欧氏距离；它不等于屏幕像素、不等于游戏内米数。报告最大值与分位数，单列定位失败。如果用合成地图，请把真实 HUD、地图旋转、不同缩放和天气的全量准确率写为待实测。
