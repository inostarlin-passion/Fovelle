# 图片平移和缩放性能设计

## 任务、约束和验收

以 Git 提交 `a8c0a1b` 的生产代码为基线。在 macOS 的真实 Cocoa 窗口中降低连续平移和缩放的同步输入成本，消除原生图层接管后因错误切换更新模式引起的多余 Qt 绘制。保持当前的解码质量、色彩管理、缩放范围、锚点、标题栏避让、滚动边界、比较视图和矢量细化。禁止降低分辨率、跳过输入或把工作转移到延迟纠偏中。

覆盖 SVG、EPS 转 PDF 的矢量路径和非矢量的 Qt SDR、原生 SDR、原生 HDR。按文件加载逻辑（src/qvimagecore.cpp 中的 loadedVectorImage、loadedSDRImage、loadedHDRImage）核对实际后端。矢量瓦片在 src/qvgraphicsimageitem.cpp 中输出为 8 位通道的 Qt 图像，项目没有独立的矢量 HDR 输出管线。此任务针对已有显示路径，不新增格式或 HDR 解码功能。

本次自定验收线为每条路径平移、缩放的多轮中位输入耗时均降低，报告 P95、重绘和原生提交证据。原生就绪后连续手势必须保持 NoViewportUpdate，矢量交互必须完整刷新并恢复空闲模式。每个事件都要产生预期的位移或倍率，现有相关回归测试必须通过。输入耗时和渲染帧率分开评价。

## 发现与修改

1. **限定更新模式的写入范围。** src/nativeimagepresentation.cpp 在原生表面完全可见时关闭场景刷新。但 src/qvgraphicsview.cpp 的 EndNativeGesture 会无条件执行矢量收尾，把非矢量也改回 MinimalViewportUpdate。仅在矢量文档上切换矢量模式。继续由 prepareImageChange 在换图时恢复 Qt，保留原生激活前及失败回退的绘制逻辑。
2. **复用同一次几何读取。** ScrollHelper 取内容矩形和可用视口时，原先两次经 MainWindow 查询 AppKit 标题栏。对同一次只读计算只获取一次视口位置，复用其像素对齐偏移及遮挡高度。缩放计划用同一个像素对齐器计算新旧内容尺寸。布局改变后重新查询，禁止跨事件缓存窗口坐标。
3. **减少矢量定时器操作。** 每个滚动轴和缩放都可能重新启动同一个 50 ms 定时器。用单调时间记录最近一次活动，仅在未调度时启动，到期仍在交互则按剩余时间续约。保持拖动期间完整刷新和显式结束立即恢复的语义。
4. **缩减稳定布局的缩放开销。** 已有双轴溢出判据排除全屏过渡、精细缩放替换和待恢复锚点。此时若矢量已采用完整重绘，保留最终 update，省去对整棵控件树禁用、恢复更新的操作。避免在同步缩放期间启动注定要被末尾取消或重新安排的几何定时器。跨边界仍走原有布局收敛和锚点恢复路径。

## 正确性论证

- 原生接管的必要条件是首帧和可见性满足原有检查。去掉非矢量收尾的写入不会提前接管。滚动条、缩放提交仍通过 requestHDRRendererUpdate 发送最新四角位置，换图仍显式重置模式。因而连续手势不会恢复被遮住的场景，也不会阻止新图绘制。
- 给定窗口偏移 y、遮挡 h、设备比例 d，原内容高度按 LogicalPixelFitter 在偏移 y+h 处对齐，可用矩形顶边为 h。两式使用同一组输入且中间没有布局写入。复用后两式不变，ScrollHelper 的取整余量、RTL 和约束不变。旋转和镜像仍用同一归一化矩阵。
- 若最近一次活动时刻为 t，回调在 t+50 ms 之前不能降级，之后如没有按住拖动则恢复空闲。新活动只推迟这个截止时间。显式手势结束、换图会停止待执行回调，按住的鼠标由释放逻辑收尾。
- 双轴均超过无滚动条视口时，两个方向都没有可用于居中的空间。稳定路径不切换滚动条策略，不进入布局事件循环。Qt 的 update 会排队合并，FullViewportUpdate 禁止复用滚动前的条带。最终完整绘制使用同步提交后的变换。保留 rangeChanged 中的锚点恢复以及提交末尾的几何修正，后续独立布局事件仍可安排刷新。

## 对照依据

与 [Qt 视口更新策略](https://doc.qt.io/qt-6/qgraphicsview.html#ViewportUpdateMode-enum)、[控件更新行为](https://doc.qt.io/qt-6/qwidget.html#updatesEnabled-prop)、[定时器重启语义](https://doc.qt.io/qt-6/qtimer.html#start) 和 [手势增量与生命周期](https://doc.qt.io/qt-6/qnativegestureevent.html) 交叉核对。性能变化由本地实验验证。

## 首轮验证后的调整

首轮原生平移已消除视口 Paint，但普通位图的平移收益小。滚轮、触控板、方向键和原生平移会重复重启边界约束的单次定时器，故将矢量的静止期判断复用于此处。延迟模式自最后输入等待 500 ms，立即模式合并同一事件循环的请求，在下一次定时器派发时处理最新位置。缩放、全屏和取消仍能停止计时器。切换偏好时重新设置等待时间。两个定时器各有独立的时间戳，互不影响。

[Qt 6.12.1 的 setTransform](https://github.com/qt/qtbase/blob/v6.12.1/src/widgets/graphicsview/qgraphicsview.cpp#L3864-L3890) 在变换后调用 [updateAll](https://github.com/qt/qtbase/blob/v6.12.1/src/widgets/graphicsview/qgraphicsview_p.h)，直接请求 QWidget 更新。NoViewportUpdate 仍允许这种更新。保留系统绘制通知和 DPI 检测，不全局禁用视口。验收时单独列出这些事件。
