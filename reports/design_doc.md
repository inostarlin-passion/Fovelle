# 缩略图条离开隐藏与 File Info 尺寸锁定

## 任务、约束和验收标准

- **A1** 打开有同目录相邻图片的宽图，确认水平滚动条可见。在窗口底部触发悬停后，缩略图条应显示。鼠标离开底边触发带和缩略图条的保留区后，即使从滚动条经过或直接越过窗口边界，也应在现有延迟和淡出时间内完全隐藏。回到触发带应能再次显示。
- **A2** 保留缩略图条现有的交互规则。指针在面板和底边触发带内时可继续浏览，返回时可以取消尚未完成的隐藏。通过键盘显式打开的缩略图条保留焦点，直到现有的退出操作发生。
- **A3** File Info 的当前内容尺寸应成为窗口的宽高上下限，用户不能拖拽窗口边缘改变尺寸。内容变更后仍应自动计算并应用新尺寸，超出窗口尺寸上限的内容仍可在内部滚动。
- 生产改动仅限于 `QVThumbnailStrip` 的事件过滤和 `QVInfoDialog` 的既有尺寸计算末尾。复用当前的几何、状态、定时器和布局，并在 macOS Cocoa 后端验证。

## 设计及根因

缩略图条是图片视口上的透明子控件，由 `QVThumbnailStrip::eventFilter()` 通过应用级事件过滤器接收输入。当前仅图片视口的 `Leave` 会清除用于悬停判断的 `lastPointer`。水平滚动条属于独立控件，顶层 Cocoa 鼠标离开也先到达 `QWindow`。Qt 以最后一个鼠标接收控件为首选起点分发控件层的离开事件，视口因此并非每次边界事件的接收者。原逻辑没有在指针到达滚动条或窗口离开事件到达顶层时清除缓存位置。 [Qt Leave 事件](https://doc.qt.io/qt-6/qevent.html#Type-enum) [Qt 6.11.2 顶层窗口事件分发](https://github.com/qt/qtbase/blob/v6.11.2/src/widgets/kernel/qwidgetwindow.cpp#L371-L426) [Qt 6.11.2 Cocoa 鼠标事件](https://github.com/qt/qtbase/blob/v6.11.2/src/plugins/platforms/cocoa/qnsview_mouse.mm#L530-L588)

将视口和主 `QWidget` 的 `Leave` 统一传给 `updatePointer({-1, -1}, false)`。同样处理水平及垂直滚动条的 `Enter`。可用视口的现有计算已经排除滚动条占用的区域。Qt 会将 `QWindow` 的离开事件分发给控件层，因此对照测试通过该分发验证窗口边界。保留按下、滚轮及手势路径，新增处理只观察事件并让 Qt 继续分发。

File Info 的 `fitToContent()` 已计算屏幕允许的宽、高以及滚动区内容最小高度。把末尾的固定宽度、设置最大高度和主动 `resize()` 合并为一次 `setFixedSize(计算宽度, 计算高度)`，每次自动适配时更新两个约束。 [Qt QWidget 固定尺寸](https://doc.qt.io/qt-6/qwidget.html#setFixedSize) [Qt 6.11.2 Cocoa 内容尺寸约束](https://github.com/qt/qtbase/blob/v6.11.2/src/plugins/platforms/cocoa/qcocoawindow.mm#L1067-L1082)

## 正确性论证

在有效视口内，现有命中计算仍以底边触发带与面板保留区的并集判断悬停。普通移动到并集外使用实际坐标。进入滚动条或离开视口及顶层窗口时统一使用无效坐标。两种输入均令 `retained` 为假，清除缓存悬停位置和鼠标持有状态。已显示的悬停条启动原有 180 毫秒隐藏计时，计时到期后完成现有淡出。重复边界事件因计时器已运行而不会把隐藏时间向后推迟。如果离开时还未达到显示延迟，现有计时回调检查缓存位置时不会再打开缩略图条。如果指针返回，原有 `Enter` 和 `MouseMove` 重新提供有效坐标，取消待隐藏状态或重新显示。键盘焦点检查仍先于隐藏计时，因此键盘模式保持原有行为。

设每次适配得到宽高为 `(W, H)`。固定尺寸使窗口的最小与最大内容尺寸均为 `(W, H)`，任何满足约束的拖拽结果只能是 `(W, H)`。Qt Cocoa 将这两个约束传给 `NSWindow` 并更新缩放按钮。下次内容变化时，同一适配函数可直接将两项约束更新为新的 `(W, H)`。滚动区子控件的最小高度仍沿用现有计算，因此内容比窗口高时，溢出仍由内部滚动条承载。 [Qt Cocoa 尺寸约束实现](https://github.com/qt/qtbase/blob/v6.11.2/src/plugins/platforms/cocoa/qcocoawindow.mm#L1060-L1093) [AppKit 最小内容尺寸](https://developer.apple.com/documentation/appkit/nswindow/contentminsize) [AppKit 最大内容尺寸](https://developer.apple.com/documentation/appkit/nswindow/contentmaxsize)
