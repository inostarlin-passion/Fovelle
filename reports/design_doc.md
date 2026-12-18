# macOS 触控板滚动缩略图条

基线 f850ef4。目标是让触控板在底部文件条和顶部动画帧条上都能横向或纵向滚动浏览。主图平移、缩放、文件选择和播放帧不能被条内滚动改变。保留滚轮、原生手势、比较模式、惯性和上一轮浮点平移优化，不改渲染器、列表、预览缓存和系统设置。

## 调用图及根因

从 AppKit 入口向前遍历，再从 browsePosition 的写入点反向追踪。旧版的精确滚动在监听器中调用 trackpadPan 后返回 nil，下面的虚线分支缺失。原测试直接向视口发送 QWheelEvent，绕过了故障点。

```mermaid
graph TD
  A[NSApp sendEvent] --> B[CocoaTrackpad handle]
  B -->|精确且带阶段| C[窗口 childAt 及视口定位]
  C --> D[图片或比较窗格]
  D --> E[trackpadPan]
  E --> F[ScrollHelper move]
  B -->|放行| G[Qt QWheelEvent]
  G --> H[QVThumbnailStrip eventFilter]
  H --> I[handleWheel]
  C -.->|补上面板命中| J[文件条或帧条]
  J --> I
  I --> K[WheelMotion filterDirection]
  K --> L[scrollBy]
  L --> M[browsePosition 和单元几何]
  M --> N[queuePreviewRendering]
```

[AppKit 本地监听器](https://developer.apple.com/documentation/appkit/nsevent/addlocalmonitorforevents%28matching%3Ahandler%3A%29) 可以在派发前截断事件。再查 [momentumPhase](https://developer.apple.com/documentation/appkit/nsevent/momentumphase) 及 [Qt 滚动阶段](https://doc.qt.io/qt-6/qwheelevent.html)，起止包可能没有位移，手指抬起后仍可有惯性。两条均在 MainWindow::ensureThumbnailStrip 创建，为视口直接子控件，设置了 [WA_TransparentForMouseEvents](https://doc.qt.io/qt-6/qt.html#WidgetAttribute-enum)，仅用 childAt 得到的视口不能判定图片独占输入。继续沿 [直接子控件查找](https://doc.qt.io/qt-6/qobject.html#findChildren) 和 [QPointer 生命周期](https://doc.qt.io/qt-6/qpointer.html) 核对实现边界。

## 方案与正确性

1. 仅在开始或缺少起始包的首次非惯性输入定位视口。用视口坐标对直接子控件调用 canBrowseAt。这个现有条件要求已显示且可浏览，覆盖面板间隙和留白。点击使用的 hitTest 还要求命中有效单元，不适合滚动。未命中条时保留原来的图片与控件路径。
2. 一次只锁定一个目标，用受保护的指针跨越更新、抬手和惯性。指针位置变化不重新分配目标。取消包不应用位移，结束惯性或取消后释放。隐藏的条继续吞掉已拥有的尾包，禁止把手势中途转给主图。新开始重新命中。比较所有权只在图片路径更新。普通鼠标、无阶段事件及 Qt 旁路沿用原分发。
3. 将现有滚轮浏览算法的输入改为位置、阶段、浮点增量及单位和设备信息。原生精确滚动直接使用点数，Qt 保持像素优先、角度回退。共用主轴锁定、反向阈值、同伴互斥、超时、边界、循环和合并绘制。零位移开始也建立所有权。若首个有效分量为 d，槽距为 w，每个有效样本增量为 −d/w。未触边时由逐步相加得到总位移 −Σd/w，取消包贡献零。两路只调用一次同一算法，不产生第二个 Qt 滚轮事件。
4. 从任一已拥有的条内事件出发，终点只能是浏览更新或消费后停止，没有切图、跳帧或平移调用边。图片起始时保持原目标，不会中途命中条。新查找只发生在选定目标时，连续图片输入不遍历控件树。

验收要求两种条均可精确滚动，横纵轴、跨区、惯性、取消、空白、隐藏和新序列目标正确。主图原生平移及比较、Qt 滚轮和缩略图现有行为通过回归。实际硬件操作与合成 AppKit 测试分开记录。
