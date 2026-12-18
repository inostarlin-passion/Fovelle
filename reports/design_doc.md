# 触控板平移设计

## 任务和边界

基于 5e0f403 和用户提供的《解决方案.md》，消除 AppKit 到图片坐标间可以证明的两次量化，给显示节奏问题提供可验证的证据。保留鼠标拖动、无阶段普通及高精度滚轮、捏合、双轴、惯性、自然方向、Shift、RTL、比较模式和边界行为。兼容 Retina、ProMotion、SDR、HDR、Qt 位图及矢量。保持刷新率策略、静态采样设置和矢量精修，缺少实测依据时不做预测、平滑或额外定时驱动。

## 证据与调用图

从 [Qt wheel 接口](https://doc.qt.io/qt-6/qwheelevent.html) 追到 [Qt 6.12.1 Cocoa 转换](https://github.com/qt/qtbase/blob/v6.12.1/src/plugins/platforms/cocoa/qnsview_mouse.mm#L648-L741) 和 [窗口系统派发](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/kernel/qwindowsysteminterface.cpp#L527-L532)。两轴分别取整 d 和 2d，双轴角增量皆为零的 Update 被过滤。0.4 DIP 可在派发前消失。该例为构造输入。

从 wheelEvent 广度优先遍历调用边，再沿计时器、绘制和回调核对跨事件循环的边。

```mermaid
graph TD
  A[NSEvent] --> B{精确且有阶段且命中图片}
  B -->|否或旁路| C[Qt routeWheel / processWheel]
  B -->|是| D[浮点输入]
  C --> D
  D --> E[panFromInput]
  E --> F[QVComparison::pan]
  F -->|源和联动窗| G[moveForPan]
  E --> G
  G --> H[ScrollHelper::move]
  H --> I[Qt 图片项位置与视口更新]
  H --> J[requestHDRRendererUpdate]
  G --> K[submitInteractionGeometry]
  J --> K
  K --> L[updateHDRRenderer / render]
  L --> M[持久 SDR 或 HDR 图层变换]
  L --> N[最新待绘几何]
  N --> O[CAMetalDisplayLink / renderToDrawable]
  O --> P[MTLDrawable 回调]
```

原有提交依赖滚动条 valueChanged 启动零定时器。只有小数变化时，单改位置比较仍会漏交。持久表面直接交给 Core Animation 合成，强制再等一帧会推迟首动。

## 方案及正确性

1. 在 Cocoa 应用注册单个 [AppKit 本地监听器](https://developer.apple.com/library/archive/documentation/Cocoa/Conceptual/EventOverview/MonitoringEvents/MonitoringEvents.html)。只接管 precise 且带 phase 或 momentumPhase 的图片视口手势。首事件按事件窗口与控件命中选择，按序列锁定，取消清理，惯性继承目标与 Shift，弹窗和其他控件保留原路。Magic Mouse 沿用 Qt 的精确且有阶段规则。接管返回 nil，其他情况返回原事件。两返回分支互斥，受理事件不会再经 Qt。直接取 CGFloat 双轴值，复用方向变换，取消包忽略异常增量。支持 Qt 旁路采样和整数视觉对照。
2. ScrollHelper 按轴保存连续位置的分解 B + r，B 是现有整数滚动条，r 是浮点余量。将 d 限制到可达区间得到 u，再选整数步长 k，置 B' = B + k，r' = r + u − k。代入得 B' + r' = B + r + u。由归纳法，任意前缀均保留累计有效位移，误差限于浮点运算。边界处舍弃越界部分，反向首步即生效。布局余量不参与平移绘制，外部改条及换图、缩放等重建状态时清理失效余量。
3. 视口平移补偿为 (−rtlFlip × r.x, −r.y)。Qt 对图片项施加逆线性变换后的场景位移，原生角点直接加视口位移。因逆变换取消旋转与缩放，设备比例只由后端应用一次。联动按源实际 u 和两图尺寸比传播。小数变化也触发更新，两轴完成后一次提交。无输入时不递推速度，无尾漂。
4. 沿用 Qt 合并重绘、持久图层事务和 Metal 最新几何覆盖策略。在途受限时保留最新请求。记录输入、提交、回调、[实际呈现时间](https://developer.apple.com/documentation/metal/mtldrawable/presentedtime?language=objc) 和延迟回调。只有正的呈现时间进入帧数及间隔，零值单列。图层事务与真实显示分开。真实显示节奏仍依赖系统调度和输入供应。

## 验收

对未触边、持续输入的每一步，要求额外零位移、重复执行、方向错误、边界粘滞及停止漂移均为零。验证首次更新、两轴小数、反转和渲染提交。真实触控板在 60 Hz、120 Hz 及可变刷新率下与屏幕采样对照，连续运动期间超过实际周期 1.5 倍的间隔逐项归因，要求无已确认的意外呈现缺失。自动化只能证明所覆盖的输入与后端，硬件验收独立记录。

## 实现核对与观测方式

比较模式沿用现有 wheelTarget 与 pan。二者已经接受阶段和浮点量。单个图片项的场景矩形随 setPos 一起移动，comparisonImageCenter 和缩放锚点因而能读到补偿后的矩形。原生四角从原图尺寸计算，只加一次视口偏移。Qt 矢量精修仍由原有定时器负责。

初测发现恢复显示链路时 drawable 可以持续报告零时间。若在整个回调入口返回，监控器会重复提交同一代几何。保留渲染生命周期的代际确认及亮度推进，把有效时间、间隔、已显示帧计数与亮度采样单独门控。presentedRenderGeneration 仍表示渲染器内部确认进度，含图层事务和无时间回调。presentedFrameCount 专指有正时间戳的 drawable。deferredDisplayLinkCallbackCount 按被推迟的回调计数，多次推迟可属于同一请求。

启动前设置以下环境变量，未设置时使用原生输入与小数补偿。

|对照|变量|用途|
|---|---|---|
|A|FOVELLE_QT_TRACKPAD=1 和 FOVELLE_INTEGER_PAN=1|保留 Qt 转换和整数显示|
|B|FOVELLE_INTEGER_PAN=1|保留原生输入，关闭显示补偿|
|C|均不设置|原生输入及浮点显示|
|跟踪|FOVELLE_PAN_TRACE=1|记录原生事件时间与派发时间、实际进入 Qt 的滚轮事件、平移结果、绘制、图层提交、DisplayLink 和 drawable 回报|

仅在旁路模式关联原生与 Qt 记录，原生秒数乘 1000 取整后与 Qt 毫秒及事件顺序交叉核对。直接接管时不应收到对应的 Qt 滚轮事件。详细日志会引入 I/O，正式性能测试关闭跟踪。屏幕采样由测试进程按需启用，应用自身不采集屏幕。
