# Info 帧滑块恢复播放后保持缩放

## 任务、约束和验收标准

修复同一动图在 Info 页拖动 Frame 滑块后暂停、再使用 Resume 恢复时，主视口中的画面尺寸发生跳变的问题。

- 拖动仍暂停播放并显示所选帧。恢复后时间轴从所选帧继续推进，Info 滑块跟随实际帧号。
- 从拖动前到暂停选帧、恢复后的首帧和后续帧，逻辑缩放倍率、Info 显示的倍率和缩放模式一致。等尺寸帧的视口显示宽高一致，允许预缩放产生至多一个设备像素的取整差异。
- 生产改动限于视口的 Qt 动画帧更新路径，复用已有的缩放恢复操作。保留原生 HDR/SDR 序列、静态图片、多页文档、缩放设置及播放状态机的现有行为。此处的尺寸不变量以同一逻辑帧尺寸、同一用户缩放及同一视口/DPI 为前提。

## 根因和改动

Info 的滑块值变化触发 `MainWindow::ensureInfoDialog()` 建立的 `frameRequested` 连接。对于动图，`QVImageCore::seekFrame()` 暂停播放并跳帧。帧更新经 `QVMovie::updated` 和 `QVImageCore::animatedFrameChanged` 到达 `QVGraphicsView::animatedFrameChanged()`。Info 通过 `QSignalBlocker` 接收播放帧号，避免程序同步滑块时重复选帧。[Qt 滑块值变化](https://doc.qt.io/qt-6/qabstractslider.html#valueChanged) [Qt QSignalBlocker](https://doc.qt.io/qt-6/qsignalblocker.html)

高质量缩放可为暂停帧生成预缩放位图。此时 `applyExpensiveScaling()` 安装该位图，视图变换通常仅补偿设备像素比，并记录 `appliedExpensiveScaleZoomLevel`。恢复播放后，`isExpensiveScalingRequested()` 对正在播放的 Qt 动画返回 false。原代码在首个新帧到达时装入原尺寸位图，沿用了预缩放位图的变换。Info 从 `getZoomLevel()` 读取逻辑倍率，因此文字可以保持原值，画面却已经变大或变小。[Qt 视图变换](https://doc.qt.io/qt-6/qgraphicsview.html#transform) [Qt 位图缩放](https://doc.qt.io/qt-6/qpixmap.html#scaled)

在 `animatedFrameChanged()` 的 Qt 动画分支中，遇到本帧无需预缩放而上一帧已应用预缩放时，调用现有的 `removeExpensiveScaling()`。该操作用当前帧替换位图，复原逻辑倍率与 DPI 对应的变换，重置预缩放状态，并以记录的滚动位置更新场景范围。原生表面分支仍先处理并返回。

## 正确性论证

令原始帧某轴有 `S` 个像素，逻辑倍率为 `z`，DPI 调整为 `a`，设备像素比为 `d`。以手动缩放路径为例，预缩放后的显示尺寸约为 `round(S × z × a × d) / d` 个逻辑像素。若只换回原始位图，旧变换给出约 `S / d`，与目标尺寸通常不同。已有的恢复方法同时换回原始位图和变换 `z × a`，显示尺寸因此恢复为 `S × z × a`。适应窗口模式在预缩放时还会使用已有的边界补偿，限制位图取整导致的溢出。[Qt 设备像素比](https://doc.qt.io/qt-6/qpixmap.html#devicePixelRatio) [Qt 场景到视口的变换](https://doc.qt.io/qt-6/qgraphicsview.html#viewportTransform)

Qt 动画的帧更新只有三种情况。需要预缩放时继续生成匹配当前倍率的位图和变换。无需预缩放且旧状态已应用时，在同一次帧更新中恢复位图与变换，并清除旧状态。无需预缩放且旧状态已清除时沿用普通帧更新。因此恢复播放的首帧建立普通绘制状态，等尺寸后续帧继续使用该状态。恢复操作读取既有倍率，不写入倍率和缩放模式。播放、选帧和滑块同步均继续走现有信号路径。
