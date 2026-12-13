# 缩略图条与 File Info 测试方案

## 回归用例

| 验收 | 用例 | 操作与通过条件 |
| --- | --- | --- |
| A1 | `testThumbnailHideAcrossWindowBoundary` | 用宽图和同目录图片建立真实主窗口，使用原始大小，确认水平滚动条可见且有滚动范围。用底边视口鼠标移动显示缩略图条。分别发送滚动条 `Enter` 和主 `QWidget` `Leave`，另用主 `QWindow` `Leave` 检查 Qt 到控件层的分发。每组均检查缩略图条完全淡出、旧缩略图不可点击，以及返回底边后可重新显示。 |
| A1、A2 | 现有缩略图交互测试 | 运行缩略图动态和静态 CTest 套件，覆盖离开到视口内部、淡出反转、悬停、键盘浏览和退出、拖拽归属、滚轮以及原生渲染。 |
| A3 | `testFileInfoFixedSize` | 通过主窗口打开图片和 File Info。请求同时放大和缩小两个轴，检查窗口尺寸保持，并核对 Qt 和原生 `NSWindow` 的尺寸上下限。用可产生纵向溢出的颜色信息验证弹窗自动增高、内部滚动条有效且新尺寸同样固定。清除长内容后验证恢复较小尺寸。 |
| A3 | 现有 File Info 测试 | 运行展示、检查器、长字段、本地化、颜色及动画 Info 相关回归，检查内容更新、可见行、横向及纵向滚动和既有滑块操作。 |
| A1、A3 | macOS 原生鼠标复核 | 通过 CoreGraphics 发送系统鼠标事件，重复检查直接向下越界和经过水平滚动条后向下越界两条路径，并用原生拖拽验证 File Info 底边。 |

将新增用例注册到现有 Cocoa CTest 套件。先在生产代码未修改时单独运行新增用例并记录失败点，随后编译生产补丁并重跑新增及相关用例。对任何失败分别核对前置条件、测试本身及同一环境下的基线结果。

## 充分性与有效性论证

每个悬停用例先验证业务入口、滚动条和缩略图条显示，排除了因图片未加载、滚动条未出现或缩略图条从未显示而偶然通过的情况。单独向滚动条和主控件派发事件可以检验各接收者是否推进隐藏状态，避免由视口 `Leave` 掩盖缺漏。另一个用例验证 `QWindow` 到控件的常规分发。现有视口移动和浏览用例覆盖保留区内及离开保留区的互补情形。测试同时以透明度和命中结果验证画面与交互状态。 [Qt 事件类型](https://doc.qt.io/qt-6/qevent.html#Type-enum) [Qt 6.11.2 窗口事件分发](https://github.com/qt/qtbase/blob/v6.11.2/src/widgets/kernel/qwidgetwindow.cpp#L371-L426)

File Info 以实际窗口、双轴上下限和改变尺寸的请求共同验证约束。增加和清除内容覆盖高度上调、下调及窗口上限下的溢出三个分支，能发现将弹窗永久冻结在初值的错误实现。原有横向滚动及长行用例检验另一个轴上的溢出行为。测试直接读取原生窗口的尺寸约束，AppKit 在用户拖拽时执行这两项约束。 [Qt 固定窗口尺寸](https://doc.qt.io/qt-6/qwidget.html#setFixedSize) [AppKit 最小内容尺寸](https://developer.apple.com/documentation/appkit/nswindow/contentminsize) [AppKit 最大内容尺寸](https://developer.apple.com/documentation/appkit/nswindow/contentmaxsize)
