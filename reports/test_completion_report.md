# 触控板平移测试完成报告

2026-12-18。基线 5e0f403，Apple M3 Pro，macOS 27.2.1，Qt 6.12.1，CMake / Ninja Release。机器只有一块在线的内置 Retina XDR 屏，系统报告最高 120 Hz。

## 结论

原生小数接收、连续位置、逐步提交、比较联动与 Metal 计时分离的自动化验收通过。**显示端零漏帧尚未证实**。部分 120 Hz HDR 测量中，屏幕变化间隔超过了 12.5 ms，即使应用提交间隔正常。用户已选择把真实手指操作留待复测。没有修改系统刷新率、降低图像采样设置或增加预测。

## 修复与反例

- 先写测试。旧实现缺少 visualPosition，测试构建在新断言处失败。实现后 ScrollHelper 的 9 项 QtTest 结果全部通过，含初始化与清理。
- 用 AppKit 测试子类派发双轴原生值 (0.4, −0.1)，Shift 后期望首帧从 (−1108, −712) 到 (−1108.1, −711.6)。设置 FOVELLE_INTEGER_PAN=1 的负对照在首步如预期失败，图像保持原位。相同 SDR 用例启用默认补偿后通过。分别检查连续六步、惯性返回、取消、停在小数位置 550 ms 和反向归位。
- Qt 位图、SVG、EPS、SDR、HDR 五种后端均通过位置检查，接管序列中观察到的 Qt 滚轮数为零。无阶段、非精确与滚动条样本经处理函数检查均放行。跨比较窗格后仍按起始图片及双方尺寸比例移动。
- 早期实现直接跳过整个零时间回调，恢复场景中代际停在 3，预期为 6。分离回调进度和有效时间后，正常及恢复显示链路均通过。带日志的专项运行共观察到 10 个零时间回调和 105 个有效时间回报。正、零、正序列只计 2 帧，有效间隔 25 ms。持久 SDR 图层提交不会增加 Metal 有效帧数。
- 旧边界静态检查仍查找已拆出的单体测试入口。已改为检查独立测试文件的五个标记、QTEST_MAIN 和 CMake 注册，保留全部边界断言。

## 执行结果

|检查|结果|
|---|---|
|Fovelle、fovelle_tests、fovelle_scrollhelper_tests|Release 构建通过|
|选定的 CTest 回归|14/14 通过，52.57 s，QtTest 无跳过|
|额外鼠标、缩放、重绘回归|8 通过|
|额外 SVG 与 EPS 像素网格、局部瓦片与耗时|15 通过|
|额外比较平移和手势所有权|5 通过|
|架构边界与防回弹静态检查|8 项与 4 项均通过|
|改动的 C++、Objective-C++ 及头文件格式，git diff --check|通过|

额外 QtTest 计数含各进程的初始化与清理。只运行相关回归，未跑整个项目所有测试。构建有既有警告，本机 QtSvg 构建目标为 macOS 27，高于项目的 15.0 部署目标，转换测试还使用已弃用的 QDragEnterEvent 构造函数。本轮没有验证旧系统部署。

## 屏幕测量

每组 216 个合成移动事件。更新阶段每步 (−0.25, −0.5)，惯性阶段每步 (−0.5, 0.25)，单位为逻辑像素。真实 CADisplayLink 驱动测试输入，ScreenCaptureKit 记录中心区域变化。下表列出两轮观测，长间隔按驱动周期的 1.5 倍筛查。60 Hz 是在同一屏上请求的测试回调频率，未切换硬件模式。每组均验证逐事件几何、零延迟提交次数异常、零额外提交、零代理重绘和零重复 Qt 滚轮。

|驱动及后端|变化间隔中位数|首轮更新 / 惯性长间隔数|复测更新 / 惯性长间隔数|复测最大间隔|
|---|---:|---:|---:|---:|
|60 Hz SDR|16.67 ms|1 / 0|0 / 0|16.673 ms|
|60 Hz HDR|16.67 ms|0 / 0|0 / 0|24.998 ms|
|120 Hz SDR|8.33 ms|0 / 0|0 / 0|8.339 ms|
|120 Hz HDR|8.33 ms|0 / 0|8 / 12|25.002 ms|

首轮 60 Hz SDR 最大值为 25.00004 ms。另一次早期 Qt 整数输入测试中，SDR 惯性采样出现 2 个长间隔。仅靠采样无法辨别所有显示与捕获环节的延迟。

### 120 Hz HDR 追查

- 单独连续运行四次，屏幕变化长间隔总数依次为 28、30、50、28。第四轮打开跟踪，216 次非零输入均找到对应图层提交，监听器派发至提交的中位数 0.322 ms，P95 为 0.432 ms，最大 0.510 ms。215 个相邻提交间隔在 7.960 至 8.677 ms 内。该轮排除了输入空窗、滚动条停步、应用漏提交和长时间提交阻塞。
- 补充对照在 Qt 整数快速移动和原生小数慢速移动中分别观察到 32 和 31 个 HDR 长间隔，SDR 均为 0。两组速度不同，只用于确认现象能在两条路径出现。
- 临时简化持久 HDR 图层事务后，三轮分别为 36、0、0。恢复原事务并重新构建后为 1、0、0，其中第一次输入也存在长间隔。没有稳定证据支持修改事务完成语义，实验改动已撤回。
- 持久 HDR 使用 Core Animation。事务提交时间不证明屏幕扫描输出，屏幕采样也可能缺失。尚不能把上述间隔归因为实际丢帧、合成调度或抓屏漏采。输入与提交在跟踪轮均匀，缺少采用插值或预测的依据。

## 复现

在仓库根目录执行以下命令。两个 native 模式需要可用的屏幕捕获权限，仅测试进程采样。可在单独的诊断轮加 FOVELLE_PAN_TRACE=1 关联事件和提交。详细对照变量见设计文档。

```bash
cmake --build build --target Fovelle fovelle_tests fovelle_scrollhelper_tests -j 8
ctest --test-dir build --output-on-failure -R 'GestureBursts|ScrollHelper|HDRInteraction|ComparisonStability|NativeZoomUpdateBudget|ViewportInteraction|PerformanceContracts|PerformanceVectorReuse|HDRNavigation|DefaultFitScrollBars|ScrollBarSeparation|ApplicationEvents|HdrHeifPlayback'
export QT_QPA_PLATFORM=cocoa FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1
FOVELLE_TEST_SUITE=GraphicsViewTests build/tests/fovelle_tests testMousePanKeepsOverflowRangeAndContinuity testRasterPanUsesCompleteRepaintOnMacOS testVectorPanRepaintsOnlyExposedStrip testMouseWheelUsesOneDiscreteStep testTouchpadWheelCanUseFractionalSteps testWheelZoomCrossesHorizontalScrollbarWithoutPositionJump
FOVELLE_TEST_SUITE=ImageLoaderTests build/tests/fovelle_tests testSvgPanPixelGrid testSvgPanPartialTile testSvgPanOpaqueTile testEpsPanPixelGrid testEpsPanPartialTile testEpsPanPaintBudget
FOVELLE_TEST_SUITE=WindowBehaviorTests build/tests/fovelle_tests testComparePan testCompareGestureOwnership testCompareWheelOwnershipEnds
for mode in native60 native120; do
    FOVELLE_TEST_SUITE=WindowBehaviorTests FOVELLE_TRACKPAD_PACING=$mode build/tests/fovelle_tests testTrackpadPan
done
python3 tests/architecture_boundaries.py
python3 tests/rubber_band_acceptance_static.py --output build/pan-rubber.json
```

## 待复测

真实触控板的输入分布、自然方向、惯性衔接、Magic Mouse 和精密滚轮实物兼容性，以及不同硬件刷新模式下的终端呈现仍待复测。按测试方案比较 A、B、C，在 HDR 下同步采集独立显示证据，核对可变周期及屏幕捕获是否缺样。
