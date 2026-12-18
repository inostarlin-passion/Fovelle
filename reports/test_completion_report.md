# macOS 触控板平移验证记录

2026-12-19，基线 10a4a47。Apple Silicon，macOS 27.2.1，Qt 6.12.1，Release，Cocoa，在同一块最高 120 Hz 的屏幕上测试。60 Hz 指输入驱动请求的频率。没有改系统设置。

## 验收结论

起步漏写与短空窗内时钟提前暂停的回归测试通过。最终两轮 11,232 次输入全部写入图层，15 项相关回归通过。严格屏幕验收未通过，两轮分别有 13、12 个画面长间隔。尚不能断言真实触控板全程零掉帧。

## 复现与定位

先编译新测试，生产代码保持基线版本。空 MayBegin 等待 70 ms 后，SDR、HDR 的时钟运行断言均失败。直接带位移起步的严格测试中，两者各输入 216 次、写入 215 次、画面变化 215 次。第一次位移之后的 107 次手指更新、108 次惯性更新均观察到累计写入计数落后一步，代表一次合并。首个画面分别耗时 24.932 和 24.952 ms。原始日志见本机 build/phase-fix/red.log、redcold.log。

从输入及回调入口到离散变换，按源码核对调用边后做正向和反向广度优先遍历。两个方向得到相同的 8 条输入路径和 4 条回调路径，包括比较、两种表面、直接写入、主循环块、定时器后备。路径仅说明可达性。图层写入是应用侧的记录，屏幕变化由 ScreenCaptureKit 另测。

## 迭代记录

- 初次修复后，冷启动两种表面均为 216 个完整画面，首帧分别为 16.595 和 16.607 ms。新增预热测试最初在首个位移前查询窗格诊断，此时窗格还没有时钟引用。改为读取窗口自身的时钟。单测预热轨迹时 SDR 曾只有 215 次画面变化、216 次写入。
- 第一版略过空回调的主循环块。严格矩阵 build/pan-screen-ihz28644 有 5,616 次请求、5,615 次写入、158 个画面长间隔。预热 HDR 首次输入结束晚于目标 3.456 ms，首两个位置合并。预热 SDR 首个输入间隔为 14.703 ms。随后改用事件循环等待预触碰，保留全部输入和原有门槛。
- 恢复每轮主循环调度后，build/pan-screen-swzzku4f 有 5,616 次请求和写入，输入长间隔为零。冷、热起步四段均完整。整套仍有 189 个画面长间隔，偏移 1、2、4 ms 的 HDR 分别出现 49、46、54 个，独立定时器 HDR 有 35 个。不能把按时写入当成按时显示。两版的 15 项 CTest 均需和严格屏幕结果分开判断。

### 调整空回调后的切换时刻

偏移 4、1、2、0 ms 各一轮，所有 SDR、HDR 均有 216 次写入。4 ms 的 SDR 和 1 ms 的 HDR 各缺一个采集样本，其余六段完整。随后的全矩阵见 build/pan-screen-76cybq1s。共 5,616 次输入、5,616 次几何写入，代理绘制、前一位置未及时写入、额外提交和输入长间隔均为零。5,614 个画面变化，5,588 个间隔，13 个超过门槛。严格脚本失败。

|测试组|观测|
|---|---|
|默认 120 Hz 三轮|两种表面全部完整，P50 为 16.586–16.589 ms|
|120 Hz 各偏移|1、2、4、6 ms 的 SDR 和 HDR 共八段均为 216 个有序画面，长间隔为零|
|60 Hz 三轮|HDR 全部完整。SDR 分别有 1、6、4 个约 25 ms 的长间隔，均有重复样本。216 个位置的有序摘要仍然正确|
|独立定时器|SDR 第 185 个间隔没有中间样本。HDR 完整|
|带位移起步后减速|SDR 和 HDR 首个变化分别耗时 16.582 和 16.562 ms。HDR 第 4 个间隔没有中间样本|
|预触碰后减速|两种表面 216 个画面，首个变化分别耗时 16.112 和 16.328 ms。HDR 摘要与此前一轮不同，缺少同轮完整冷起步对照，不能证明跨轮每个像素一致|

同一版独立定时器的 36 个交接中，时钟提前暂停由基线 18 次降为 0 次。1,152 次有效位移、1,152 次写入、无合并、无残留。间隔中位数为 8.43、16.71、25.12、33.40、50.44、75.14 ms 六组各六次。首次惯性输入派发到几何写入中位数 2.91 ms，范围 0.24–4.85 ms。本机记录在 build/phase-fix/gaps4.log。该值受输入相位影响，不是屏幕延迟。

### 60 Hz 交替对照

试验仅链接 build/phase-fix/trial.mm 的独立副本，离散切换保持相同绝对时间，动画终值保持时间延长。首四段各有 1、0、0、0 个长间隔。再以交替顺序做四对，原实现为 2、0、0、1，延长版为 0、0、0、2。全部保留了 216 个画面。两者均有失败，同轮变化方向不一致，没有充分证据支持更改动画。正式代码保留现有关键帧，不增加一帧排队。详见 build/phase-fix/compare.log。

## 构建和回归

应用 Fovelle、fovelle_tests、fovelle_scrollhelper_tests 构建成功。最终产品代码的 15 项相关 CTest 全部通过，耗时 56.89 秒，见 build/phase-fix/regress4.log。架构边界 8 项、HDR 静态 7 项、边界回弹静态 4 项均通过。HDR 静态同时列于 CTest。变更行 clang-format 和 git diff --check 通过。构建存在原先的 QtSvg 部署版本差异和 QDragEnterEvent 构造函数弃用警告。

在仓库根目录复现。屏幕测试需要 Cocoa 前台会话、已有采集权限和 120 Hz 屏幕。避免同时运行其他界面测试。

```sh
cmake --build build --target Fovelle fovelle_tests fovelle_scrollhelper_tests -j 8
ctest --test-dir build --output-on-failure -R 'GestureBursts|ScrollHelper|HDRInteraction|ComparisonStability|NativeZoomUpdateBudget|ViewportInteraction|PerformanceContracts|PerformanceVectorReuse|HDRNavigation|DefaultFitScrollBars|ScrollBarSeparation|ApplicationEvents|HdrHeifPlayback|PerformanceFrameStatistics'
python3 tests/architecture_boundaries.py
python3 tests/hdr_interaction_static.py
python3 tests/rubber_band_acceptance_static.py --output build/rubber.json
python3 tests/check_pan_pacing.py
```

日志中的 FOVELLE_COMMIT 只表示应用写入，未测到系统外层提交的完成时间。屏幕采样只计算视口中心图像摘要和时间。某间隔无中间采集样本，不能判定物理面板是否显示。带完整重复样本的长间隔也计为失败。输入由 AppKit 测试事件模拟，未验证真实手指、外接屏或所有系统负载。临时对照与原始日志为本机构建产物。

## 同一最终程序再次验证

目录 build/pan-screen-x7ihswk6。26 段中 20 段没有长间隔。输入 5,616 次，实际写入 5,616 次，画面变化 5,614 次。12 个画面长间隔中，60 Hz 输入的 SDR 为 9 个、HDR 为 1 个，均采到重复样本。120 Hz 默认 SDR 和偏移 6 ms 的 SDR 分别在第 46、47 个间隔内没有中间采集样本。输入长间隔、前一位置未写入、额外提交和代理绘制均为零。严格脚本退出码 1。

|起步与减速|几何写入|画面变化|首个变化 ms|延迟中位数 ms|最长变化间隔 ms|有序摘要|
|---|---:|---:|---:|---:|---:|---|
|冷启动 SDR|216|216|16.576|16.574|8.338|87017f5e8c61f6fd|
|冷启动 HDR|216|216|16.577|16.577|8.338|dce99cf9a4da864a|
|预触碰 SDR|216|216|16.184|16.570|8.338|87017f5e8c61f6fd|
|预触碰 HDR|216|216|16.185|16.570|8.338|dce99cf9a4da864a|

同一轮冷、热起步的摘要一致。合计两轮 52 段中新加入的 8 段减速测试有 7 段完整，另 1 段缺采集样本。全部 11,232 次输入各有一次写入，11,176 个画面变化间隔中有 25 个长间隔。21 个出现在 60 Hz 输入且含重复画面，其中 3 个还含空闲状态。余下 4 个出现在 120 Hz 或独立定时器且中间无采集样本。

## 同机 60 Hz 输入对照

临时链接基线的 cocoatrackpad.h、cocoatrackpad.mm 和 nativeimagepresentation.cpp，使用相同测试驱动交替运行四对 SDR。基线四段分别有 2、0、0、3 个长间隔，第二段还观察到 217 个画面变化。新版为 0、0、1、0 个长间隔，每段 216 个变化。详见 build/phase-fix/compare-control.log。旧路径也能复现该现象。有限样本与系统调度波动不足以证明概率降低，剩余长间隔无法仅凭应用写入和画面摘要定位到外层事务、合成或采集中的具体环节。
