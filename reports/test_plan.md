# 触控板与逐帧响应测试方案

## 任务与验收

以给定目录中的 `08.png`、`04.eps`、`07.gif` 分别覆盖原生静态图、EPS 转 PDF 的矢量图和 Qt 顺序动图。底部文件条须在播放中测试，顶部帧条悬停会暂停播放，不能替代。目录内其他文件作为缩略图来源。

|编号|用户动作|判据|
|---|---|---|
|P|从静止连续平移，或平移后切入惯性|从第一个移动包开始计数，120 次有效移动，起步前 12 个间隔及后续均检查。单独测有和没有 MayBegin 的情况。方向、总位移、末帧收敛及取消行为需通过轨迹测试。|
|Z|EPS 双指缩放|120 次有效缩放，120 个不同绘制状态，120 Hz 屏幕采样无长间隔。松手后恢复精确密度。|
|B|Previous Frame 与 Next Frame|从帧 0 向两个方向各走 16 步。倒退的中位数及最大值均不高于前进。逐一比对帧号、顺序解码像素和缓存上限。|
|S|播放 GIF 同时滚动底部文件条|每轮前后状态均为 Running，帧号变化，120 次移动、120 个不同绘制位置，120 Hz 屏幕采样无长间隔。|

120 Hz 的周期 T = 8.333… ms。按最近刷新周期归类，超过 1.5T 即 12.5 ms 记为长间隔。P、Z、S 各场景均测 3 轮，每轮都要求输入时钟和屏幕变化各 120 个且无长间隔。少样本也判未达到严格标准。单次 25 ms 算一个长间隔，因此长间隔数不能直接当作丢失帧数。另报实际频率、最大间隔和不同绘制位置数。单次长间隔即使源于系统或采集也保留，无法归因时标注证据不足。

## 偏序、对照和复现

1. 固定基线、样本、屏幕和探针。基线只加入测试代码，独立构建，保护原始实现。两版共用相同的 Qt、编译配置和显示器。
2. 可独立进行计时器模型、缓存和矢量画质测试。前台采样必须串行，编译和其他 GUI 测试不得抢占测试窗口。每轮等待 450 ms，超过 100 ms 的空闲停钟阈值。
3. 在 1280 × 840 逻辑点的前台窗口调用 CADisplayLink，每拍注入一次输入。平移和文件条通过 AppKit 本地事件监视器，缩放通过 Qt 原生手势事件。平移每步 6 点，三轮交替方向；惯性从第 11 步开始，补发抬指和动量开始。带 MayBegin 的组先等 65 ms。EPS 从适配倍率的 1.35 倍开始，前 60 步每次乘 1.009，后 60 步取倒数。文件条开启文件夹循环以免撞边。
4. 最后一次输入后保持原事件循环再走 6 拍，防止退出嵌套循环干扰尾帧。记录输入目标时间、模型变化次数、原生图层几何写入数或 Qt Paint 时看到的不同位置。按 ScreenCaptureKit 的 [displayTime](https://developer.apple.com/documentation/screencapturekit/scstreamframeinfo/displaytime) 计算间距，区别 [idle](https://developer.apple.com/documentation/screencapturekit/scframestatus/idle)、有效画面重复和没有中间样本。在视口或底部面板中央区域比较像素哈希，不录制光标，不保存截图。取前 120 次变化，播放结束前的额外 GIF 变化保留在原始日志中。可设置 `FOVELLE_CADENCE_WINDOW=1` 同时测应用窗口中央区域，文件条在该区域之外，故不启用第二探针。
5. 逐帧测试暂停在帧 0，等待 1 秒，先前进再复位并回绕至 839，直至 824。每步间隔 12 ms，从图形视图命令入口计至同步返回或异步 frameChanged，包含解码和同步槽，不含屏幕显示延迟。另开顺序读者读取全部 840 帧并核对选中帧。此项测预取后的响应，不包含打开后立即按键的冷启动。若对照组的 Next 时间明显波动，待其他测试退出后在相同环境下连续复测基线和修复版，分别列出结果。
6. 功能回归和测量均完成后才形成结论。失败轮次不能挑选删除。

在仓库根目录执行以下命令。基线可用 `git archive 286846b` 解包至独立目录，复制新版本的 `tests/tst_qviewtests.cpp` 和 `tests/performance_acceptance.inc`，用同样配置编译。脚本即使性能未过也会写出汇总并以非零状态退出。

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=ON -DFOVELLE_BUNDLE_GHOSTSCRIPT=OFF
cmake --build build --parallel 8
python3 tests/check_interaction_cadence.py build/tests/fovelle_tests '/Volumes/CRYSTAL/仓库/Fovelle App/test' build/cadence
ctest --test-dir build --output-on-failure
```

### 补充回放

在同一台机器上串行调用仓库的 `check_trackpad_formats.py`。此目录的文件名与旧夹具表不同，只替换名称和起始倍率。前 48 个包为 120 Hz 连续移动，之后拼接 `tests/data/pan/85.txt` 的实录混合节奏。每个文件 105 个输入包，按相同刷新周期合并后应为 102 次有截止时间的写入，含插值共检查 105 个屏幕位置。核对每次几何、交接、末端收敛和停钟，逐个报告缺样和重复。该回放的时间原点、窗口尺寸和输入方式与主测不同，不能合并统计。

```bash
cmake --build build --target FovellePanTest --parallel 8
PYTHONPATH=tests QT_QPA_PLATFORM=cocoa FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1 \
python3 - --images '/Volumes/CRYSTAL/仓库/Fovelle App/test' <<'PYTHON'
import check_trackpad_formats as f
f.ZOOMS = {"01.avif":4, "02.jpeg":2, "03.nef":1, "04.eps":48, "05.psd":3, "06.DNG":1,
           "07.gif":10, "08.png":1, "09.tiff":3, "10.svg":48, "11.webp":1, "12.ARW":1}
f.main()
PYTHON
```

对 `11.webp` 单独做交替对照。把上面的映射收窄为 `{"11.webp": 1}`，其余参数保持原样。每次启动新进程，按关、开、关、开依次执行。关闭时设置 `FOVELLE_DISABLE_IMAGE_PRELOADS=1`，开启时取消该环境变量。比较推迟邻图预加载前后的两组结果。再跑预加载窗口、可见延迟和取消测试，检查正常导航。

另在两版运行时启用 `FOVELLE_SDR_PERF_LOG=1`，取 EPS 日志中全部 `FOVELLE_SDR_PAINT duration_ms` 值，升序后以从零开始的 ⌊样本数 × 分位⌋ 作为下标。此组包含准备及收尾绘制，日志本身也会扰动时序，单独报告。

## 充分性论证与边界

从事件沿依赖图正向检查模型、绘制、采样，再从长间隔反查回调是否缺席、绘制是否合并、窗口与屏幕是否一致。仅测输入会漏掉定时器合并，单看绘制次数会把 GIF 自身刷新误算为滚动，单看屏幕也无法区分合成与采样缺失。三者交叉可以证伪各层的连续性。原生图层绕过 Qt 绘制，P 要求每轮 120 次图层几何写入。

起步的冷、热两条路径与持续、抬指两种序列构成 2 × 2 组合。另用确定性时钟和实际轨迹回放覆盖抖动、合包、恢复、反转、取消和变频。放大与缩小分别覆盖旧瓦片密度不足和覆盖不足。B 选择跨文件尾的最坏方向，帧号不能证明 GIF 合成正确，因此另用像素预言机。上述检查足以判定指定工作负载，不能证明任意文件、压力、系统合成或实体面板的绝对零掉帧。采集缺失与重复画面分开解释。
