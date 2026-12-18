# 第 1 轮验收口径

## Windows 运行证据与交叉构建分开

交叉构建确认的是 Windows x64 的编译、链接与导入表，不确认捕获设备、游戏帧时间、原生 UI 的像素效果或运行开销。第 2 轮优先用最小矩阵启动，而非把各配置全部勾为“兼容”：

| 第一批 | 必测 |
|---|---|
| Win10 1903+、1080p SDR | WGC 正常路径，实际 ROI、外部叠加鼠标穿透、手动标记与撤销 |
| Win11 HDR、混合 DPI | 跨屏、缩放、窗口尺寸变化与 Alt+Tab；记录实际像素格式和色阶 |
| 核显+独显、4K 或超宽屏 | 按输出适配器 LUID 建图，实际执行 WGC / DXGI / GDI 及明确回退恢复 |

将 Windows 版本、显卡/驱动、输出适配器 LUID、捕获 API、交换链格式、回退原因、前台有效帧率和每帧三个 ROI 实际执行的拷贝/字节数纳入日志，并单独记录 DXGI 和 GDI 的限制。经典 [Desktop Duplication](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/desktop-dup-api) 给出 BGRA8；[DuplicateOutput1](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_5/nf-dxgi1_5-idxgioutput5-duplicateoutput1) 可协商高色格式，且设备须由输出关联的适配器创建；不因此推断当前实现已经采用 DuplicateOutput1。[Windows Graphics Capture](https://learn.microsoft.com/en-us/windows/apps/develop/media-authoring-processing/screen-capture) 的 HDR 路径需核验实际格式与色调映射。

## 计时与拾取验收

1. 在同一采样/显示条件对比伴侣关闭、伴侣开启但隐藏叠加及完整叠加。用带帧号的独立 Windows 测试窗口回放台词、任务圈、旧拾取条、短闪烁及传送。分开记录事件变化、捕获帧可用、结果就绪、实际呈现；不能把 DirectComposition 提交事件视为已显示。可用 [PresentMon](https://github.com/GameTechDev/PresentMon/blob/main/README-ConsoleApplication.md) 记录对应的可见呈现与基线游戏帧时间。
2. 连续真实有效采样率若为 6–8 Hz，均匀到达的事件 p95 仅等待采样即约 119–158 ms；将 GPU 拷贝减到一路并不会自动改变这个上限的适用条件。实际对照测试报告有效新帧、漏捕率、p50/p95/p99、工作集和私有提交量，并注明 CPU 的分母。统计延迟不能悄悄丢弃漏捕事件。WGC 的 [SystemRelativeTime](https://learn.microsoft.com/en-us/uwp/api/windows.graphics.capture.direct3d11captureframe?view=winrt-26100) 在 QPC 时域中表示合成渲染时间，不是事件发生或屏幕可见时间。
3. INT8 合成调参只验证接口和受控分布。真人视频留出集应按视频作者/章节隔离，不将相邻帧拆入训练、测试；用标注的开箱、神瞳、调查和花草/NPC/旧拾取条计算事件级精确率、召回率、每小时误报和重复写入率。默认手动确认，直到真数据达到可接受的自动阈值。
