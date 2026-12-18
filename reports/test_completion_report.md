# 触控板缩略图条滚动测试完成报告

2026-12-18，基线 f850ef4，macOS 27.2.1 arm64，Qt 6.12.1，Cocoa，CMake / Ninja Release。

## 复现与修正

设计图的 14 条边经过正反向广度优先遍历。去掉新增的视口到缩略图条分支后，原生输入从视口只能到达图片平移路径。由浏览位置逆向遍历，Qt 滚轮和新增原生入口在 handleWheel 汇合。原先只派发 Qt 事件的测试跳过了 AppKit 截断点。

先加入按位置派发的 NSEvent 测试，再改生产代码。三种场景均在旧版失败。修复后在同一台机器和同一窗口夹具中全部通过。

|场景|旧版实测浏览位置|修复后实测及断言|
|---|---:|---|
|文件条横向滑动 0.25 点|0|0.25 / 152 格|
|面板留白处纵向滑动 0.25 点|0|0.25 / 152 格|
|帧条从第 2 帧反向滑动 76 点|2|1.5，播放仍暂停，当前帧仍为 2|

文件条继续移出面板累计到半格，抬手并进入惯性后达到一格。新序列首包移动后取消，取消包的位移被忽略。放大的主图滚动条、缩放和当前文件均未变化。反方向跨区检查中，从图片起始再移入条时主图滚动条按预期变化 (12, 9)，条的位置不变。滚动中隐藏面板后，尾包未触发主图平移。

## 回归与构建

- Fovelle、fovelle_tests 构建成功。编译时发现条内的 window 成员与 QWidget::window() 同名，已改用接收控件查询顶层窗口并重新构建。
- 新用例已注册到默认 FovelleGestureBursts。独立运行 3 个数据行全部通过。
- 额外 QtTest 20 项通过，含初始化与清理，无跳过。覆盖离散滚轮、分阶段与无阶段精确滚动、反向、边界、滚动后点击、键盘、拖动、原生手势、比较平移与所有权。连续滚动执行 128 步，浏览位置由 0 到 16。Qt 与原生后端的应用提交耗时中位数分别为 0.337 ms、1.065 ms。这是已有性能用例的数据。
- 缩略图静态检查 15 项、架构边界 8 项通过。改动区域 clang-format 和 git diff --check 通过。
- 相关 CTest 7/7 通过，耗时 63.55 秒，无 QtTest 跳过。覆盖触控板、主图滚动、比较模式、视口、动画导航、缓存与帧条交接。

## 复现命令

```bash
cmake --build build --target Fovelle fovelle_tests -j 8
ctest --test-dir build --output-on-failure -R 'GestureBursts|FrameThumbnails|ScrollHelper|ComparisonStability|ThumbnailCacheBudget|ViewportInteraction|GoToolsRegressions'
python3 tests/thumbnail_static.py --build-dir build --webp-source build/_deps/fovelle_libwebp-src
python3 tests/architecture_boundaries.py
export QT_QPA_PLATFORM=cocoa FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1 FOVELLE_TEST_SUITE=WindowBehaviorTests
build/tests/fovelle_tests testThumbnailTrackpad -v1
build/tests/fovelle_tests testThumbnailWheelBrowse testThumbnailScrollMomentum testThumbnailPhasedScrollDirection testThumbnailUnphasedScrollDirection testThumbnailWheelOutside testThumbnailScrollBounds testThumbnailClickAfterScroll testThumbnailNativeBrowse testThumbnailScrollSubmission testThumbnailContinuousScroll testThumbnailKeyboardAfterWheel testThumbnailLoopContinuity testThumbnailDragOwnership testComparePan testCompareWheelOwnershipEnds testCompareGestureOwnership -v1
```

## 验收边界

本任务的自动化功能验收通过。输入为合成的 AppKit 事件，通过真实窗口和本地监听器派发。未用手指实操触控板，未执行全部仓库测试。构建保留既有的 QtSvg 目标系统版本与 QDragEnterEvent 弃用警告。连续滚动测试出现缺失字体回退提示，断言通过。
