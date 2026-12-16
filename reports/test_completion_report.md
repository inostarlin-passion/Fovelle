# 缩放和平移测试完成报告

## 本次修复 · 双指缩放和平移

**轨迹验收通过，持续 120 FPS 验收未通过。** 上一版本检查每步相对上一帧的偏差、终点和变化帧率。固定在同一点连续放大时，取整误差会逐步累积。反向缩回后偏移接近零，过程中却能偏出几十个逻辑像素。另一处差异来自触控板的精确滚动，主轴已有整数位移时，旧版在两轴都忽略了可以恢复的半步。

基线为 `2350816`，参考为 [qView 7.1](https://github.com/jurplel/qView/tree/7.1) 标签 `0ec246b`。在同一台 Mac、Qt 6.12.1、Cocoa、Release 下编译其原始视图和独立测试入口。校验视图源码与标签的 SHA-1 一致。参考项只比较视图输入到坐标的映射。Fovelle 在实际查看窗口分别加载 SVG、EPS、Qt 位图、原生 SDR、增益图 HDR，核对后端。无矢量 HDR 输出路径。输入通过 Qt 合成，未记录用户的真实手势，无法由此确定这些输入在日常使用中的频率或判断触控板到面板的总延迟。

| 同一轨迹的测量项 | qView 7.1 位图 | 修复前，五条路径 | 修复后，五条路径 |
|---|---:|---:|---:|
| 缩放最大单轴偏移（逻辑像素） | 0.498145 | 42.8808 | 0.498145 |
| 回程后锚点与起点距离（逻辑像素） | < 10⁻⁸ | < 10⁻⁸ | < 10⁻⁸ |
| 平移总量（预期 96，160） | (96, 160) | (64, 128) | (96, 160) |
| 平移最大单轴偏差（逻辑像素） | 0.5 | 末步已达 32 | 0.5 |

测试以滚动条 (800, 480)、焦点 (370, 240) 开始。120 步乘 1.0003，再 120 步乘倒数。旧版在 X 轴每步所需的初始滚动量为 (800 + 370) × 0.0003 = 0.351，逐步取整到零。理论峰值 1170 × (1.0003¹²⁰ − 1) ≈ 42.8808，与实测相符。平移每次输入像素量 (−1, −2) 和角度量 (−3, −5)，64 步累计。旧版每轴每次少 0.5，共少 32。此为刻意放大误差的可复现输入，数值不代表每次手势的平均偏差。

修复后与 [qView 的锚点处理](https://github.com/jurplel/qView/blob/7.1/src/qvgraphicsview.cpp#L305-L344)和[触控板处理](https://github.com/jurplel/qView/blob/7.1/src/qvgraphicsview.cpp#L197-L213)的这两项结果一致。新测试额外检查了每步倍率、换焦点、插入手动平移、反向惯性、单轴半步和不一致的事件数据。常规画面测试增加了整段相对初始点的检查，原有单步检查保留。

### 时间测量

在内建 120 Hz 屏上，用 CADisplayLink 驱动，按 [ScreenCaptureKit 的 displayTime](https://developer.apple.com/documentation/screencapturekit/scstreamframeinfo/displaytime) 统计视口中央像素发生变化的完整帧。记录的是 WindowServer 的画面采样，不能替代面板扫描测量。这里的 1.006 倍往返和整步平移沿用上次测试，单独验证时间表现，与上表的慢速手势分开。两版各三轮，按轮次交换先后顺序。每段 192 次输入，去除两端，使用中间 160 个周期。表中均为修复前 → 修复后，长间隔为每轮超过 12.5 ms 的次数。平稳要求覆盖预期周期、无长间隔且 P99 ≤ 8.5 ms，严格通过还要求原始 FPS ≥ 120。

严格通过 3/30 → 2/30，平稳通过 17/30 → 18/30，长间隔总数 109 → 99，比较脚本按预定门槛返回 1。两版输入均无长间隔，原生提交没有延迟或多余更新。以时间戳差的平均值倒数独立复核 FPS，再逐项复算长间隔和通过标志，结果一致。向上舍入接近 120 的数字会掩盖严格未通过的情况。另一方面，HDR 确有整周期缺失，无法只用计时精度解释。SDR 缩放及 HDR 两项的中位数在这批数据里均下降，不能宣称这次修复提高了整体帧率。

| 项目 | FPS 中位数 | 最低分段 FPS | 最差 P99 (ms) | 最大间隔 (ms) | 长间隔次数 | 平稳段数 | 严格段数 |
|---|---:|---:|---:|---:|---|---:|---:|
| SVG 平移 | 120.00022 → 119.99929 | 119.99960 → 119.99915 | 8.340 → 8.340 | 8.340 → 8.340 | 0/0/0 → 0/0/0 | 3 → 3 | 2 → 0 |
| SVG 缩放 | 119.99943 → 119.99957 | 119.99913 → 119.99942 | 8.340 → 8.340 | 8.340 → 8.340 | 0/0/0 → 0/0/0 | 3 → 3 | 0 → 0 |
| EPS 平移 | 119.99974 → 119.99923 | 119.99955 → 119.99910 | 8.340 → 8.340 | 8.340 → 8.340 | 0/0/0 → 0/0/0 | 3 → 3 | 0 → 0 |
| EPS 缩放 | 119.99971 → 119.99971 | 119.99958 → 119.99927 | 8.340 → 8.340 | 8.340 → 8.340 | 0/0/0 → 0/0/0 | 3 → 3 | 0 → 1 |
| Qt 位图 平移 | 119.24500 → 119.24500 | 117.73556 → 117.72123 | 16.669 → 16.667 | 16.670 → 16.673 | 0/1/3 → 3/1/0 | 1 → 1 | 1 → 0 |
| Qt 位图 缩放 | 119.99947 → 119.99970 | 119.99915 → 119.99922 | 8.340 → 8.340 | 8.340 → 8.340 | 0/0/0 → 0/0/0 | 3 → 3 | 0 → 1 |
| SDR 平移 | 110.18815 → 119.99971 | 107.16928 → 114.71656 | 16.673 → 16.672 | 33.333 → 25.006 | 11/1/17 → 0/0/6 | 0 → 2 | 0 → 0 |
| SDR 缩放 | 119.99922 → 118.49042 | 119.24499 → 117.73572 | 8.340 → 16.669 | 16.667 → 25.000 | 0/1/0 → 2/2/2 | 1 → 0 | 0 → 0 |
| HDR 平移 | 110.88550 → 109.43370 | 110.18825 → 107.16957 | 16.672 → 16.673 | 25.006 → 25.005 | 10/11/12 → 9/13/16 | 0 → 0 | 0 → 0 |
| HDR 缩放 | 107.92396 → 106.41483 | 106.32844 → 105.56904 | 25.002 → 24.999 | 25.005 → 33.334 | 11/15/16 → 16/10/19 | 0 → 0 | 0 → 0 |

### qView 参考采集

另将现有 `performance_display_probe.mm` 链接到临时 qView 7.1 测试入口。在独立 800 × 560 视图里使用同一纹理公式生成的 2400 × 1600 位图，先切至原始大小，放大 1.25 倍再预热 1.01 倍。以带阶段的滚动事件平移，按原生手势缩放。节奏、输入步数、窗口取样与统计程序同上。独立三轮的平移、缩放均没有长间隔，中位数为 119.99959 和 119.99954 FPS。参考程序报告读取器无法再次取得尺寸，按上游逻辑使用已解码位图尺寸，核验结果为 2400 × 1600。

再次按 SDR、HDR、qView 的顺序轮换首位，以降低运行次序的影响。三轮均无输入长间隔，变化帧结果如下。

| 视图 | 平移 FPS 中位数 | 平移长间隔 | 缩放 FPS 中位数 | 缩放长间隔 |
|---|---:|---|---:|---|
| qView 位图 | 118.49082 | 1/1/31 | 119.99968 | 0/0/0 |
| Fovelle SDR | 119.99942 | 0/0/31 | 119.99968 | 0/0/0 |
| Fovelle HDR | 113.20723 | 9/0/15 | 106.41480 | 18/0/24 |

第三轮 qView 和 Fovelle SDR 平移都出现了 31 次长间隔，采集结果有明显批次波动。不能据此断言两者的时间表现总有固定差距。qView 是独立位图视图，Fovelle 使用完整窗口，HDR 另用增益图和更高倍率，这里没有同条件的 qView HDR 参考。输入处理与提交均及时仍可见长帧，现有证据无法区分后续合成、系统调度与捕获环节的影响。临时测量入口在本机 `build/qview71-motion/src/main.cpp`，原始输出见 `build/motion-qview-*.log` 和 `build/motion-order-*.log`。

### 补充验证和复现

- 在首次修复后、增加比较窗口余量清理和整段漂移断言前，先做过一轮五路径预试。严格通过 2/10 → 0/10，平稳 5/10 → 5/10，长间隔 38 → 55。该轮 SDR 平移出现 23 次长间隔。两版均未出现原生几何延迟。保留该轮，未与正式三轮混算。
- 同一阶段另做了三轮带阶段的双指滚动，区分持续移动与惯性。每阶段 108 个整数输入，从第 5 个输入起统计。SDR 持续移动长间隔三轮分别为 0/0/0 → 0/1/0，惯性 8/0/0 → 0/0/0。HDR 持续移动 15/0/0 → 0/0/0，惯性 6/0/0 → 0/0/0。各阶段输入长间隔为零。所有步骤同步提交，无额外提交。该测试的整数输入没有触发半步差异，不能据此归因帧率改善。
- 基线轨迹测试五项均失败。最终 19 组 CTest 通过。额外 QtTest 执行结果为图像与矢量 25 通过、视口 33 通过、比较及轨迹 13 通过，均无失败或跳过。计数含初始化、清理及重复覆盖。应用和测试均已构建，clang-format 和 git diff --check 通过。构建器提示本机 QtSvg 的构建目标新于项目最低部署目标，实测仅限本机 macOS 27.2.1。
- 复现基线画面测试可用 `2350816` 原有的 `testInteractionFrames`。本机保存的基线程序已含初版独立轨迹测试，画面测试仍用原有的单步断言。候选多一次整段坐标检查，采样窗口和判定线相同。运行以下参考程序需有 qView 7.1 标签和 Qt 6 环境，单独的临时目录用于替换测试入口，不改动原仓库。画面测试需要本机录屏权限。

```sh
ref=$(mktemp -d)
git -C ../qView archive 7.1 | tar -x -C "$ref"
cp tests/qview71_trajectory.cpp "$ref/src/main.cpp"
cp tests/trackpad_trajectory.h "$ref/src/"
(cd "$ref" && qmake6 qView.pro CONFIG+=release CONFIG+=qv_disable_online_version_check CONFIG+=NO_COCOA CONFIG-=app_bundle && make -j8 && bin/qView)

cmake --build build --target fovelle_tests Fovelle --parallel 8
export FOVELLE_TEST_SUITE=WindowBehaviorTests QT_QPA_PLATFORM=cocoa FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1
build/tests/fovelle_tests testTrackpadTrajectory testCompareGestureOwnership testCompareTrackpadPan
FOVELLE_TRACKPAD_PACING=display build/tests/fovelle_tests testTrackpadPan:sdr
FOVELLE_TRACKPAD_PACING=display build/tests/fovelle_tests testTrackpadPan:hdr
python3 tests/compare_interaction_frames.py build/tests/motion_before build/tests/fovelle_tests --rounds 3 --output build/motion-final.json
```

本机日志在 `build/motion-{before,ref,ctest-full,vector-full,view,comparison,scroll}.log`，预试和正式时间戳在 `build/motion-display.json`、`build/motion-final.json`。原始数据随构建目录保留。新增的[共用轨迹](../tests/trackpad_trajectory.h)、[参考程序](../tests/qview71_trajectory.cpp)和[测试入口](../tests/performance_acceptance.inc)可复跑。

---

## 历史记录 · e2071c6 到 2350816

以下为上一次性能优化报告，文中的“最终版”指本次修复前的版本。

**严格验收未通过。** 在内建 120 Hz 屏上，两版均只有 3/30 段同时满足未舍入的变化帧率 ≥ 120 FPS 和平稳性要求。仅按刷新周期覆盖、P99 和长间隔判定，基线通过 23/30 段，最终版通过 18/30 段。最慢捕获间隔由 25.000 ms 增至 33.333 ms。优化减少了重复绘制和提交等待，未证明整体显示更平稳。

### 三轮画面实测

表中为原始基线 → 最终版。每项各 3 段，最差 P99 为三段 P99 的最大值，长间隔是超过 12.5 ms 的捕获间隔总数。平稳条件为覆盖采样窗口内预期周期、P99 ≤ 8.5 ms、没有长间隔。显示值保留五位小数，严格判定使用原始数据。

| 项目 | FPS 中位数 | 最低分段 FPS | 最差 P99 (ms) | 最大间隔 (ms) | 长间隔数 | 平稳段数 |
|---|---:|---:|---:|---:|---:|---:|
| SVG 平移 | 119.99988 → 119.99969 | 119.99983 → 119.99918 | 8.340 → 8.340 | 8.340 → 8.340 | 0 → 0 | 3 → 3 |
| SVG 缩放 | 119.99939 → 119.99935 | 119.99936 → 119.99911 | 8.340 → 8.340 | 8.340 → 8.340 | 0 → 0 | 3 → 3 |
| EPS 平移 | 119.99958 → 119.99968 | 119.99930 → 119.23973 | 8.340 → 8.340 | 8.340 → 16.667 | 0 → 1 | 3 → 2 |
| EPS 缩放 | 119.99944 → 119.99966 | 119.99922 → 118.50864 | 8.340 → 16.664 | 8.340 → 16.669 | 0 → 2 | 3 → 2 |
| Qt 位图 平移 | 119.99948 → 119.99936 | 119.99931 → 119.24497 | 8.340 → 8.338 | 8.340 → 16.667 | 0 → 1 | 3 → 1 |
| Qt 位图 缩放 | 120.00000 → 119.99975 | 119.99928 → 119.99952 | 8.340 → 8.340 | 8.340 → 8.340 | 0 → 0 | 3 → 3 |
| 原生 SDR 平移 | 119.99963 → 119.99971 | 119.99944 → 119.99969 | 8.338 → 8.338 | 8.339 → 8.338 | 0 → 0 | 3 → 3 |
| 原生 SDR 缩放 | 119.99969 → 118.49085 | 118.49014 → 117.73602 | 16.667 → 16.663 | 16.672 → 16.667 | 2 → 5 | 2 → 1 |
| 原生 HDR 平移 | 107.92429 → 110.18840 | 102.64121 → 108.67898 | 16.673 → 16.673 | 24.995 → 33.333 | 48 → 36 | 0 → 0 |
| 原生 HDR 缩放 | 101.13160 → 99.49342 | 95.09434 → 96.30536 | 16.670 → 25.000 | 25.000 → 33.333 | 77 → 77 | 0 → 0 |

SVG 两项、Qt 位图缩放和原生 SDR 平移三轮均覆盖全部周期。119.999 级别的数值与标称值差距很小，但未向上取整算合格。另有明确的长间隔。HDR 平移的中位数提高，HDR 缩放和 SDR 缩放的中位数降低。两版长间隔分别占 127/4641 和 122/4636，其中最终版有 113 次出现在 HDR。三轮的差异不足以支持所有路径都有改善。第二轮 EPS 缩放还出现了两次输入回调长间隔。第三轮 Qt 位图平移只采到 159 帧，即使相邻间隔没有超过 12.5 ms，依旧未达到覆盖要求。

### 应用侧变化与代价

每段原生测试的 192 次输入中，旧版全部在事件返回时仍未提交当前几何，最终版全部在返回前完成正确的边界提交。两种原生路径各做平移和缩放、各三轮，共 2,304 次。旧版的延后提交不等同于丢失 2,304 帧。最终版原生捏合期间的隐藏 Qt 视口 Paint 为 0，结束后每段 1 次，静止观察期无额外几何提交。

| 项目 | 每轮基线长间隔数 | 每轮优化后长间隔数 | Qt Paint 总数 | 输入 P99 中位数 (µs) |
|---|---:|---:|---:|---:|
| SVG 平移 | 0、0、0 | 0、0、0 | 631 → 600 | 173.8 → 185.3 |
| SVG 缩放 | 0、0、0 | 0、0、0 | 653 → 604 | 170.5 → 228.5 |
| EPS 平移 | 0、0、0 | 0、1、0 | 632 → 600 | 176.5 → 179.2 |
| EPS 缩放 | 0、0、0 | 0、2、0 | 583 → 581 | 135.4 → 162.7 |
| Qt 位图 平移 | 0、0、0 | 1、0、0 | 576 → 576 | 138.9 → 141.6 |
| Qt 位图 缩放 | 0、0、0 | 0、0、0 | 576 → 576 | 199.9 → 188.8 |
| 原生 SDR 平移 | 0、0、0 | 0、0、0 | 0 → 0 | 140.2 → 160.4 |
| 原生 SDR 缩放 | 0、0、2 | 3、0、2 | 576 → 3 | 255.5 → 317.4 |
| 原生 HDR 平移 | 16、22、10 | 10、12、14 | 0 → 0 | 202.0 → 256.1 |
| 原生 HDR 缩放 | 20、24、33 | 23、31、23 | 576 → 3 | 275.7 → 366.2 |

总 Paint 从 4,803 次降到 3,543 次，减少 26.2%。该计数包括结束后 150 ms 内的恢复和细化。输入耗时按每段 192 个事件的同步派发取 P99，再取三段中位数。原生更新移到了输入返回之前，增加了同步成本。候选所有分段的输入 P99 最大为 369.708 µs。该耗时不含后续合成和屏幕扫描。

### 设备和复现条件

2026-12-17，Apple M3 Pro，内建 3456 × 2234 Liquid Retina XDR，探针报告上限 120 Hz。macOS 27.2.1，Qt 6.12.1，arm64、CMake Ninja Release、Cocoa。测试时检查到接入交流电、低电量模式关闭。应用及测试均构建成功。链接器提示本机 QtSvg 构建目标为 macOS 27.0，高于项目部署目标 15.0。未验证本机构建在旧版系统上的部署。

基线为 `e2071c6` 的生产代码加本次测量用例，保存在 `build/tests/frames_before`。候选为当前工作区的 `build/tests/fovelle_tests`。两版使用相同的手势、计时、采样和图像。二次优化时增加了 Paint 阶段计数和采样后的中断恢复断言。旧版在两个原生用例的采样完成后触发预期的即时提交失败，对照脚本拒绝其他失败和缺行。

- 窗口请求 800 × 560，禁用按图调整窗口大小和 1:1 像素模式。SVG、EPS 各为 2400 × 1600 的 160 矩形文档。Qt 内存图和原生 PNG 共用 2400 × 1600 纹理。HDR 使用仓库的 256 × 128 [gain-map.jpg](../tests/data/portable-hdr/gain-map.jpg)，哈希与清单一致，检查了持久表面、增益图和 RGBA16Float。测试夹具固定显示余量 4，未测面板亮度。矢量输出为 SDR，SVGZ 共用 SVG 绘制逻辑，没有独立压缩文件或矢量 HDR 的帧率数据。
- 初始倍率为 HDR 12 倍，其他 1.25 倍。窗口激活并预热后，通过 Qt 派发合成原生手势。平移每步 ±(6,3)，缩放因子 1.006 及其倒数，锚点偏离中心 (43,−27)，每 24 步换向。每段 192 步，三轮共 11,520 步，两版各 5,760 步。每种后端独立进程，轮次间交换两版先后顺序。原生输入逐步核对最终边界，所有路径检查位移、倍率和锚点。
- 按[测试方案](test_plan.md)截取运动中间的 160 个输入周期。记录 [CADisplayLink 回调](https://developer.apple.com/documentation/quartzcore/cadisplaylink)和 ScreenCaptureKit 的[完整帧](https://developer.apple.com/documentation/screencapturekit/scframestatus/complete)，对视口中心的 192 × 128 样本计算像素摘要。只统计摘要发生变化的 [WindowServer 显示时间](https://developer.apple.com/documentation/screencapturekit/scstreamframeinfo/displaytime)，不保存截屏。FPS 为相邻间隔数量除以其总秒数，P99 取最近秩。脚本以未舍入的结果判定，另用原始时间戳差分交叉检查统计量。
- 采集观察合成输出，可能漏样或受遮挡。原生提交、Qt 绘制、采集和物理扫描属于不同阶段。不能把前两项当成显示 FPS，也不能由单次捕获缺口断言具体掉帧位置。没有光学测量，也未涵盖每种文件、全屏、高负载、冷启动或超出持久表面预算的大图。

### 迭代和交叉检查

第一版修复了几何提交和矢量复用，独立进程三轮采集的长间隔从 191/4569 降到 159/4605，但其中原生 SDR 缩放从 3 次增至 7 次，原生两条路径每 192 步缩放还会触发 192 次 Qt Paint。第二版将原生捏合时的隐藏视口暂停绘制，保留手势结束后的恢复绘制。上表只比较原始生产基线和最终版。

首次按同一进程连续采集时，最后运行的后端出现更多长间隔。分进程也未完全消除这种现象。依照 [Apple 的队列说明](https://developer.apple.com/documentation/screencapturekit/scstreamconfiguration/queuedepth)，临时将采集队列从 3 改为 8 做对照。首版单测 HDR 时两种深度各 3 轮均无长间隔，但在五路径顺序采集中深度 8 的 HDR 平移、缩放仍分别出现 15、23 次长间隔。正式数据统一用原深度 3。没有据此认定采集队列是唯一原因。

最终版再用独立的 NSTimer 按标称周期驱动一轮。两版输入均无长间隔，画面长间隔从 47/1537 降到 34/1555。HDR 平移从 105.57 到 110.94 FPS，缩放从 102.53 到 104.91 FPS，仍未达标。该轮 HDR 缩放变化方向与主对照不同，无法断言缩放帧率稳定提高。

仅运行 HDR 三轮，平移中位数为 107.92 → 107.92 FPS，缩放为 104.91 → 95.85 FPS，长间隔合计 106 → 128 次。为排除 Python 启动方式的影响，再从 shell 按相同的先后顺序直接启动两版 HDR 用例三轮，平移为 104.91 → 100.38 FPS，缩放为 96.60 → 98.87 FPS，长间隔合计 173 → 154 次（本机 `build/pinch-direct.log`）。预试中单独 HDR 的无长间隔结果没有稳定复现。不同批次结论方向不一致，保留全部批次。现有数据确认应用同步提交和 Qt 重绘的变化，无法把剩余长间隔进一步归因于某一段合成、系统调度或捕获。要确认物理呈现还需与同一时间窗内的合成追踪或独立高速录像核对。

### 功能和画质回归

- 17 个相关 CTest 组、追加注册的 2 个 CTest 组均通过，覆盖比较、滚动、缩放、矢量缓存、HDR 导航和交互等。新统计自测会拒绝空输入、非递增时间戳、边界缺帧和内部丢帧。低于 120 的无缺帧序列只通过平稳性检查。
- 另运行 ImageLoaderTests 23 项、GraphicsViewTests 31 项，计数剔除各组初始化和清理，均通过，无跳过。部分用例与 CTest 重合。SVG、EPS 拖动首帧均全视口绘制，残影检查各 0/4800。矢量线程 CPU 预算在 1728 × 984、DPR 2 的视口上各取 120 次，EPS 平移和缩放 P99 分别为 0.921、0.811 ms，SVG 分别为 0.353、0.366 ms，均小于 8.333 ms。
- 测试先复现了原生更新推迟、缩小仍排队、相邻预取深度为 2 和捏合仍在绘制 Qt 代理。修改后，连续预取深度为 1，命中新块后为 0，缩小停止后重新生成精确密度的图块。手势结束、丢失结束事件和切换到剪贴板图像均恢复 Qt 更新，事先由外部关闭的视口保持关闭。
- `performance_contract.py`、矢量静态测试 7 项、修改过的 C++ 文件 clang-format 检查及 `git diff --check` 通过。未运行全部历史扩展套件。功能测试结果不能代替硬件帧率验收。

### 复现与证据

在具备项目构建依赖、屏幕录制权限和 120 Hz 显示器的 Mac 上运行。保持测试窗口可见且无遮挡，不同时运行其他图形测试。以下从基线导出独立源码，只叠加本次测试，避免切换当前工作区。Qt 和 Sparkle 等依赖按本机项目配置提供。

```bash
base=$(mktemp -d)
git archive e2071c6 | tar -x -C "$base"
cp tests/{CMakeLists.txt,performance_acceptance.inc,vector_performance_acceptance.inc,tst_qviewtests.cpp,compare_interaction_frames.py,test_interaction_frames.py} "$base/tests/"
cmake -S "$base" -B "$base/build" -G Ninja -DBUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Release -DFOVELLE_BUNDLE_GHOSTSCRIPT=OFF
cmake --build "$base/build" --target fovelle_tests --parallel 8
cmake -S . -B build -G Ninja -DBUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Release -DFOVELLE_BUNDLE_GHOSTSCRIPT=OFF
cmake --build build --target Fovelle fovelle_tests --parallel 8
before="$base/build/tests/fovelle_tests"
after=build/tests/fovelle_tests
python3 tests/compare_interaction_frames.py "$before" "$after" --rounds 3 --output build/pinch-display.json
python3 tests/compare_interaction_frames.py "$before" "$after" --mode timer --rounds 1 --output build/pinch-timer.json
python3 tests/compare_interaction_frames.py "$before" "$after" --backend hdr --rounds 3 --output build/pinch-hdr.json
ctest --test-dir build -R 'Fovelle(GestureBursts|ViewportInteraction|Performance|SvgCss|NativeZoom|HDRInteraction|HDRNavigation|DefaultFit|FillWindow|ScrollBarSeparation|ComparisonStability|SettingsGeneralScrollbar|HdrHeif)' --output-on-failure
FOVELLE_TEST_SUITE=GraphicsViewTests "$after" testVectorInteractionPaintCpuBudgetFor120Hz testVectorDragFrameBudgetForEPSAndSVG testVectorPaintClearsStalePixelsBeforeTileReady
python3 tests/vector_performance_static.py
```

[对照程序](../tests/compare_interaction_frames.py)的退出码 1 表示存在未达标段，运行时异常另有错误信息。普通 CTest 不需要录屏权限。原始时间序列和逐项数据在本机 `build/pinch-{display,timer,hdr}.json`，初版在 `build/frames-display.json`。构建、功能和画质日志见 `build/pinch-build.log`、`build/frames-ctest-full.log`、`build/frames-vector-full.log`、`build/frames-view.log`、`build/pinch-ctest-extra.log`。这些构建产物由 Git 忽略。源码中的[帧测试](../tests/performance_acceptance.inc)、[矢量缓存测试](../tests/vector_performance_acceptance.inc)和[统计自测](../tests/test_interaction_frames.py)可重新生成证据。
