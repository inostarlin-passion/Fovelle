# 触控板平移测试方案

## 2026-12-21 任意格式、各平移阶段

任务是定位 macOS 触控板平移偶发停顿，修复能稳定复现的缺口，验证跟手性、惯性连续性、终点和中断行为。把格式按实际呈现路径分组，起手、持续接触、松手、惯性、减速收尾、下一操作打断均纳入。全程禁用 Instruments。旧版取 `427057d`，相同输入分别喂给两版。以输入序号正向追踪到计划位置，再从采样时刻反查每次写入、调度和事件。每层独立验收。

| 层次 | 判据 |
| --- | --- |
| 确定性调度 | 在 60、120、240 Hz 模拟起手跨档、回调丢失、补偿超时、变频、重试、批次交接。只处理经确认的相邻刷新。一个机会最多写一次，错过截止时间不得回填。真实稀疏输入保留原间隔。 |
| 位移与交接 | 验证 7 段 JPEG、17 段 DNG 固定轨迹的早晚切换及不同提交顺序。对两份完整记录，逐次采用当时裁剪后的位移和实际切换时间，在有效惯性首末写入间以 120 Hz 采样。检查重复点、终点、方向、反转和中断，不把尾段加时当作零代价。 |
| 因果对照 | JPEG 第 3、85 段分别运行三轮，屏幕和独立窗口分开采集。旧版固定重复位置必须复现，新版相同位置每轮均须变化。两版比较区间相同。另核对新版收尾之后的精确终点。 |
| 完整回放 | 逐包核对时间戳、阶段、裁剪后坐标和写入引用。每个期望机会写入一次，余量为正，早晚档正确。按预定的刷新网格包含收尾，逐格只允许一条 changed 样本。相同起始画面的有序像素摘要须一致。第 33 段 JPEG 和第 114 段 DNG 同时跑早晚两档。 |
| 跨格式 | 16 份外部样图，各用 48 次持续双轴移动衔接第 85 段。105 个事件中有 103 个非零输入，按预定合并得到 102 次写入和 105 个显示位置。校验全部逻辑坐标、终点 (−23, −835)、时钟停止。Qt 另查实际绘制位置、无反向、前 55 次精确跟手、视口更新恢复和 GIF 换帧。 |
| 兼容性 | EPS 整像素双轴平移复用与全新绘制逐像素相等，非对齐时回退。换背景后透明区域仍一致。覆盖重入、缩放、滚动条、比较模式、预加载恢复、动图播放和 HDR 交互。 |

每个缺样、多样本、重复、空闲或无可比的早档对照都使相应严格用例失败。无样本无法确定该时刻屏幕的内容。屏幕采样固定取原生切换后半周期，独立窗口按切换对齐。跨格式 Qt 屏幕采样用本机实测的目标后两周期。禁止逐段寻找最佳相位、拼接多轮或丢弃失败结果。当前设备和采样路径不能覆盖所有解码器、真实手指运动和物理扫描。

### 复现

使用已有 Release 配置，开启 BUILD_TESTS。显示测试需要内建 120 Hz 屏、屏幕采集权限和无遮挡的前台窗口。串行运行，期间不要编译。固定轨迹无需原始录制目录，去掉两个 `--session` 即可。原始完整轨迹和外部样图留在本机。下列命令的路径可按实际数据位置替换。

```bash
cmake --build build --target Fovelle FovellePanTest fovelle_tests fovelle_pan_motion_tests fovelle_pan_timing_tests --parallel 8
ctest --test-dir build -R 'Fovelle(PanMotion|PanTiming|GestureBursts|NativeZoom|ViewportInteraction|ScrollHelper|HDRInteraction|HDRNavigation|ComparisonStability|Performance|SvgCss|DefaultFitScrollBars|ScrollBarSeparation|Preload|HdrHeifPlayback)' --output-on-failure
s="$HOME/Downloads/Fovelle-Pan-Tests"
j="$s/pan-20261220-152718-727-62227"
h="$s/pan-20261220-171730-465-89275"
d='/Volumes/CRYSTAL/仓库/Fovelle App'
build/tests/fovelle_pan_motion_tests tests/data/pan "$j/timeline.jsonl"
build/tests/fovelle_pan_motion_tests tests/data/pan "$h/timeline.jsonl"
python3 tests/check_pan_replay.py --session "$j" --display-sample --rounds 3
python3 tests/check_pan_replay.py --session "$h" --dng "$d/hdr_test/2.DNG" --display-sample
python3 tests/check_pan_replay.py --session "$j"
python3 tests/check_pan_replay.py --session "$h" --dng "$d/hdr_test/2.DNG"
python3 tests/check_trackpad_formats.py --images "$d/test"
python3 tests/check_pan_pacing.py --handoff-only
python3 tests/check_pan_pacing.py --deadline-only
QT_QPA_PLATFORM=cocoa FOVELLE_TEST_SUITE=ImageLoaderTests build/tests/fovelle_tests testVectorPaintTimingClockIsolation testVectorPresentationFrameBudget testVectorDisplayTargetSwitch testVectorRequestBurstAndDestruction testEpsPanPixelGrid testEpsPanPartialTile testEpsPanPaintBudget testEpsPanTileReuse testSvgPanPixelGrid testSvgPanPartialTile testSvgPanOpaqueTile
```

可用 `--verify-only` 和脚本输出的目录复核回放或跨格式结果。隔离第 3、85 段时，分别在两个构建目录用 `build/tests/FovellePanTest.app/Contents/MacOS/FovellePanTest --output <新目录> --replay tests/data/pan/3.txt --seconds 7` 运行，替换编号并在屏幕采样轮次加 `--display-sample`。外部序列在播放时替换原生图层的情形还需要单独的平移用例。

## 2026-12-20 画面长间隔归零

以 baf8354 为对照。使用内置 120 Hz 屏、Release 版、串行运行，禁用自动更新。全程不用 Instruments。

1. 样本目录为 /Volumes/CRYSTAL/仓库/Fovelle App/test。逐一打开所有 16 份非隐藏图片，沿用性能测试暂停动图以隔离相机移动。窗口 960 × 690，双轴留足移动空间，选择能看见图案的区域。另用同目录 06.DNG 和 13.JPG 重测最大化双窗口、切换前台。核对文件内容与上一轮样本一致。
2. 沿用 checkInteractionFrames 的平移和捏合轨迹，各 192 步，截取中间 160 个输入对应的既有时间窗，不剔除内部异常值。每组都须有 160 个有序输入、160 次实际画面变化、按时长折算为 160 个 120 Hz 周期、相邻变化大于 12.5 ms 的次数为 0。保留滚动位移、缩放锚点、原生几何提交和额外写入断言。每轮独立记录，不把不同轮的通过片段拼成一轮。缺样和重复另行分析。全目录需完整通过一轮，上一轮有缺口的双窗另做三轮验证。
3. 离线构造 60、120、240 Hz 刷新、同周期替换、已过期的历史、无效时钟、平移与缩放交错和非对角矩阵。验证每个切换点两侧的值，时间误差小于 1 ns。保留真实触控板回放。故意删除一个采样、交换时间、制造长间隔或少提交一步都应被验收器拒绝。
4. 回归原生手势、触控板、HDR、矢量和视口测试。对异常沿输入与显示两端检查，修订方案后重复同一轨迹。范围是上述可复现实验，不能证明所有操作系统负载下都无丢帧。

充分性来自独立的模型和屏幕两重检查。模型核对每个输入是否准确提交，显示检查能发现提交之后的停顿。单图覆盖文件格式和不同绘制路径，双图保留焦点及资源共享因素。严格计数防止只靠降低频率、少采首尾样本或平滑统计数字消除长间隔。

追加矢量往返、紧贴页边后沿页内移动、连续放大、收手精度断言。瓦片已包含页边时，沿页面内侧移动 6 个设备像素不能再次请求整片。用同一采集配置和测试代码分别链接修复前后的渲染代码，完整跑目录。原始显示流记录有变化、重复和空闲时间戳。若旧版与新版都无法取得某次刷新的样本，仍按实际变化间隔计算，不能用模型或邻帧补齐。

若仍有缺口，将记录其他采集状态，并对照独立窗口采集。独立窗口结果不能替代屏幕，所有失败仍按原口径记录。

隔离实验与常规桌面分开统计。测试进程自带静态背景，覆盖可用桌面，测试结束即销毁。只在手势前等待桌面稳定，每次手势仍为 192 步。

追加双窗反序和启动实验，各自完整三轮，按实际执行顺序校验。空回调组不提前移动或缩放图片。正式验收保持原顺序。

在 60、120、240 Hz 下新增 192 步滞后一周期的时间序列，交替使用当次和前次刷新，验证切换时刻误差小于 1 ns、保留旧值及未来终点。超出四分之一周期容差的旧时钟必须退回。用内存时序记录重算 PSD 的真实序列。最终用仓库原有的屏幕采集参数及正常桌面完整重测。

附加活动优先级实验与正式成绩分开。在临时程序里以手势驱动周期为活动范围，使用同一测试脚本和原采集器。若仍出现长间隔且收益不明确，保留原产品进程策略。

在同一桌面交替比较定时切换和立即提交，每个原生文件都执行同一对平移和缩放。单图按文件交换先后，双窗按轮次及焦点交换先后。比较原生路径各自的总长间隔、应用提交和重复，矢量与 Qt 也完整计入各自总数。

## 2026-12-20 双窗口 HDR 交互验收

基线为 b0f9e0a，使用 Release 构建和 Cocoa 前台串行测试。先写测试，确认它能识别旧版失败，再改生产代码。历史单图预算上限断言由本次取消预算的要求取代。

1. 用便携 HDR 样图测试预加载余量充足和耗尽两种状态。仅在账本模拟超过旧上限的占用，验证此时预加载被拒、显示仍成功、几何更新不增加 Metal 提交，释放租约后余量恢复。静态检查覆盖开图和最终表面的 512 MiB 限制、行宽复核和代次保护。用已有双 16K 真实分配用例验证超过旧单图阈值的缓存。
2. 两个 MainWindow 同时保留增益图 JPEG 和 DNG。依次让两窗取得焦点，核对亮度稳定、焦点切换、全精度图层及两窗的独立几何。每个前台窗口分别发 48 步平移与 48 步捏合，每个有效输入对应一次正确的图层几何，锚点误差每轴至多半点，额外提交和新增 Metal 交互提交均为 0。保留失焦窗口的 SDR 端点，验证其也能复用图层。默认用仓库样图，另以 FOVELLE_HDR_JPEG_SAMPLE 和 FOVELLE_HDR_RAW_SAMPLE 指定原件。
3. 独立运行应用，两个文件顺序均测，另测单开 DNG。核实真实屏幕、窗口数、解码类型、亮度和几何计数，每窗稳定后的 48 步应全部合成。再用显示回调驱动原件手势，分别记录输入、应用提交和屏幕变化，采样可用时与旧版对照。以相同采样区间内每种操作在两图上的画面变化数均提高且长间隔减少为性能目标。超过 12.5 ms 计长间隔，单独报告缺样，不将提交数解释为帧率。
4. 回归原有亮度、切焦、平移时序、缩放、比较、预加载及静态测试。检查新旧代码差异和工作区状态。

充分性依据是从输入、资源和输出三端相互核对。模拟耗尽把预算与物理解码速度分离，超大图单独检出固定字节门槛，双窗换焦排除仅第二张或仅一种格式生效。逐步几何和 Metal 计数可识别冻结、丢步或重绘，屏幕采样可暴露提交后停顿。测试覆盖所报场景及直接依赖，不外推到任意硬件、内存耗尽或所有真人输入。

## 2026-12-20 17:17 DNG 惯性回放

**目标和约束**　用第二次真人采集定位并修复触控板惯性的停顿和跨步。保留手指响应、原生双轴位移、边界约束及当前刷新节奏。禁止外推、统一推迟一帧或启用 Instruments。原始数据只读，自动回放写到构建目录。

**验收**

1. 以手指 Began 分段，保留没有惯性的第 156 段的编号。核对标记前最近已开始的 9 段，以及 118、169、185、62、131、132、133、172。核对原始时间差、两轴、阶段、倍率、起点和终点。第 119 段完全受限的三包不能产生写入，第 131 段沿右边缘移动。
2. 先从重复画面经计划切换、几何写入追溯到输入时间和实际分派，再把原输入送入相同调度器检查每个刷新位置。离线分别走 D + 0.5T、D + 1.5T，每种检查四种事务到达顺序。逐点一致，无重复或倒退，有长间隔的轨迹首 500 ms 相邻步长之比小于 1.5。实际末帧精确落在原生终点。另测同轮抬手、重新接触、反向、恢复稳定、60/120/240 Hz 和小数输入。
3. 将整份真人时间线作为可选第二个参数，使用每次有效写入的实际时间、坐标与切换时段复算，统计每段第一次至最后一次惯性写入间的位置重复。单独报告最后一次写入后尚余的插值周期。此项用于 120 Hz 的单窗记录，不能测量物理面板。
4. 前台回放串行运行。DNG 抽取 17 段并将第 114 段再走一次晚切换。每个刷新位置应有且只有一个对应的变化样本，哈希不能重复，早晚对照的初图及过程摘要逐个相等。缺样独立记为失败，不能用邻帧或另一次运行补齐。第 169、185 段的空结束包落在末次移动的下一个周期，包含这个收尾位置。
5. DNG 的自动回放在 HDR 表面就绪后先用纵向滚动条移回记录起点，再静置至少四个刷新周期。准备阶段不产生触控板输入，所有正式事件沿原始时间轴运行。真人模式没有预滚动。JPEG 的 5 段 6 个用例仍按下节执行。

在原 120 Hz 屏幕和原窗口尺寸运行，保持窗口无遮挡。命令中的最后两行分别采集屏幕中央和独立窗口。

```sh
session="$HOME/Downloads/Fovelle-Pan-Tests/pan-20261220-171730-465-89275"
dng="/Volumes/CRYSTAL/仓库/Fovelle App/hdr_test/2.DNG"
cmake --build build --target Fovelle FovellePanTest fovelle_pan_motion_tests fovelle_pan_timing_tests fovelle_tests -j 8
ctest --test-dir build --output-on-failure -R 'FovellePan(Timing|Motion)'
build/tests/fovelle_pan_motion_tests tests/data/pan "$session/timeline.jsonl"
python3 -u tests/check_pan_replay.py --session "$session" --dng "$dng" --display-sample
python3 -u tests/check_pan_replay.py --session "$session" --dng "$dng"
```

## 第 101、102 段惯性与独立晚切换回归

使用 2026-12-20 15:27 真人记录，原始会话只读。先运行确定性测试，再在 macOS 120 Hz 前台串行运行窗口采样，保持指定 JPEG 和原显示比例。不启用 Instruments。

```sh
cmake --build build --target Fovelle FovellePanTest fovelle_pan_timing_tests fovelle_pan_motion_tests fovelle_tests -j 8
ctest --test-dir build --output-on-failure -R 'FovellePan(Timing|Motion)'
python3 -u tests/check_pan_replay.py --rounds 3 \
  --session "$HOME/Downloads/Fovelle-Pan-Tests/pan-20261220-152718-727-62227"
python3 -u tests/check_pan_replay.py --rounds 3 --display-sample
python3 tests/check_manual_pan.py
python3 tests/check_pan_pacing.py --handoff-only
python3 tests/check_pan_pacing.py --deadline-only
python3 tests/check_pan_pacing.py
```

- `tests/data/pan/*.txt` 每份记录一段手势。以非惯性 Began 从 1 编号，保留非零位移、抬指和惯性结束。首行为缩放倍率、移动前图像左上角 x 和 y。随后各行为相对分派纳秒、相对 AppKit 事件纳秒、dx、dy、手指阶段和惯性阶段。两套时间各以首包为零。`--session` 可选，提供时逐条校验两个时钟、位移、阶段、初始几何和最终坐标。
- 确定性测试按记录的分派时刻和刷新分组运行真实调度器，模拟本次、下次及两种交替到达顺序。早晚两种切换均应得到同一轨迹。第 101、102 段保留原先 36、41 个超过 1.5T 的写入间隔，分别覆盖 144、143 个互异的惯性位置。前 500 ms 相邻步长比小于 1.5，任一轴不反向，终点位移为 (0, −2004) 和 (−725, +2060)。手指、稳定输入、小数位移、反向、变频和重新接触单独验证。
- 窗口回放用第二个输入对齐 120 Hz 刷新，首包允许在两次刷新之间起步。保留原事件时间差和同轮合并关系，主线程实际分派随本机刷新对齐。首包前至多用四次回调寻找足够早的起点，`--late-start` 只延后首包约 2 ms。一旦开始，后续输入始终使用同一个时间原点。测试验证每个输入的视图位置、对应的几何写入、真实切换时段、提交余量、结束停钟以及每个预期刷新点前后半周期内恰有一个变化样本。缺样、重复、乱序、提前或延后一个周期均失败。
- 同一轨迹按首包前的像素摘要分组，同组的有序画面摘要必须一致。多轮时，每段都要有可比较的同初图样本。第 33 段每轮的早晚对照还必须从同一初图开始。复核保存的数据时，在原命令后加 `--verify-only` 和该次输出根目录，保留相同的轮数和采样选项。
- 第 33 段在 D + 0.5T 和 D + 1.5T 下必须同序且各有 96 次变化。第 11、68 段在 D + 1.5T 下分别需要 51、62 次。第 11 段以触边后的实际终点判定。所有回放均标为 `synthetic` 和 `replay`。输出写入单独的 `build/pan-replay-*` 目录。
- 默认只采自身窗口。仅回放支持 `--display-sample`，使用原有屏幕采样权限，按视口中心的屏幕区域取摘要。保持窗口前台且无遮挡。两种方式分轮运行，均不保存像素。独立窗口按切换点判定，屏幕区域按随后一次刷新判定，即切换点加半个周期。两者容差都是前后半个周期，均不允许用后一张样本补前一个空位。结果不能等同于物理面板扫描。
- 原有合成测试仍按完整 216 步判定。60 Hz 驱动在首个移动前确认回调间隔，输入开始后计入所有回调。系统会尽量满足请求的频率。[Apple 帧率范围](https://developer.apple.com/documentation/quartzcore/cadisplaylink/preferredframeraterange)
- 采集队列从 3 增至 5，给处理采样留出空间。独立窗口用系统允许的最高采样率，避免对紧邻的更新再次限速。判定仍用原始显示时间。[Apple 采集队列](https://developer.apple.com/documentation/screencapturekit/scstreamconfiguration/queuedepth) [采样间隔](https://developer.apple.com/documentation/screencapturekit/scstreamconfiguration/minimumframeinterval) [帧时间](https://developer.apple.com/documentation/screencapturekit/scstreamframeinfo/displaytime)

## 真人采集程序 FovellePanTest

目标是记录自由平移、松手减速和捏合缩放，能从一次主观卡顿追溯到原始输入、显示回调和实际写入。使用独立的 Fovelle 测试窗口和临时偏好设置。保持原生事件、图层及调度策略，不启用 Instruments，不逐包打印。正式运行不注入手势。

### 运行

在已构建的仓库根目录执行以下命令，也可以在 Finder 中双击 `build/tests/FovellePanTest.app`。

```sh
open -n build/tests/FovellePanTest.app
```

请先接入 CRYSTAL。程序默认打开 `/Volumes/CRYSTAL/仓库/Fovelle App/hdr_test/2.DNG`，居中并放大至两轴都能移动。等标题从「正在准备 HDR」变为「平移测试」后，可自由平移、快速松手、反向和捏合缩放。感觉卡顿时轻按一次 **M**，允许多次标记。

按 **⌘W** 或点红色关闭按钮提前结束。程序从窗口启动计时，满 **3 分钟（180 秒）** 自动结束，操作不会延长时限。系统忙碌时定时回调可能稍晚。[Qt 定时器精度说明](https://doc.qt.io/qt-6/qtimer.html#accuracy-and-timer-resolution)

每次结果独立保存在 `~/Downloads/Fovelle-Pan-Tests/pan-日期-时间-毫秒-进程号/`。采集期间数据暂存在内存，正常结束后写文件，强制杀进程会丢失这次记录。

|文件|用途|
|---|---|
|`summary.txt`|手指和惯性分开统计，含写入余量不足的次数、输入与计划间隔、手动标记时间。|
|`session.json`|版本、原图文件名和像素尺寸、初始倍率、显示参数、渲染路径、采样状态、各项计数与结束原因。若启动期间检测到 HDR 持久图层就绪，`hdr_surface_ready_ms` 记录首次检测到它的相对时间。|
|`timeline.jsonl`|逐行记录事件、刷新回调、排队任务执行、提交、缩放、焦点、窗口尺寸和标记。|
|`frames.csv`|只取本进程测试窗口的变化时间、状态及中央区域摘要，不保存截图、视频或音频。采样不可用时仅有表头。|
|`pan.log`|兼容附件 `fovelle_pan_trace.py`，可离线复查惯性停顿和追赶候选。|

先以 `mark.ms` 向前查找附近的 `write`，用 `input_seq` 回到最后一个有效的 `input`。再从该输入沿 `requests`、`tick`、`attempt` 和 `write` 顺查，核对两轴位置、惯性阶段、提交余量和附近的窗口变化。空抬手、合并和碰到边界时，输入与提交数量可能不同。不要把窗口变化按下标强行配对到每次提交。没有标记也会记录完整时间线。

`ms` 是相对本轮起点的毫秒，`ca_s`、`target_s` 和 `switch_s` 使用 Core Animation 秒。AppKit 的 `event_s` 单独计算相邻差值。手指与松手按 [NSEvent.momentumPhase](https://developer.apple.com/documentation/appkit/nsevent/momentumphase) 区分。`bounds` 为视口内的图像矩形，顺序为左、上、宽、高。窗口采样使用 [ScreenCaptureKit 单窗口过滤](https://developer.apple.com/documentation/screencapturekit/sccontentfilter/init%28desktopindependentwindow%3A%29)，[显示时间](https://developer.apple.com/documentation/screencapturekit/scstreamframeinfo/displaytime)来自窗口服务器。自由手势会改变速度和方向。计划比相邻有效输入多至少半个刷新周期只记为候选，不能推算物理掉帧率。

### 构建与自检

需要重建时，在已配置本机依赖的仓库根目录运行下列命令。测试目标独立于正式应用，默认构建不会自动运行。

```sh
cmake -S . -B build -DBUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build --target FovellePanTest -j 8
python3 tests/check_manual_pan.py
```

可选参数通过 `open -n build/tests/FovellePanTest.app --args` 传入。`--image` 指定其他文件，`--seconds` 仅接受 1 至 180，`--output` 更换结果父目录，`--no-capture` 关闭窗口采样。`--self-test` 只用于程序自检，输出目录以 `synthetic-` 开头。`--replay` 仍默认使用原始轨迹对应的 `~/Downloads/HZuOutKaMAAHTUC.jpeg`，以保持原来的缩放倍率和起点。

验收要求默认图片加载后两轴均有平移空间，保留手指和惯性的非整数位移，写入可按时间反查输入，缩放与标记可追溯，提前关窗和超时均能保存五个文件并退出。自检校验真实窗口路径和合成手势，不能计入真人手势轮次。

## 早起步和惯性截止点回归

对照版本为 `b26b7e3`。执行 `ctest --test-dir build --output-on-failure -R PanTiming`。在原晚起步轨迹之外，手指前 108 步从刷新后 0.80 ms 开始，逐步推迟到正常测试相位，松手后每隔 1 或 2 次刷新移动。五组到达与执行时刻覆盖对照、入队、执行和两档实测抖动。每组枚举惯性全部 108 个位置，另测连续和交替扰动。每步必须在原刷新完成调度，切换点 D + T/2 和间隔的误差均须小于 1 ns。独立核对时，用 C++17 和 `-Isrc` 编译外部 `fovelle_pan_probe.cpp`，给生成的程序传入 `--check`，检查 106 个内部位置的单次扰动。

另在 60、120、240 Hz 检查同一刷新内的第二次移动和排队后超时的移动。两者都须保留漏回调检查，当前刷新不得重复写入。剩余时间恰好为 T/16 时须拒绝执行，下一次刷新重试后，后续稀疏移动不得追赶。

`python3 tests/check_pan_pacing.py --deadline-only --rounds 3` 同时覆盖原来的晚起步和新增的 `earlyDeadline`。新增用例在首次回调内发送带位移的开始事件，后续手指分派逐步移至 4.00 ms，松手后用 4.00 和 5.60 ms 驱动减速。按实测时间确认惯性阶段在 2T/3 两侧双向穿越。要求每次有效输入属于当前刷新、事务在 D 前返回、计划落在 D + T/2，禁止用下一回调倒填时间。保留下方整段判据，匀速与减速分别核对画面摘要。合成事件、真人手势和照片 App 的同图同倍率对照分别记录。

## 截止点回归

对照版本为 `543111a`。先运行 `ctest --test-dir build --output-on-failure -R 'PanTiming|GestureBursts'`。除原有用例外，`PanTiming` 在 120 Hz 显示时钟下分别模拟 60 Hz 和 120 Hz 输入。每条轨迹 216 步，枚举 214 个内部扰动点、正反两个方向，另测连续与交替扰动。四种输入分别为不跨门槛、跨入队截止、跨执行截止和本机观察到的较大抖动。检查全部绝对切换点与间隔，误差须小于 1 ns。另测合并覆盖、过期票、刷新确认、变频、抢占和稀疏写入节奏。`GestureBursts` 检查到达边界后无效惯性包不会取代已排队的手指移动，缩放后不会记入虚假的平移写入。

在有权限的 120 Hz 前台会话中单独运行 `python3 tests/check_pan_pacing.py --deadline-only --rounds 2`。两档输入均使用匀速轨迹，循环七包，将下标 1、2、5 的分派定时器设为刷新后 5.84 ms，其余为 4.80 ms。定时器可能晚到，须以真实到达时刻相对窗口目标的周期内偏移核对是否在 2T/3 两侧来回穿越。全段沿用原有位置、计划、屏幕、延迟和休眠判据。此专项独立于主矩阵与交接测试，三者分别报告。

## 测试层次与验收条件

1. **确定性反例。** 先用 989213f 的生产头文件运行新增用例，再用修复版运行同一测试。120 Hz 显示，输入间隔分别为 1T、2T。每条轨迹 216 步，在全部 214 个内部位置单次把相位 1.00 ms 改为 1.10 ms，再在 213 个内部起点连续两次调换批次标记和入队顺序。覆盖两个方向、原有孤立反转、交替、连续漂移、独立定时器。逐步检查票据、绝对切换点和所有 215 个间隔，时间容差 1 ns。期望计划长间隔、追赶、同刻覆盖和额外固定延迟均为零。记录基线异常轨迹数。
2. **连续性与生命周期。** 同一次手势内先逐刷新、再隔刷新、再隔多次刷新输入，含 75 ms 交接、空回调及减速尾部。分别改变输入频率和显示周期，覆盖 120→60→120 Hz、短首周期、非整周期重新对齐及大幅加速时遗留的占用。核对新手势、暂停、失效旧票、重复目标、无效时间、确认刷新后补交、入队和执行截止两侧。超时不能污染下一次相位，变频不能倒序，重启可立即恢复低延迟。
3. **原生链路。** 构建 Release 应用与测试，运行 CTest 的 PanTiming、GestureBursts、ScrollHelper、HDRInteraction、ComparisonStability、NativeZoomUpdateBudget、ViewportInteraction、PerformanceContracts、PerformanceVectorReuse、HDRNavigation、DefaultFitScrollBars、ScrollBarSeparation、ApplicationEvents、HdrHeifPlayback、PerformanceFrameStatistics 相关项及架构、HDR、回弹静态检查。要求保留双轴小数、反向、边界、比较窗、预触碰、原生惯性、50 ms 阻塞保护、缩放抢占、隐藏、画质和休眠。
4. **屏幕。** 在已有授权的 Cocoa 前台会话串行运行 `tests/check_pan_pacing.py`。覆盖 SDR/HDR、120 Hz 和 60 Hz 输入、1/2/4/6 ms 相位、独立定时器、冷起步和预触碰后减速。先单组定位，再运行整轮。压力目标为三轮且每后端稀疏和独立定时器各至少 30 段。每段 216 次有效输入、216 次及时写入、216 个独立且顺序相同的画面。每步含终点对照累计双轴位移。无额外提交、迟写、代理绘制、遗留待办，120 ms 后停钟。原始驱动若首间隔过短也保留失败。无授权或前台不可用须明确记录缺测。全程不启用 Instruments。
5. **真人（按要求标为待测）。** SDR、HDR 各至少 10 次，每次至少 10 秒，放大静态图后分别测试匀速、反向、快速松手与稀疏尾段。检查手指到惯性的节奏、终点、画质及休眠。合成事件和离线回放均单列。

## 屏幕判分与追溯

保留原判据，间隔超过输入周期的 1.5 倍或按实测屏幕周期四舍五入后多一次刷新均计停顿，少一次计追赶。不豁免首次、交接、缺样或尾段。默认 120 Hz 的首帧与 P50 均应小于 20.833 ms，60 Hz 小于 25 ms。对照基线报告 P95/P99。相同后端、初图与轨迹核对有序摘要，缺位时禁止按索引错配延迟。

按 `PAN_TIMELINE` 和 `TRACKPAD_PAN` 对齐分派、输入阶段、到达、批次、选用相位、目标、实际周期、切换、写入、坐标和帧状态。应用写入与屏幕各自判定。遇到异常从画面反向检查切换差、目标差和分派差，再由事件正向核对提交与画面。只在一一对应时配对。以 [displayTime](https://developer.apple.com/documentation/screencapturekit/scstreamframeinfo/displaytime) 衡量窗口服务器显示时间，以 [SCFrameStatus](https://developer.apple.com/documentation/screencapturekit/scframestatus) 区分完整帧、空闲及其他状态，另记无样本的刷新点。

## 充分性证明和限制

一次扰动有 216−2 个两侧都有相邻间隔的位置，连续两次有 216−3 个。全枚举覆盖该长度下两种反例的所有内部位置。两种步距分别暴露满速占用和稀疏追赶，双向起步、变频、超时和空窗检验相位的建立、保持、失效和重新建立。绝对时间断言使统一多等一帧也无法通过。旧实现失败提供检出能力的对照。

位置、票据、几何计数和独立画面摘要共同约束吞包、重放、错序及停顿。明确区分合成输入、应用写入、窗口采样和真人体验。有限轨迹不能穷尽 OS 调度，摘要不能证明每个像素和物理面板扫描，自动化通过也不能自动推导真人验收通过。

## 首轮结果引出的对照

- 先复现旧切换点占用了新手势首个候选、下一次输入隔两次刷新到达的情况，要求实际间隔仍为 2T。补充非有限入队、执行和补交时间。
- 在同一 Release 测试程序上保持调度器和输入不变，交错比较离散动画关键时间 0.75、0.6 和 0.5，检查屏幕间隔和延迟。静态约束要求两条图层路径共用离散关键时间与时长公式，相乘后切换仍位于计划点。计划和画面各自按原门槛判分，追加逐包输入时刻和惯性阶段配对检查。

## 补充链路验证

在独立的本地测试程序中，用相同 Release 生产对象和测试图，固定 120 Hz 驱动。第一组只把手指最后一包和惯性第一包移至 1 ms 定时器，其余保持显示回调分派。第二组先连续送 108 包，松手后每隔一次回调送一包，继续送 108 包。第二组对实际轨迹单独按前 107 个间隔 1T、后 108 个间隔 2T 检查输入、目标、计划、画面，保留主矩阵不变。两组均检查双轴位置、写入、阶段、停钟以及与同一初图下减速轨迹的摘要是否一致。

在独立的 60 Hz 诊断程序中，安装下一次变换前额外读取上一次的模型与展示层，和采集时刻对照。只有上一切换点已过、步序一一对应时才作比较。按 [CALayer 文档](https://developer.apple.com/documentation/quartzcore/calayer/presentation%28%29?language=objc)，展示层是屏幕内容的近似值，不能取代屏幕验收。另用独立定时器检查 8 至 75 ms 的交接空窗。所有补充实验均在正式采集之外运行。

用 `python3 tests/check_pan_pacing.py --handoff-only --rounds 3` 单独复跑两包跨轮实验。要求实际批次标记已反转，按每个间隔、首次惯性步骤、216 个独立画面与终点判分。运行原有 26 段矩阵时保留旧的启动模式、驱动和阈值。若对照使该实验通过，再在 SDR/HDR、连续起步、稀疏输入和独立定时器上复查其副作用。

## 60 Hz 独立回放对照

仅在本机测试副本使用预先给定的完整匀速夹具轨迹。屏幕、启动方式、输入驱动和采样判据不变。先跑一对，核实每个后端只安装一次离散动画，图像摘要与正式同后端、同初图参考相符，再各跑 5 段。比较 216 个画面的顺序、间隔和中途停顿。该实验只控制合成动画的更新频率，测试进程仍分派事件并计算位置。单列对照结果，不替换正式测试，不调整通过门槛。
