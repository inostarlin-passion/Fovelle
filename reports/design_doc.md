# 目录缩略图连续右滚卡顿修复设计

## 任务、约束与验收

在 macOS 上用 Fovelle 打开 Downloads 中的 `i-img1200x974-17913362480193tfvbmi35.jpg`，连续向右滚动底部缩略图条至 `Shintaro Kago hand written manuscript art"Hand" .avif`。消除中途可复现的主线程停顿。只读原图，按应用实际目录顺序定位，不硬编码路径、序号或特定文件的跳过规则。

| 编号 | 验收条件 |
| --- | --- |
| A1 | 原目录冷缓存连续右滚，目标居中、预览就绪，主图仍为起点。以 8 ms 输入间隔测试，修复后连续三次运行均无 50 ms 及以上的主事件循环间隔。 |
| A2 | 可移植的临时目录经过带文字的 SVG，滚动过程中能绘制新序号、到达终点并成功显示预览。固定样式下滚动不重复执行序号字体解析。 |
| A3 | 保持原有预览尺寸、序号格式与居中、当前项和键盘焦点、点击命中、缓存与版本校验、顶部帧条行为。通过定向回归和构建。 |

50 ms 是此次对明显停顿设定的验收线，等于约三个 60 Hz 刷新周期。事件循环测量可定位应用停顿，不能证明每次物理刷新都呈现了新帧。

## 诊断和方案

`scrollBy` 更新几何，定时器合并预览完成与滚动提交。`requestPreviews` 将解码交给后台，SVG 经 `readThumbnailFallback` 进入 `QSvgRenderer`。沿途的 SVG 使用字体族。占位说明已异步生成，但 `updateRendering` 每次生成图块仍同步 `drawText` 绘制序号。[Qt 字体引擎选择源码](https://codebrowser.dev/qt6/qtbase/src/gui/text/qfont.cpp.html#244) 和 [字体数据库实现](https://codebrowser.dev/qt6/qtbase/src/gui/text/qfontdatabase.cpp.html#537) 显示字体查询共享互斥量。[Qt 线程文档](https://doc.qt.io/qt-6/threads-modules.html) 允许独立图像并发绘制，并未保证字体查询无等待。用实际事件间隔、主线程阻塞栈及同时执行的解码任务验证这一假设，再决定修复范围。

计划为每条缩略图条保存数字和斜线的透明字形图。沿用 11 像素字体、前景色、设备像素比和 18 点序号带，样式变化时重建。每个字形记录 [QFontMetricsF 给出的前进宽度](https://doc.qt.io/qt-6/qfontmetricsf.html#horizontalAdvance)，按总宽度居中，用图像合成序号。继续以完整序号识别图块内容，保留延迟加载、资源上限和手势处理。若采样发现其他阻塞点，先修订设计和验证项。

## 正确性与最优性论证

序号由两个正整数及中间的斜线组成，字符集闭合。给每个字符的起点加上它的前进宽度，可归纳得到任一前缀的终点。首字符起点为中心减总宽的一半，因此排版区间关于中心对称。物理像素取整与逐字排版可能产生细微字距差异，另用像素测试约束。序号或样式变化应使旧图块失效。序号层只参与绘制，浏览位置、文件关联和交互状态沿用原逻辑。

在同步显示新序号、缓存空间不依赖目录长度、保留现有字体的约束下，固定 11 个字形覆盖所有可能输入，稳定滚动期间序号字体查询次数为零，已达下界。整串缓存对首次出现的序号仍有未命中，预制全部字符串空间随目录增长，按项异步绘制则可能短暂缺字。此处的最优性限于上述指标，不能推导出任意机器上的最短帧时。

## 基线核实

原目录基线在位置 373.125 测得 117.729 ms，另一次采样运行在同一位置测得 145.144 ms。主线程在 `updateRendering → QPainter::drawText → QFontPrivate::engineForScript → QRecursiveMutex → __ulock_wait2` 等待，后台在 `readThumbnailFallback → QSvgRenderer → QSvgText → QFontDatabasePrivate::findFont → QCoreTextFontDatabase::populateFamilyAliases` 查找字体。合成 SVG 也触发字体别名提示与 184.592 ms 间隔。采用上述字形方案，无需修改 SVG 字体、解码器或目标 AVIF。
