# macOS 触控板平移测试完成报告

2026-12-18，基线 3e61f42，Apple M3 Pro，macOS 27.2.1，Qt 6.12.1，Release，Cocoa。只运行与本次修复相关的测试。未改系统刷新率，60 和 120 Hz 均为在最高 120 Hz 的同一内屏上请求的回调频率。

## 结果与边界

应用侧验收通过。已消除显示回调等待 Core Image 编码的同步调用，减少稳定 HDR 平移中重复的屏幕查询和图层属性写入。实际手指和面板零漏帧仍未验证。屏幕探针曾记录到缺样和重复，不能把应用测试通过等同于所有显示时序问题已消失。

- 新静态测试在原渲染器的同步等待处失败。修改后 6 项 HDR 静态检查通过。注入 160 ms 编码延迟时主线程可在编码未完成前接受另一位置，HDR 在途为 1，最终代际和位置正确，停止后显示链路暂停。第二次延迟中清空图片，新代提交、调度时间和在途数均为零。
- Release 构建 Fovelle、fovelle_tests、fovelle_scrollhelper_tests 通过。相关 CTest 15/15，54.17 秒，QtTest 无跳过。覆盖手势、比较、亮度和恢复链路、序列播放、导航、滚动条、显示计时与性能契约。额外 HDR 像素与原生显示 6 项、鼠标与缩放 8 项、SVG/EPS 15 项、比较与所有权 5 项通过，计数含初始化与清理。架构边界 8 项、防回弹 4 项通过。
- 构建有既有 QtSvg 最低系统版本及 QDragEnterEvent 弃用警告。未验证 macOS 15 部署。没有降低采样质量或增加 HDR 在途预算。稳定交互中屏幕亮度变化可能等到下一次原有 100 ms 监测才被发现。

## 同机对照

每轮 216 个合成的 AppKit 小数输入，更新和惯性各 108 步。先在原二进制复测，一轮准备持久表面超过 5 秒，另三轮稳态变化长间隔分别为 2、0、1，最后一轮还发生了两次代理绘制。增强探针与旧生产代码组合的四轮为 11、0、0、0，首轮 11 个间隔均包含完整重复样本。

改动后交替运行新旧版本各 6 轮。每步图层更新与累计位置相符，均无额外提交、代理绘制、重复 Qt 滚轮或稳态长间隔。下表为各轮分位数的中位数，单位为毫秒。测量从调用测试事件派发到返回，包含合成事件的构造，不包含真实设备排队或屏幕显示。

|120 Hz HDR|派发 P50|P95|P99|稳态最长变化间隔|
|---|---:|---:|---:|---:|
|原版|0.113|0.237|0.272|8.338|
|修复版|0.105|0.200|0.244|8.339|

这组对照中 P95 降低约 16%。两组都没有复现长间隔，不能据此估算物理掉帧改善比例。

## 整段严格检查

增加整段检查后，从首个输入到末帧排空，要求变化样本数等于输入数，并检查跨阶段和阶段内部间隔。屏幕变化依据中央区域缩小后的像素哈希，阈值取同期回调周期的 1.5 倍。完整重复、idle 和缺少中间样本是三类不同证据。以下为默认相位的修复版测量，长间隔均未从统计中移除。

|请求及后端|变化样本|长间隔|最长间隔 ms|结果|
|---|---:|---:|---:|---|
|60 Hz SDR|216|0|16.673|通过|
|60 Hz HDR|216|0|16.673|通过|
|120 Hz SDR|212|4|16.667|未通过|
|120 Hz HDR|216|0|8.339|通过|
|120 Hz SDR 追加三轮|每轮 216|0|8.339|通过|
|120 Hz HDR 追加三轮|每轮 216|0|8.339|通过|

120 Hz SDR 的四处异常在变化序号 10、16、17、18，区间内无任何中间样本，输入无长间隔。无法确认是采集遗漏还是显示未更新。之后的复测不能抹去这一轮。

## 相位实验

使用相同测试目标，另将基线的 cocoametalrenderer.mm 按同样的 Release 参数编译并优先链接，保持探针和其他代码一致。以下保留调试探针时的异常。

1. 回调内阻塞 6 ms 时，旧版和新版分别产生 30、47 个阶段内输入长间隔，整段分别有 39、55 个变化长间隔。该方式直接干扰了输入供应。阻塞 0、2、4 ms 的旧版变化长间隔为 19、0、1，新版为 0、0、0。
2. 换用 Qt 单次定时器，0、2、4 ms 下新旧版本均无长间隔。6 ms 下双方均在序号 2 记录一次 idle 和一次超目标回调。新版追加三轮有两轮出现相同异常，一轮通过。打开日志的独立跟踪轮有两处异常，第三个事件在前一事件约 11 ms 后才派发，下一间隔约 6 ms。该轮不参与耗时比较。
3. 最终版本用 NSRunLoop 单次定时器相对显示时间戳派发，避免在回调中休眠。零偏移仍在显示回调内立即派发。再次构建测试目标，重跑手势和 HDR 静态与动态三组 CTest，3/3 通过，30.64 秒。下表为最终探针的首轮 120 Hz HDR 对照。时间单位为毫秒，每格按 P50 / P95 / P99 排列。

|请求偏移|实测偏移中位数（新版）|旧版长间隔|新版长间隔|旧版顺序配对时差|新版顺序配对时差|
|---|---:|---:|---:|---|---|
|0|0.565|0|0|16.605 / 16.613 / 16.615|16.605 / 16.612 / 16.614|
|2|2.227|0|0|23.278 / 23.300 / 23.409|23.273 / 23.315 / 23.453|
|4|4.235|0|0|21.260 / 21.377 / 21.432|21.265 / 21.298 / 21.425|
|6|6.712|0|27|18.796 / 19.356 / 19.368|样本不足|

顺序配对时差只在变化数与输入数相等时计算，无法识别恰好互相抵消的漏采和额外变化。6 ms 新版异常轮收到了 188 次变化，27 个长间隔均包含完整重复样本，最长 16.671 ms。输入阶段内最长间隔 8.939 ms，216 步几何无延迟提交，没有测试回调晚于目标时间。这个目标时间不能等同于 Core Animation 实际合成截止点。

异常轮的变化序号为 3、6、7、8、83、86、89、100、103、138、141、144、147、148、149、152、155、158、161、164、167、170、173、176、179、182、185。各间隔内均有一个重复样本，不能据此确定物理面板是否重复扫描。

保持 6 ms 偏移交替复测新旧版本各 5 轮，10 轮全部通过，每轮 216 次变化，最长间隔 8.340 ms。新版的顺序配对时差 P95 为 19.346 至 19.362 ms，旧版为 19.337 至 19.363 ms。没有观测到整帧量级的额外延迟。单轮异常仍然无法归因，不足以证明显示侧掉帧率下降或上升。未完成每组 30 轮的硬件矩阵、真实手指输入、固定硬件刷新率与独立物理扫描验证。显示侧严格验收保持未通过。

## 复现

在仓库根目录执行。采样模式需要屏幕捕获权限和无遮挡的测试窗口。默认 CTest 不启动屏幕采集。设置 FOVELLE_STRICT_PAN=1 后，样本数不符、长间隔、无效的顺序配对会使测试失败。TRACKPAD_PAN 行中的 motion 覆盖整段，update_capture 和 momentum_capture 单列各阶段的稳态区间，late_ticks 记录显示驱动回调超目标情况。偏移范围为 0 至 8 ms。开启 FOVELLE_PAN_TRACE 会引入逐事件日志开销，仅用于独立诊断。

```bash
cmake --build build --target Fovelle fovelle_tests fovelle_scrollhelper_tests -j 8
ctest --test-dir build --output-on-failure -R 'GestureBursts|ScrollHelper|HDRInteraction|ComparisonStability|NativeZoomUpdateBudget|ViewportInteraction|PerformanceContracts|PerformanceVectorReuse|HDRNavigation|DefaultFitScrollBars|ScrollBarSeparation|ApplicationEvents|HdrHeifPlayback|PerformanceFrameStatistics'
python3 tests/architecture_boundaries.py
python3 tests/rubber_band_acceptance_static.py --output build/pan-rubber.json
export QT_QPA_PLATFORM=cocoa FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1
export FOVELLE_TEST_SUITE=WindowBehaviorTests FOVELLE_STRICT_PAN=1
for mode in native60 native120; do
    FOVELLE_TRACKPAD_PACING=$mode build/tests/fovelle_tests testTrackpadPan
done
for ms in 0 2 4 6; do
    FOVELLE_PAN_PHASE_MS=$ms FOVELLE_TRACKPAD_PACING=native120 build/tests/fovelle_tests testTrackpadPan:hdr
done
```

改动的 C++、Objective-C++、头文件及测试片段通过 clang-format 检查，git diff --check 通过。未运行全部仓库测试或旧版整套 HDR 质量审计脚本。
