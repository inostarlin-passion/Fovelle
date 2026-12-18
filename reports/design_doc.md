# macOS 触控板平移掉帧修复设计

基线为 3e61f42。依据用户提供的 20261218-2135 分析稿及本机复测，目标是降低持续平移错过合成截止点的概率，消除动态 HDR 编码对输入线程的同步等待，并能从测试结果辨别缺样和画面未变化。旧版一次 120 Hz HDR 运行中输入最长间隔小于 8.4 ms，屏幕变化最长约 25 ms，逐步几何均正确。这个观测不能唯一定位物理漏帧。

## 检索和调用图

从本地监听器沿调用、信号、定时器和回调边向前遍历，再从 changedFrameTimes 逆向追到 SCStream 的过滤条件。核对 render 的提前返回和异步任务的资源所有者。

```mermaid
graph TD
  A[CocoaTrackpad handle / Qt wheel] --> B[trackpadPan]
  B --> C[panFromInput]
  C --> D[QVComparison pan]
  D --> E[moveForPan]
  C --> E
  E --> F[ScrollHelper move]
  F -->|valueChanged 或小数补偿| G[requestHDRRendererUpdate]
  F --> H[Qt 位图或矢量重绘]
  E --> I[submitInteractionGeometry]
  G -->|合并零定时器| I
  I --> J[updateHDRRenderer / render]
  J --> K[SDR tile transform]
  J --> L[持久 HDR transform]
  J -->|亮度过渡或无缓存| M[CAMetalDisplayLink / recovery]
  M --> N[renderToDrawable / CI / Metal]
  N --> O[scheduled / completed / presented]
  O -->|亮度稳定| L
  H -->|macOS 背板| P[Core Animation]
  K --> P
  L --> P
  N --> P
  P --> Q[WindowServer]
  Q --> R[ScreenCaptureKit 样本与区域哈希]
  Q --> S[屏幕]
```

对图中的 24 条边做广度优先遍历，输入可达全部 19 个节点。从屏幕采样逆向可达 18 个节点，无法回溯到物理屏幕。两者共享上游，独立验证仍有必要。

由 [AppKit 显示链路](https://developer.apple.com/videos/play/wwdc2023/10054/) 查到 [周期计算](https://developer.apple.com/documentation/quartzcore/cadisplaylink/duration) 和 [频率偏好](https://developer.apple.com/documentation/quartzcore/cadisplaylink/preferredframeraterange)。再由 [Metal 截止点](https://developer.apple.com/documentation/quartzcore/cametaldisplaylink/update/targettimestamp) 追到 [命令缓冲区呈现顺序](https://developer.apple.com/documentation/metal/mtlcommandbuffer/present%28_%3A%29) 和 [异步队列](https://developer.apple.com/documentation/dispatch/dispatch_async)。[屏幕时间](https://developer.apple.com/documentation/screencapturekit/scstreamframeinfo/displaytime) 属于 WindowServer，[idle](https://developer.apple.com/documentation/screencapturekit/scframestatus/idle) 需与完整样本分开统计。

## 方案及正确性论证

1. 保持首动、连续运动和惯性每步立即写入最终几何。两个轴和余量沿用原有累计与限位，未触边时每步 B' + r' = B + r + d。没有新定时器持有旧位置，因此任意事件前缀保留原位移，停止后不会递推。保留比较、方向、Qt 旁路、矢量精修和全部采样策略。对已经由显示回调驱动的输入再等一次回调会增加延迟，当前证据不足以采用这种调度。
2. 持久 HDR 首次安装内容时设置源尺寸、原点和锚点。后续几何只更新仿射变换，视口背景随容器调整。源尺寸只在替换表面时改变，锚点恒为零，故任一点映射仍为同一个 Ax + t。沿用禁用隐式动画的事务，像 SDR 一样在写入后确认几何代际，首显交接单独保留。稳定交互复用显示信息，由原有 100 ms 监视器跟进 HDR 亮度与屏幕变化。切换、非交互和亮度过渡仍走完整路径。减少逐事件 AppKit 查询和事务工作，为系统合成留出时间。
3. 动态路径在主线程校验、取 drawable、构造不可变 CI 图并占用在途名额。将编码、按序呈现与提交放入高优先级串行队列。工作块持有图、纹理相关资源、颜色空间和本代计数，不读取视图或裸 renderer。换图后旧任务不能修改新代诊断，已提交帧仍由原有代际和图层校验控制揭示。完成回调释放名额。HDR 上限仍为 1，满时只保存最新待绘位置，串行队列保持顺序，输入线程无需等 CI 返回。分别记录提交和调度证据，调度回调时间只能作为延迟线索。
4. 测试按输入序号记录实际回调周期、输入处理耗时和屏幕样本，退出交互后汇总。区分完整重复、idle、无中间样本。不能由抓屏缺样推断原因，也不能用事务完成证明真实显示。

## 验收边界

应用侧要求准确累计、无漏交、重复、停止漂移和额外代理绘制，人工阻塞编码时主线程仍能处理后续输入，最终几何和亮度正确，空闲停车。显示侧标出超过同期预期周期 1.5 倍的每个间隔，检查 60/120 Hz 与变化周期、处理和显示延迟分布。无可归因证据的长间隔保留为未通过项。真实手指及面板的零漏帧、端到端 P50/P95/P99 无回退需要独立实测。

## 首轮验证后的补充

旧程序的增强探针在一轮中发现 11 个带重复完整样本的长间隔，随后三轮均为零。进一步保持同一轨迹，用精确定时器改变回调至注入的偏移，检查截止点敏感性。仅当运动开始后变化样本与输入数量完全相同、逐项顺序配对的时间差非负时，输出配对时差分位数作为代理量。数量相同仍不能证明像素与序号的一一对应。工作队列还要覆盖慢编码期间换图，退役任务在进入编码和提交之前检查代际。
