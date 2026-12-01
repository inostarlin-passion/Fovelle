# 架构问题修复测试完成报告（2026-12-01）

## 执行结果

基线为 `6ee9cac`。使用 Apple Silicon、macOS 27.0.1、Qt 6.12.0、CMake 4.4.5 和 Ninja 1.13.2 执行。清单的 16 个问题均已接入生产路径，23 条原子验收均有测试代码和实测结果。

- CI 回归配置的 45 个 CTest 项全部通过。快速门禁内的 47 个阶段全部通过。覆盖 Cocoa 窗口、便携 HDR、16K 双图比较、缩略图、真实子进程转换和格式矩阵。转换 Python 套件执行了 46 个用例，其中 3 个按条件跳过。 [回归汇总](/Users/inostarlin/code/Fovelle/build-about-update/test-results/architecture/regression.log) · [逐项输出](/Users/inostarlin/code/Fovelle/build-about-update/test-results/architecture/regression-detail.log)
- 独立构建目录按目标构建 8 个测试程序，组件测试与源码边界共 9 个 CTest 项通过。扩展配置的 34 个静态 CTest 项通过。 [组件构建与测试](/Users/inostarlin/code/Fovelle/build-about-update/test-results/architecture/components.log) · [扩展静态检查](/Users/inostarlin/code/Fovelle/build-about-update/test-results/architecture/extended-static.log)
- 本机默认配置的 23 个 CTest 项通过。关闭测试选项的 CMake Release 构建通过。qmake 在显式生成四个 `.qm` 后完成打包，并用打包后的命令入口将 12×7 PNG 转为同尺寸 BMP，抽样像素一致。 [本机默认配置](/Users/inostarlin/code/Fovelle/build-about-update/test-results/architecture/local.log) · [Release 构建](/tmp/fovelle-architecture-release.log) · [qmake 构建](/tmp/fovelle-architecture-qmake.log)
- 使用 CI 固定的 Qt 6.11.2 和本机 Xcode 27.2 在独立构建目录补验 A11。合并基线 `5e99185` 的转换编译单元找不到 `png.h`，新增断言也复现了缺失的直接依赖。私有链接 `png_static` 后 8 项源码边界检查通过，Release 应用成功产出 `x86_64` 和 `arm64` 两个切片。

## 原子验收

| 验收 | 对应问题 | 实测结果 |
| --- | --- | --- |
| A01 | 1 | 主窗口调用文件操作、导航和会话接口。组件源码无需包含主窗口。 |
| A02 | 1 | 替换后的目录项被原身份拒绝，新身份可完成删除。 |
| A03 | 1 | 带中文路径的旧会话对象往返一致，缺字段时得到默认状态。 |
| A04 | 1 | 播放抑制前后导航提示。独立验证首尾循环、边界和随机选择。 |
| A05 | 2 | 缩放、布局和输入策略在独立目标编译，图形视图通过其接口调用。 |
| A06 | 2 | 非有限缩放值受限，锚点投影正确，滚轮倍率正确，单滚动条后的可用区布局正确。 |
| A07 | 3 | 窗口、解码、HDR 策略和 Metal 渲染由不同接口和编译单元提供。 |
| A08 | 3、13 | Cocoa 下独立验证 PNG 探测、HDR 亮度上限、窗口默认状态和未装载 Metal 呈现状态。 |
| A09 | 4、7、13 | 核心和枚举器实现直接使用显式依赖，公开核心头文件使用中立图像类型。 |
| A10 | 4、7 | 普通 Qt 应用以默认配置打开目录。显式核心接收颜色和循环设置，更新后重新加载并应用 Display P3。 |
| A11 | 5、10 | 应用与集成测试链接同一套组件。56 个生产编译单元中，仅专用 BT.709 兼容测试按独立配置再编译颜色实现。 |
| A12 | 5、12 | 6 个架构组件、独立读图生命周期和滚动测试目标逐个构建成功。 |
| A13 | 6 | 路径和设备解码得到一致的像素、尺寸，破损输入分类为不支持，字节运算处理空尺寸和溢出。 |
| A14 | 8、15 | 源码检查确认显式接收者、可替换执行器、关闭准入互斥和统一截止时刻。 |
| A15 | 8 | 启动前取消、工作后取消、接收者提前析构和排队后析构的交付次数均为零。成功任务只交付一次。 |
| A16 | 15 | 不可中断读图占用一条前台车道，连续 20 次请求仅交付最终图。缩略解码饱和时前台仍可用。普通关闭返回 0，慢任务按子进程预算退出并返回 75。 |
| A17 | 9、16 | 确认规划、执行、协议、流程监督与命令适配器分别定义。 |
| A18 | 6、9 | PNG 和 SVG 分别预检后发布 BMP。预检阶段无产物，发布后尺寸和抽样像素正确。 |
| A19 | 9、16 | 版本 1 对象往返成功。非法对象、错版本和超长消息被拒绝。异常退出和超时分别得到 `worker-failed` 与 `worker-limit`。 |
| A20 | 11、14 | 源码边界检查通过。缩略条接收通用状态和呈现接口，视图通过独立呈现对象提供原生操作。 |
| A20b | 11 | 普通 QScrollArea 中加载两图并验证焦点可用与呈现清理。 |
| A21 | 11、14 | Cocoa 缩略条矩阵、HDR 导航亮度交接和双图状态回归通过。 |
| A22 | 10、12 | CI 回归与本机默认配置均通过。 |

## 依据、推断与验证范围

- **依据。** 改造前的 8 项源码边界检查全部报告缺失或违规。首轮改造回归发现，独立核心默认实例需要格式目录，且矢量转换的输入位图开销应为零。随后补充普通 Qt 应用打开目录、SVG 直接光栅化与发布用例，最终复跑通过。首轮缩略条用例曾报告窗口激活超时，独立复跑和最终回归通过，首轮失焦原因尚未确定。 [源码基线](/tmp/fovelle-architecture-baseline.log) · [首轮改造回归](/tmp/fovelle-architecture-regression.log)
- **推断。** 生产编译单元归属、跨组件接口和独立链接结果给出了职责边界的证据。实验未比较不同硬件的解码峰值、GPU 吞吐或长期维护成本。
- **未知。** 实测限于本机 arm64 和所列 Qt 工具链。格式矩阵中缺少的代表文件、需要外接 exFAT 卷的用例和扩展配置中的非本机动态项目仍受测试环境约束。qmake 的翻译目标相对路径问题在基线和改造后均能复现，用其四个显式翻译目标先生成目录后完成了验证。 [qmake 基线](/tmp/fovelle-architecture-qmake-baseline.log)

---

# 格式转换窗口与主窗口滚动条完成报告

2026-11-29，以 `f762713` 为原始基线。在 macOS 27.0.1 arm64 的 Cocoa 界面上执行 Qt 6.12.0、Qt 6.11.2，以及 Qt 6.12.0 的 1.5 倍界面缩放测试。

## 格式转换窗口

- **依据。** 首行留在占位状态时，原生样式测得行高 28 个逻辑点。使用 16 点占位图和较小字体时测得行高 20 个逻辑点，低于真实缩略图的 24 点。修复后在两种样式下，加载前行高均达到 30 点，滚动前后的彩色缩略图像素均位于所属行。用户原始图片和样式未知。 [原生对照](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-expanded-baseline.log) · [最终验收](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-delivery.log)
- **依据。** 重复路径、符号链接和硬链接原先合计产生五行。修复后队列和提交数量均为两。已预检的源在同一路径被修改后，重投会刷新该行缩略图和预检，实际输出新尺寸。混合源目录时，已选目录由“与源文件相同”切换为目录名，移除跨目录条目时恢复，选定路径始终有效。 [原始队列与目录对照](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-expanded-baseline.log) · [文件更新迭代对照](/tmp/fovelle-scroll-conversion.bAcAkL/refresh-baseline.log) · [最终验收](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-delivery.log)

## 主窗口滚动条

- **依据。** 在垂直条先出现的基线中，102% 缩放时图像右缘到达 x=626.04，真实视口宽 623。水平条先出现的基线在 100% 时图像下缘到达 y=466，视口底界为 463。两轮中实际滚动条控件与视口相离。Qt 用扣除滚动条前的尺寸计算居中缩进，导致靠近滚动条的图像边缘在视口处裁切。 [裁切基线](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-baseline.log)
- **验证。** 两种方向各从 50% 加到 125% 再逐级返回，共 151 步。每步分别检查缩放提交后及事件处理后的滚动条范围、控件矩形和图像边界。单条期间，两轴中能完整显示的轴居中且边缘可见。双条期间，将两条滚到最大值即可看到右缘和下缘。顺时针和逆时针旋转后，垂直条最小值仍能露出标题栏下的图像上沿，最大值能露出下沿。 [最终验收](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-delivery.log) · [1.5 倍缩放](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-delivery-scale.log)

## 原子验收

| 编号 | 结果 | 测试入口与实测 |
| --- | --- | --- |
| SC01 | 通过 | `test_thumbnail_rows_reserve_the_logical_icon_height` 验证统一行高与专用缩略图列的最小高度。 |
| SC02 | 通过 | `testConversionBatchThumbnailRows` 的原生和小占位图用例验证初始行高、异步加载、列表滚动和实际绘制像素。 |
| SC03 | 通过 | `testConversionBatchSourceIdentity` 对照路径和文件链接，验证仅保留两个唯一源、重复输入保留选中项及可提交状态。 |
| SC03a | 通过 | 同一用例覆盖重新拖入已修改的源。缩略图呈洋红色，预检显示 12×9，读回文件也是 12×9，队列仍是两行。 |
| SC04 | 通过 | `testConversionBatchDirectoryCaption` 从目录选择窗口传入明确路径，验证增删跨目录源时的说明文本与实际路径。 |
| SV01 | 通过 | `test_main_view_centers_only_within_the_available_scroll_area` 核验交叉轴扣减、左上对齐与坐标逆变换。 |
| SV02 | 通过 | `testZoomScrollBarsLeaveImageUncovered:vertical-first` 验证垂直条、右边缘及水平条出现和消失。 |
| SV03 | 通过 | `testZoomScrollBarsLeaveImageUncovered:horizontal-first` 验证水平条、下边缘及垂直条出现和消失。 |
| SV04 | 通过 | `testRotatedVerticalScrollBarReachesTitlebar` 的两种转向在最小和最大滚动值均满足 2 点容差。 |

[Qt 6.12.0 验收日志](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-delivery.log) · [Qt 6.11.2 验收日志](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-delivery-qt611.log)

## 回归与验证范围

- 完整回归首轮通过 35/36 组，包含实际转换、格式矩阵和双图 HDR。唯一失败的 `FovelleFormatContracts` 要求 README 含有两处动画转换文案。将原始提交中的 README 和检查脚本提取到独立目录后，复现了同一失败。 [完整回归](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-regression.log) · [独立基线](/tmp/fovelle-scroll-conversion.bAcAkL/readme-baseline.log)
- 最终改动后，转换打开、预检、确认、进度、结果及目录选择的四组回归复跑全部通过。滚动条专项涵盖样式、标题栏、缩放锚点、全屏、键盘、滚轮及捏合，无失败。生产源码的 clang-tidy、修改行格式检查和 `git diff --check` 通过。 [转换复跑](/tmp/fovelle-scroll-conversion.bAcAkL/ctest-delivery-conversion-regression.log) · [滚动条专项](/tmp/fovelle-scroll-conversion.bAcAkL/scrollbar-related-final.log) · [clang-tidy](/tmp/fovelle-scroll-conversion.bAcAkL/clang-tidy-delivery.log)
- 动态界面结论来自所列 Cocoa 环境。其他 macOS 版本和处理器架构未执行。

---

# 双图视觉边距、活动窗格与转换恢复完成报告

2026-11-29，基线 `1fc00ba`。在 Apple Silicon、macOS 27.0.1 和 Qt 6.12.0 下构建并执行 Cocoa 界面测试。

## 依据、推断与未知

- **依据。** 3456×1968 的原截图中，分隔线画在 x=1726–1729，右窗格从 x=1736 开始。按亮像素测得两个标题约距各自视觉原点 30 和 35 个截图像素。基线 Cocoa 测试直接读取分隔线颜色区域，复现右侧 17 个逻辑点、左侧 14 个的布局距离。 [用户截图](/Users/inostarlin/Downloads/Snipaste_2026-11-29_17-25-28.jpg) · [原生基线](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-visual-insets.01fqUu/native-baseline.log)
- **依据。** 选中候选再移除时，旧活动状态没有回到 Reference。交换窗格会更换可见的手柄对象，基线的新手柄焦点策略是 `NoFocus`。 [活动窗格基线](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-visual-insets.01fqUu/native-baseline.log) · [交换专项基线](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-visual-insets.01fqUu/swapped-baseline.log)
- **依据。** 65,536 次总播放的 GIF 超出当前 GIF/WebP 动画编码路径的范围。WebP 预检正确拒绝，界面原提示建议逐帧导出，实际可以选择 PNG 输出一张首帧。 [转换面板基线](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-visual-insets.01fqUu/native-baseline.log)
- **推断与范围。** 原图可见像素还受字形边承和抗锯齿影响。对齐采用逻辑坐标，截图测试同时容许不超过 1 个逻辑点的字形差异。本轮实测覆盖所列 Cocoa 环境及额外缩放用例。

## 原子验收

| 编号 | 结果 | 实测依据 |
| --- | --- | --- |
| DI01 | 通过 | 静态检查验证绘制矩形和右侧标题补偿共用分隔线几何，补偿跟随当前位置。 |
| DI02 | 通过 | 实绘像素找出分隔线可见右沿。空候选、已加载、交换左右、拖动和奇数窗口宽度下，两处标题起点均落在 14 个逻辑点，实际字形起点差不超过 1 点。 |
| DI03 | 通过 | 点击空候选后参考仍可转换。已激活的候选在替换中被移除时，参考恢复为活动目标，转换命令保持可用，取消的候选没有回填。 |
| DI04 | 通过 | 输入超限 GIF 时面板提示选择静态格式。改选 PNG 并点击确认，发布了 8×6 的红色首帧。 |
| DI05 | 通过 | 交换后获取当前手柄，有无障碍名称和键盘焦点策略。方向键移动 16 个逻辑点，双击恢复等宽。 |

[静态测试](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-visual-insets.01fqUu/static-final.log) · [界面专项](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-visual-insets.01fqUu/targeted-final.log)

## 回归

默认缩放和 `QT_SCALE_FACTOR=1.5` 均通过标题几何与字形复验。完整配置首轮 32/33 组通过，快速回归中的 `testNavigationButtonsUseDarkArtwork:native-white-right` 等待 Cocoa 窗口激活超时。该组独立重跑通过，本轮 33 组均取得通过结果。代码格式、两份变更生产源码的 clang-tidy 与 `git diff --check` 通过。 [额外缩放](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-visual-insets.01fqUu/fractional-scale.log) · [完整回归](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-visual-insets.01fqUu/complete-final.log) · [首次超时诊断](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-visual-insets.01fqUu/fast-window-initial.xml) · [快速回归重跑](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-visual-insets.01fqUu/fast-rerun.log)

---

# 转换结果布局、WebP 动画与大小预估完成报告

2026-11-29，基线 `4f8382e`，测试环境为 macOS 27.0.1 arm64、Qt 6.12.0、Pillow 12.3.0。对照使用实际转换入口和 Cocoa 窗口。

## 依据、推断与未知

- **依据。** 使用长目录时，基线折叠 Details 后在明细按钮与底部按钮之间留下 45 个逻辑点。通用高度提示压过了按当前宽度计算的高度。基线 Reference 角色标签坐标为 34 点，包含前置活动标记和间距。 [原生基线](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/baseline-native.log)
- **依据。** 10 ms 帧令 GIF→WebP 计划改为静态。连续相同的全不透明画面会被 libwebp 合并，旧校验收到比源计划更少的帧后拒绝发布。Image I/O 对 GIF 返回总播放次数，旧 WebP 转换又加了一次。APNG 的单次播放也曾被误写为无限播放。 [动画基线](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/baseline-conversion.log) · [重复帧基线](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/baseline-reconfirmed.log) · [循环基线](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/loop-baseline.log)
- **依据。** 同尺寸的纯色和噪声图，原 PNG 预估都为 15,734 字节，实测分别为 2,896 和 35,542 字节。固定像素系数忽略了内容。 [预估基线](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/baseline-conversion.log)
- **推断与未知。** 原报告中的具体 GIF、窗口宽度和目录未知。本轮用可重复夹具验证修复，用真实本机样本交叉验证。实际播放器对极短帧的显示速度取决于播放器。 [WebP 文件格式](https://www.rfc-editor.org/rfc/rfc9649.html)

## 原子验收

| 编号 | 验收结果 | 实测依据 |
| --- | --- | --- |
| CW01 | 通过 | 源码检查覆盖同一生产编码路径、匿名临时文件、限额与不可用反馈。 |
| CW02 | 通过 | 长目录下的 470、630 逻辑点两种宽度均通过。展开增高，折叠恢复，公共文本坐标稳定，底部空隙控制在 25 点内。现有 24 行明细回归也纳入复验。 |
| CW03 | 通过 | 三帧 GIF→WebP 回读得到 10/30/120 ms、原帧颜色及 3 次总播放。 |
| CW03b | 通过 | 无循环扩展、无限、有限 GIF 和单次 APNG 回读正确。65,536 次总播放在 WebP 和现有 GIF 编码器中给出预检错误，转 PNG 仍得到首帧。 |
| CW04 | 通过 | 连续相同的全不透明画面及含透明度的 GIF 均保留三帧和 40/40/80 ms。比较可见像素和透明度。PNG 只包含首帧。 |
| CW05 | 通过 | 零时长在预检中提示并写为 100 ms。移除测试进程的 Qt 插件搜索路径后，原生 WebP 读取两个不同画面，核对 30/90 ms 和有限循环。 |
| CW06 | 通过 | 六种输出核对试编码字节和正式文件，覆盖纯色、噪声、动画、多页、缩放以及两档 JPEG 质量。预检期间目标目录无新增文件。 |
| CW07 | 通过 | 7400×7400 SVG 仍为可转换项，超出试编码像素限额时没有预估值。混合批次中的小图仍有独立预估，SVG 缩小后可发布。 |
| CW08 | 通过 | 两个角色文字均位于各自窗格左沿 14 个逻辑点。切换活动窗格、交换和改变分隔位置后保持一致。 |
| CW09 | 通过 | 交替更换尺寸及格式，提交就绪时摘要对应最终 50% BMP，较早的 PNG 结果没有覆盖它。静态核查独立后台任务、取消与修订守卫。 |

[转换专项](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/focused-final.log) · [原生窗口专项](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/focused-native.log)

## 真实文件复核

| 输入与输出 | 旧预估 | 新预估 | 实际产物 |
| --- | ---: | ---: | ---: |
| Sony ARW 原尺寸转 JPEG | 15,715,988 B | 5,290,066 B | 5,290,066 B |
| 250 帧 GIF 转 WebP | 35,782,500 B | 11,075,452 B | 11,075,452 B |

250 帧样本逐帧回读核对帧数与时长。完整试编码约 6.9 秒，因此较重的估算由后台任务更新。超过限额时，显示无法预估并保留转换入口。 [ARW 实测](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/real-samples.log) · [长 GIF 实测](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/final-long-gif.log)

## 回归与复验

可以在启用 `BUILD_TESTS` 和 `FOVELLE_REGRESSION_TESTS` 的构建目录运行下方命令。

```bash
FOVELLE_TEST_PROFILE=ci ctest --test-dir build --output-on-failure
```

独立转换回归共 46 项通过。最终界面专项、转换生命周期、首次打开状态和语言目录均通过，本机默认配置登记检查也通过。 [最终专项](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/focused-async.log) · [本机默认登记](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/local-final.log)

最终本机回归 33 组 CTest 全部通过，耗时 247.78 秒。变更源码的 clang-format、clang-tidy 和 `git diff --check` 同时通过。 [完整回归日志](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-followup.CAJkkm/complete-final.log)

---

# 格式支持、双图比较与转换结果验证

## 复现与取证

- 基线为 `v1.5.0` 对应的 `70332eba`。发布包中的 Qt 6.11.2 TIFF 插件对用户的 Sony ARW 返回 `canRead = true`、`supportsAnimation = false` 和 `imageCount = 0`。Image I/O 将同一原件识别为可读 Sony RAW。基线以帧数不等于 1 推断动画，因此将 ARW 排除在双图参考入口之外。 [发布版原生探针](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-arw-release-probe.log)
- 转换基线对已停在第二帧的双色 GIF 写出了第二帧。带独立封面的三色 APNG 用原生探针读取两个索引时返回了同一张后续帧。修复后以独立解码器复核首帧、动画时序和部分透明画布。 [W3C APNG 规范](https://www.w3.org/TR/png-3/#apng-frame-based-animation)
- Details 截图中的单行空间被横向滚动条占用。新构建的长文件名单行显示名称、尺寸和文件大小，展开 24 行后可沿纵向滚动至末行。 [原截图](/Users/inostarlin/Downloads/Snipaste_2026-11-29_15-48-34.jpg) · [修复后截图](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-evidence/conversion-result.png)

## 环境和复验命令

Apple Silicon、macOS 27.0.1、Qt 6.12.0、Pillow 12.3.0、系统 Ghostscript。真实 RAW 使用公开相机样本及用户的 Sony ARW，公开样本按发布方的 SHA-256 校验。其他样本来自仓库或测试生成工具。代表文件仅用于本机验证。 [raw.pixls.us 样本目录](https://raw.pixls.us/) · [Khronos KTX 1.0 规范](https://registry.khronos.org/KTX/specs/1.0/ktxspec.v1.html)

在启用 `BUILD_TESTS` 与 `FOVELLE_REGRESSION_TESTS`、且 CMake 的 Python 已安装 `tests/requirements.txt` 的构建目录运行下方命令。

```bash
ctest --test-dir build --output-on-failure -R '^Fovelle(FormatContracts|FormatCoverage|Conversion|ConversionLifecycle|ComparisonDynamic)$'
```

设置 `FOVELLE_FORMAT_SAMPLE_MANIFEST` 可扩大矩阵。清单为 README 格式名称到样本路径的 JSON 对象，相对路径以清单所在目录为基准。设置 `FOVELLE_REQUIRE_ALL_FORMAT_FIXTURES=1` 后，任何缺样本的格式均会使矩阵失败。

## 原子验收结果

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| FCOV01 | 通过 | README 63 个名称与基线条目集合一致，顺序正确，单图及批量转换、六种输出和首帧规则均有说明。 |
| FCOV02 | 通过 | 静态核对系统及 Qt 分派、EPS/PFM 入口、身份检查、动画识别和明细滚动策略。 |
| FCOV03 | 60/63 个格式通过 | 360/378 个转换组合完成预检、编码与 Pillow 回读。校验输出容器、尺寸及像素，复核源文件 SHA-256。矩阵中超过 2 MiB 的样本按原尺寸的 20% 转换。另按 Sony ARW 原始尺寸 4672×7008 逐一验证六种输出。 |
| FCOV04a | 通过 | 56 个首帧检查覆盖 GIF、WebP、常规 APNG 和独立封面 APNG，包含默认、单图、批量及旧的任意帧参数。 |
| FCOV04b | 通过 | 8 个动画输出回读核对帧次序、颜色与 80/160 ms 时长。10 ms 延时对 GIF 和 WebP 回退到首帧。TIFF 多页保留、逐页命名及尺寸回归通过。 |
| FCOV04c | 通过 | 带独立封面的 4×4 APNG 转为 PNG，首帧 2×2 色块内像素正确，色块外透明。 |
| FCOV05 | 通过 | HDR JPEG、PFM 均经六种目标回读。独立确认面板告知 HDR 转 SDR，取消后没有输出。PFM 大端、反向行序和错误数据用例一并覆盖。 |
| FCOV06 | 60/63 个格式通过 | 120/126 次角色测试各自验证来源、尺寸、可见图像已加载和候选静态状态。仓库 HDR JPEG 另作为两个角色验证。 |
| FCOV07 | 通过 | 仓库 DNG 和原始 Sony ARW 双角色就绪。新构建加载发布包原始 TIFF 插件时，也通过了 Sony ARW 两个角色的复验。 |
| FCOV08 | 通过 | GIF 参考在比较期间保持进入时的帧号，退出后恢复原播放或暂停状态，GIF 候选保持静态。 |
| FCOV09 | 通过 | 单条明细整行可见，无横向滚动条，原始完整文本可访问，折叠后回到原尺寸。 |
| FCOV10 | 通过 | 24 条明细两轮展开及折叠，顶部布局稳定，末条可滚动到达。 |
| FCOV11 | 通过 | 非法 PFM、含外链的 SVG、预检后源被替换及输出同名冲突均通过保护用例。 |

独立转换回归 39 项通过，比较布局和缩略图回归通过，本机与回归模式的 CTest 注册检查通过。 [矩阵与双图日志](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-regression-rerun.log) · [转换与静态回归](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-focused-regression.log) · [本机注册](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-local-contracts.log) · [首帧规则基线](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-first-frame-baseline.log) · [实际样本清单](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-format-samples.dGuZtu/matrix.json)

已单独复验 Sony ARW 的发布 TIFF 插件场景。快速回归曾出现一次 Cocoa 窗口激活超时，单独重跑已通过。 [ARW 双图专项](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-arw-with-release-tiff.log) · [ARW 原尺寸转换](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-arw-original-size.log) · [快速回归重跑](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-fast-final.log)

最终本机回归以默认便携样本运行，32 组 CTest 全部通过，耗时 226.03 秒。扩展矩阵单独使用上文清单，录得 60/63 格式。代码格式检查、plist 校验和变更文件的 clang-tidy 检查已通过。 [完整回归日志](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-complete-final.log)

## 逐格式矩阵

“通过”表示本机样本已在对应入口实测通过。Phase One 的 IQ3 100MP IIQ Sv2 仅能从系统解码器获得 640×480 内嵌预览，六种输出采用该预览。另有两枚 Leaf 样本无法从本机系统取得可用图像，表中的通过结果来自可全量显影的 Aptus 22 样本。不同机型、压缩模式和操作系统版本的覆盖以实际样本为准。

| README 输入格式 | BMP | GIF | JPEG | PNG | TIFF | WebP | 双图参考 | 双图候选 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Adobe Photoshop | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| APNG | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Apple Icon | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| ASTC Textures | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| AVIF | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Canon CR2 RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Canon CR3 RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Canon CRW RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Canon TIF RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Compressed SVG | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| DDS Textures | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| DNG | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| DxO RAW | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 |
| EPS | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Epson RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Fuji RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| GIF | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Hasselblad 3FR RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Hasselblad FFF RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| HEIF | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| HEIF Image Sequence | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| JPEG | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| JPEG 2000 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| JPEG XL | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Kodak RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| KTX Textures | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Leaf RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Leica RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Leica RWL RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Minolta RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Multiple Picture Object | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Nikon NEF RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Nikon NEFX RAW | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 |
| Nikon NRW RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Olympus ORF RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| OpenEXR | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Panasonic RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Panasonic RW2 RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Pentax RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Phase One RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| PNG | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Portable Bitmap | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Portable FloatMap | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Portable Graymap | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Portable Pixmap | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| PVRTC Textures | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| QuickDraw Picture | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Radiance HDR | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Samsung RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Silicon Graphics | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Sony ARW RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Sony AXR RAW | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 | 缺样本 |
| Sony SR2 RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Sony SRF RAW | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| SVG | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| TGA | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| TIFF | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| WebP | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Windows Bitmap | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Windows Cursor | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| Windows Icon | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| X11 Bitmap | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |
| X11 Pixmap | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 | 通过 |

## 验证边界

**未知。** DxO RAW（.dxo）、Nikon NEFX RAW（.nefx）、Sony AXR RAW（.axr）缺少有效原件，尚未完成 18 个转换组合及 6 个双图角色验收。本机 Image I/O 列出三个已声明的格式标识，这能证明系统提供入口，原件的解码结果仍需实测。 [本机格式探针](/var/folders/67/9bkcqksx6b15ry52hhng9dl00000gn/T/fovelle-thumbnail-ci.BjoEQi/format-rare-type-identifiers.log) · [Nikon NEFX 生成说明](https://nikonimglib.com/nxstdo/onlinehelp/en/merge_pixel_shift_pictures_53.html) · [Sony AXR 生成说明](https://support.d-imaging.sony.co.jp/app/imagingedge/en/instruction/1_6_extended_raw.php)

**环境范围。** 实测在 macOS 27.0.1 arm64 完成。macOS 15、Intel、签名产物及 GitHub Actions 运行结果没有纳入本轮证据。

---

# 转换编辑器焦点、HDR 切图与本机默认测试完成报告

2026-11-29，在 macOS 27.0.1 arm64、Qt 6.12.0 Release 与 Cocoa/Metal 下执行。**12 项原子验收通过。** 默认 CTest 的全部 9 组连续通过两次，整条命令墙钟为 **11.49 秒和 11.07 秒**。 [Release 构建](../build-thumbnail-release/test-results/hdr-navigation/build-delivery.log) · [本机测试第一轮](../build-thumbnail-release/test-results/conversion-focus/local-delivery-1.log) · [本机测试第二轮](../build-thumbnail-release/test-results/conversion-focus/local-delivery-2.log)

## 单图与批量转换焦点

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| CF01 | 通过 | 静态检查确认两个编辑器入口共用面板焦点设置，鼠标由 Qt 的接收方规则处理。 |
| CF02 | 通过 | 冷打开单图、带遗留焦点切换批量、批量关闭后重开时，Cocoa 激活后焦点均在面板本体。基线单图打开时焦点在 Save Location 输入框。 |
| CF03 | 通过 | 两种模式内，聚焦文本框或尺寸下拉框后，在 QWindow 边距内点击空白，焦点回到面板。 |
| CF04 | 通过 | 点击标签使原控件失焦，点击 Custom 宽度框可编辑，点击重置按钮会清空内容并使输入框失焦。 |
| CF05 | 通过 | Tab 进入子控件，尺寸下拉框可用方向键选择，Esc 关闭面板。 |

[焦点基线](../build-thumbnail-release/test-results/conversion-focus/baseline.log)

## HDR 切图与亮度

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| HN01 | 通过 | 静态检查覆盖已显示画面保留、首帧代次判定和几何变化。原有亮度与颜色静态检查 12 项通过。 |
| HN02 | 通过 | 可移植 JPEG/DNG 和指定 1.JPG → 2.DNG → 1.JPG 均在同一窗口测试。切换两个方向时，旧合成面均保持不透明，直到新来源的原生帧已呈现。 |
| HN03 | 通过 | 生产计时函数在 500 ms 模拟停顿后只增加 33.33 ms。指定 ARW 的专项记录 16 个中间帧，最大一步约 0.110。按本机实际 EDR 余量复测时记录 26 个中间帧，最大一步约 0.105，最终内容余量为 2.043。 |
| HN04 | 通过 | HDR JPEG、3 个 DNG、NEF，以及生成的 10 位 PQ AVIF、HEIC 均经 Image I/O 和真实 Metal 呈现。每个样本均经过中间亮度并到达目标，实测中间帧为 14–25 个。指定 ARW 同步完成验证。 |

ARW 基线出现约 492 ms 的呈现间隔。最终物理显示记录仍有处理停顿，亮度进度按呈现帧推进并保留中间值。实际光输出受显示器余量影响，本轮在一台显示器上验证。 [ARW 基线](../build-thumbnail-release/test-results/hdr-navigation/arw-baseline.log) · [指定原件](../build-thumbnail-release/test-results/hdr-navigation/requested-final.log) · [其他 HDR 格式](../build-thumbnail-release/test-results/hdr-navigation/formats-final.log) · [物理 EDR 记录](../build-thumbnail-release/test-results/hdr-navigation/arw-physical-final.log) · [亮度静态检查](../build-thumbnail-release/test-results/hdr-navigation/brightness-static.log)

## 本机全部默认测试

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| CF06 | 通过 | 默认注册 9 组。计时入口无标签执行全部注册项，覆盖静态合同、转换、应用窗口、对比、缩略图、设置、多语言、缩放、色彩、文件信息与 About。 |
| CF07 | 通过 | 显式回归配置枚举 27 组，回归入口和三条 CI 工作流配置通过合同测试。验证后恢复默认配置。 |
| CF08 | 通过 | 本机默认完整命令两次均低于 15 秒，计时包含测试进程启动和退出。 |

本机复跑命令

```bash
python3 tests/run_local_tests.py build-thumbnail-release
```

CI 与发布全量回归的注册入口已验证，本轮验证运行使用默认套件和独立原件专项。 [回归注册清单](../build-thumbnail-release/test-results/conversion-focus/regression-inventory.log) · [回归入口检查](../build-thumbnail-release/test-results/conversion-focus/regression-contracts.log)

---

# 单图转换窗口首帧稳定性测试完成报告

2026-11-29，在 macOS 27.0.1 arm64 和 Qt 6.12.0 Release 上执行。**7 项原子验收通过。** 本机专项只启动两个 CTest 组，包含 1 个静态检查和同一 Cocoa 进程中的 4 个动态用例。用外部计时复跑三次，墙钟用时分别为 **3.26、3.19、3.21 秒**。 [构建日志](../build-thumbnail-release/test-results/conversion-opening/build-delivery.log) · [首次通过](../build-thumbnail-release/test-results/conversion-opening/fourth-local.log) · [第二次](../build-thumbnail-release/test-results/conversion-opening/repeat-2.log) · [第三次](../build-thumbnail-release/test-results/conversion-opening/repeat-3.log)

## 单图窗口

| 编号 | 结果 | 实测依据 |
| --- | --- | --- |
| SO01 | 通过 | 静态检查确认预检使用后台任务，版本与缩略图代次先校验，两项就绪后才测量并显示。 |
| SO02 | 通过 | 冷打开和关闭批量面板后复用均只显示一次，首个 Show、首次 Paint 与观察期末的外框一致。窗口使用 510 pt 单图宽度并以发起窗口居中。 |
| SO03 | 通过 | 透明 PNG 与不透明 JPEG 首帧即显示对应推荐格式、Quality 状态、尺寸、输出示例和实际缩略图。可转换输入的提交按钮在首帧可用。 |
| SO04 | 通过 | 损坏 PNG 显示预检错误与文件图标，提交禁用。显示期间外框稳定。 |
| SO05 | 通过 | 连续发起 PNG 和 JPEG 请求，只显示后发的 JPEG，核对首帧文件名、格式、输出尺寸和代表缩略图颜色。 |
| SO06 | 通过 | 在单图显示后移动窗口，再切换 JPEG 或编辑输出名。预检恢复可提交，Quality 和高度按内容更新，左上角保持手动位置。菜单用例还执行真实转换。 |

同一交付构建的格式切换、批量选项和面板控件回归也通过，补充运行用时 8.25 秒。 [补充回归](../build-thumbnail-release/test-results/conversion-opening/adjacent-regression.log)

## 本机测试时限

| 编号 | 结果 | 实测依据 |
| --- | --- | --- |
| SO07 | 通过 | 同一 Release 构建的三次专项均在 15 秒以内。入口按整个 CTest 调用计时，超时以失败退出。 |

```bash
python3 tests/run_conversion_opening.py build-thumbnail-release
```

## 基线、诊断与边界

- **基线。** 透明 PNG 首次显示的外框为 709×459 pt，稳定后为 510×390 pt，位置也随之改变。连续开图的旧流程同样出现首帧和最终外框不一致。 [变更前测试](../build-thumbnail-release/test-results/conversion-opening/baseline.log)
- **中间验证。** 单图延后显示后，仍复现了 709 pt 的旧最小宽度，早期专项也触发了 15 秒限制。显示前显式刷新编辑器子布局后，510 pt 首帧和后续自适应均通过。 [超时记录](../build-thumbnail-release/test-results/conversion-opening/second-local.log) · [宽度核验](../build-thumbnail-release/test-results/conversion-opening/third-local.log)
- **边界。** 计时包含本机专项的进程启动和退出。编译与全量回归各有原有入口，本轮的 15 秒结论适用于专项。动态证据来自 Cocoa 的显示、绘制和几何事件，测试使用本地文件。

---

# 设置换肤、双图 100% 与转换窗口定位测试完成报告

2026-11-29，使用 macOS 27.0.1 arm64 和 Qt 6.12.0 Release 在一台 Retina 显示器上验证。**13 项原子验收全部通过，CTest 全量回归 22/22 组通过，耗时 161.28 秒。** QtTest 的 5 个专项用例实例和 3 个静态检查通过。 [构建日志](../build-thumbnail-release/test-results/theme-zoom-placement/build-final.log) · [专项动态日志](../build-thumbnail-release/test-results/theme-zoom-placement/targeted-retry.log) · [静态日志](../build-thumbnail-release/test-results/theme-zoom-placement/final-static-contracts.log) · [全量回归日志](../build-thumbnail-release/test-results/theme-zoom-placement/regression.log)

## 设置换肤

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| STC01 | 通过 | 静态检查确认颜色刷新更新表体调色板，搜索框和表头由原生样式绘制，刷新入口保留现有模型与布局。 |
| STC02 | 通过 | 同一窗口中切换 Dark、Light、Dark 和受控的浅色 System。检查搜索框、表头、普通行和交替行的绘制像素，以及 Mouse & Trackpad 的调色板。 |
| STC03 | 通过 | Shortcuts 保持可见时切换外观，保留搜索词、选中条目、Edit 按钮的可用状态及窗口外框。取消过滤并滚动到中部后切换外观，非零滚动值保持一致。 |

浅色与深色截图均由同一设置窗口在换肤后实际绘制。 [浅色 Shortcuts](../build-thumbnail-release/test-results/theme-zoom-placement/evidence/shortcuts-light.png) · [深色 Shortcuts](../build-thumbnail-release/test-results/theme-zoom-placement/evidence/shortcuts-dark.png)

## 双图 100%

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| STC04 | 通过 | 静态检查确认 100% 守卫先于绝对缩放和中心记录。 |
| STC05 | 通过 | 可移植图对与 CRYSTAL 卷上的原始 1.avif、2.jpeg 均通过真实按钮的连续点击回归。两侧变换和滚动值一致，文件前后字节相同。 |
| STC06 | 通过 | 混合倍率下，已平移的 100% 窗格保持位置，另一窗格从 150% 回到 100%。 |
| STC07 | 通过 | 两张小图以 100% 适应窗口后，点击 100% Both 解除计算模式，当前视口变换保持一致。 |

## 转换窗口定位

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| STC08 | 通过 | 静态检查确认单图入口传入自身，批量入口使用显式发起窗口或最近活跃的现有主窗口。 |
| STC09 | 通过 | 从偏离屏幕中心的主窗口分别走批量全局菜单和单图命令路径，首帧外框中心与主窗口对齐。 |
| STC10 | 通过 | 首次异步预检后，单图编辑器按确定后的自然高度保持在原中心。 |
| STC11 | 通过 | 从贴边的主窗口打开批量编辑器，左边缘夹取到目标屏幕可用区，整个外框可见。 |
| STC12 | 通过 | 无发起窗口时，批量窗口按指针所在屏幕的可用区居中。 |
| STC13 | 通过 | 在预检返回前主动移动面板，预检完成后保留所选位置。 |

## 基线与验证边界

- **修复前。** 三项静态检查均发现旧路径。动态验证复现了 Shortcuts 搜索框颜色错误、两张指定原图的第二次 100% 位移，以及批量首帧偏离主窗口。中间诊断另确认了预检自动增加外框高度的行为。 [静态基线](../build-thumbnail-release/test-results/theme-zoom-placement/baseline-static-contracts.log) · [动态基线](../build-thumbnail-release/test-results/theme-zoom-placement/baseline-dynamic.log) · [几何诊断](../build-thumbnail-release/test-results/theme-zoom-placement/diagnosis.log)
- **运行记录。** 首次运行最终专项时，Cocoa 与 Carbon 的键映射告警在测试的告警即失败配置下终止进程。同一构建、同一告警配置的重跑通过。 [首次专项](../build-thumbnail-release/test-results/theme-zoom-placement/targeted-final.log) · [重跑日志](../build-thumbnail-release/test-results/theme-zoom-placement/targeted-retry.log)
- **验证边界。** 测试覆盖单台显示器的可用区域和边缘约束。多显示器、其他 macOS 与 Qt 版本仍待实测。

---

# 信息检查器及窗口交互测试完成报告

2026-11-29，使用 macOS 27.0.1 arm64、Qt 6.12.0 Release 执行。**8 条原子验收全部通过，交付构建的 CTest 全量回归 21/21 组通过，耗时 156.79 秒。** 相机信息、多语言、真实增益图和 RAW 的呈现以及 About 原生更新的补充回归也通过。 [交付构建日志](../build-thumbnail-release/test-results/inspector-layout/build-delivery.log) · [全量回归日志](../build-thumbnail-release/test-results/inspector-layout/regression-delivery.log) · [相机信息与语言回归](../build-thumbnail-release/test-results/inspector-layout/camera-info-final.log) · [HDR 补充回归](../build-thumbnail-release/test-results/inspector-layout/hdr-info-delivery.log) · [About 原生更新回归](../build-thumbnail-release/test-results/inspector-layout/about-update.log)

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| IL01 | 通过 | About 在英语、简中、繁中、日语和西语下，显示宽度均至少达到富文本自然宽度。图标、版号、两条归属链接与更新按钮通过断言。 |
| IL02 | 通过 | 应用打开真实 EXIF JPEG，显示 JPEG、8 位深、RGB、90° 方向、镜头、1/250 秒和零曝光补偿。带 Alpha 的 PNG 显示 Alpha，换图后没有拍摄数据的 Capture 组隐藏。 |
| IL03 | 通过 | 用增益图、10 位广色域、渲染状态和长 ICC 值验证源与渲染分组、滚动范围、680 pt 硬上限及末行可达。普通广色域隐藏 HDR，拍摄元数据保留零值和完整的 ISO 102400。 |
| IL04 | 通过 | 两图同时设为 100% 后，左右窗格分别执行纯点击和低于阈值的移动。视口变换及两轴滚动值保持一致，拖动超过阈值仍平移。 |
| IL05 | 通过 | 批量转换真实文件后重复展开和折叠 Details。点击当下及布局稳定后，标题、摘要、路径和 Details 的全局矩形均一致，详情可滚动。 |
| IL06 | 通过 | 批量默认窗口和手动加宽窗口中，切换原尺寸、百分比、Custom 及英寸，左右两栏位置和宽度保持稳定。单图仍通过紧凑宽度与格式自适应断言。 |
| IL07 | 通过 | 保持同一设置窗口，从 Dark 切到 Light 再切回，逐次核验 Interval 背景像素、编辑文字颜色和标签位置。切页恢复后数值与底色一致，原生步进与设置持久化通过。 |
| IL08 | 通过 | 静态检查四种发布语言的 43 项表单文本，字段名均无末尾冒号。目录审计覆盖 587 个运行键。Interval 通过无旧样式表、无整套显式调色板的检查。 |

## 依据与边界

- **依据。** 初始静态断言识别旧冒号标题。界面首轮还复现了过宽的单图窗口和浅色 Interval 底色失败。几何专项与最终深浅色截图核验了修复。 [静态基线](../build-thumbnail-release/test-results/inspector-layout/baseline-static.log) · [首轮界面验证](../build-thumbnail-release/test-results/inspector-layout/focused-first.log) · [几何专项](../build-thumbnail-release/test-results/inspector-layout/geometry.log) · [深色设置](../build-thumbnail-release/test-results/inspector-layout/evidence/settings-dark.png) · [浅色设置](../build-thumbnail-release/test-results/inspector-layout/evidence/settings-light.png)
- **交叉核验。** 中间运行中，颜色断言仍查询旧标题，缩略图组出现等待 Cocoa 前台窗口超时。更新了颜色断言以匹配改造后的字段和空状态，交付构建的两个组均通过。 [中间回归日志](../build-thumbnail-release/test-results/inspector-layout/regression-final.log) · [交付回归日志](../build-thumbnail-release/test-results/inspector-layout/regression-delivery.log)
- **范围。** 依赖图像系统证据的可选信息按文件显示。核心字段在无法取得时标记未知。文件信息窗口的高度也受屏幕可用空间限制。

---

# 文件信息、关于、双图、格式转换和本地化测试完成报告

2026-11-29，使用 macOS 27.0.1 arm64、Qt 6.12.0 Release 验收。**8 条原子验收全部通过，最终 CTest 回归 20/20 组通过。** 其中格式转换运行了 38 个 Python 用例和 17 个 Cocoa QtTest 用例。文件信息旧用例与 About 原生更新回归也单独通过。 [最终构建](../build-thumbnail-release/test-results/ui-localization/build-delivery.log) · [最终 CTest](../build-thumbnail-release/test-results/ui-localization/regression-delivery.log) · [文件信息回归](../build-thumbnail-release/test-results/ui-localization/file-info-regression.log) · [About 更新回归](../build-thumbnail-release/test-results/ui-localization/about-update-regression.log)

| 验收项 | 结果 | 自动化与实测依据 |
| --- | --- | --- |
| UX01 | 通过 | `testFileInfoGroupedPresentation` 验证三个分组、带尖括号的长文件名可选择复制、80,000×80,000 显示为 6400.0 MP，以及来源、ICC、实际输出色彩空间分别显示。移除尺寸和帧数后，旧比例及帧值从界面消失。 |
| UX02 | 通过 | `testAboutDialogIdentity` 显示实际 About，核对 64 pt 图标、应用名、版本、归属、GPLv3、两个链接及更新按钮。独立的 Sparkle 本地 HTTPS 夹具实际验证了更新、取消和重试。 |
| UX03 | 通过 | `testCompareToolbarAndPaneRoles` 使用横图和竖图，关闭缩放联动后仍能让两图各自适应或同时设为 100%。窄窗口中的工具组可换行。激活、换边和移除后核对角色、视口位置及源文件。现有双图回归还通过相对缩放、平移、可拖动分割线及 16K HDR 场景。 |
| UX04 | 通过 | `testConversionFormatAndBatchOptions` 在三个尺寸预设中反复切换 PNG、JPEG 和 WebP，测量有损质量行展开和恢复后的高度、窗口上边、宽度、控件轴线及焦点，并核对 BMP、TIFF、GIF 的无质量行与主按钮可见性。 |
| UX05 | 通过 | `testConversionFormatAndBatchOptions` 与 `testConversionSharedLayout` 核验批量表头、底色、保存字段以及预检实际尺寸。原尺寸和 50% 隐藏放大限制，200% 和 Custom 可调整。同目录显示同源保存，混合目录要求选择。 |
| UX06 | 通过 | `testConversionFormatAndBatchOptions`、`testConversionSharedLayout` 与 `testConversionReview` 执行单图、多图、混合排除以及源在预检后变化的实际任务。结果单行高度低于 70 pt，多行限高可滚动，成功和异常标题区分。Qt 悬浮事件及模型检查均无提示文字，折叠恢复原高。 |
| UX07 | 通过 | `ui_catalog_audit.py` 在简中、繁中、日语、西语的 **2,959 条活动译文**中检查空值、占位符、复数、富文本链接和同字译文。四个目录与模板均覆盖 **531 个应有键**。 |
| UX08 | 通过 | `testUiCatalogsAtRuntime` 验证五种界面语言的启动区域设置，加载四种实际编译的 QM，核对 About、文件信息、转换、对比名称、文件名替换、Qt 标准按钮和文本右键菜单。 |

## 交叉核验与范围

- **依据。** 基线审计发现西语和日语各缺 35 个当时的运行时键，繁中缺 4 个，简中有 5 份文件操作译文丢失 `%1`。最终构建还将程序显示语言与数字及容量单位对齐。 [基线审计](../build-thumbnail-release/test-results/ui-localization/catalog-baseline.log) · [最终审计与运行时测试](../build-thumbnail-release/test-results/ui-localization/regression-delivery.log)
- **交叉核验。** 使用实际 Cocoa 控件渲染及双图原生窗口截图对照自动化断言，确认资料分组、双图角色和活动标记、单图表单、平坦的详情折叠控件和紧凑结果。 [文件信息](../build-thumbnail-release/test-results/ui-localization/evidence/file-info.png) · [About](../build-thumbnail-release/test-results/ui-localization/evidence/about.png) · [双图](../build-thumbnail-release/test-results/ui-localization/evidence/comparison.png) · [单图转换](../build-thumbnail-release/test-results/ui-localization/evidence/conversion-single.png) · [转换结果](../build-thumbnail-release/test-results/ui-localization/evidence/conversion-result.png)
- **未知。** Intel 与其他 macOS 版本尚未实测。一次中间回归记录到缩略图组的前台窗口等待超时，交付构建的同一用例组通过。 [中间回归](../build-thumbnail-release/test-results/ui-localization/regression-final.log)

---

# 格式转换布局、批量命名与尺寸测试完成报告

2026-11-28，在 Apple Silicon arm64、macOS 27.0.1、Qt 6.12.0 Release、36 GiB 物理内存环境验收。14 条原子验收全部通过。转换专项通过 38 个 Python 用例和 16 个 Cocoa QtTest 用例，另行运行的五种窗口截图用例通过。完整 CTest 回归 15/15 组通过，耗时 139.39 秒。 [构建日志](../build-thumbnail-release/test-results/conversion-v2/build-final.log) · [转换专项日志](../build-thumbnail-release/test-results/conversion-v2/conversion-final.log) · [完整回归日志](../build-thumbnail-release/test-results/conversion-v2/regression-final.log) · [原生截图日志](../build-thumbnail-release/test-results/conversion-v2/screenshots-final.log)

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| CL01 | 通过 | 静态检查确认完整预检和后缀重算调用同一个命名函数，后缀路径不重新探测源规格，批量不渲染 `Output:` 示例。 |
| CL02 | 通过 | Cocoa 在单图、批量和三个尺寸预设之间比较了两个下拉框的左右边界，均对齐。 |
| CL03 | 通过 | 两种模式均反复切换 Custom 与 Original size。收起恢复各自初始高度，保留调整后的窗口宽度。 |
| CL04 | 通过 | 24 项转换成功后反复展开和折叠详情。展开时列表可滚动，折叠恢复初始高度并显示汇总。 |
| CL05 | 通过 | 批量缩略图和名称占独立列，横图、竖图和方图的名称使用同一左对齐列。 |
| CL06 | 通过 | 包含等待源预检期间的连续编辑，模型未发出列表更新信号，选中行保持，实际文件名使用最后输入的后缀。 |
| CL07 | 通过 | 带斜杠的后缀禁用转换。修正后显示冲突提示，生成编号文件，已占名文件字节保持一致。 |
| CL08 | 通过 | 转换开始显示准备状态，处理中显示文件名，最终回调显示正在完成。 |
| CL09 | 通过 | 从 Cocoa 原生窗口截取单图、批量、活动进度、结果和确认。五张 PNG 经 Qt 与 Pillow 验证，交付文件与生成文件逐一匹配，原五张截图的 SHA-256 均一致。 |
| CL10 | 通过 | 静态检查确认旧统一边长、总像素和百分比限制已从转换路径移除，数值范围、编解码和资源检查仍有接线。 |
| CL11 | 通过 | Pillow 回读原尺寸和 Custom 实际输出为 40,000×16，2000% 实际输出为 640×20。 |
| CL12 | 通过 | Pillow 回读 8,200×8,000 的 PNG，共 65,600,000 像素。 |
| CL13 | 通过 | 宽 16,384 的 WebP、超出整数表示范围的输入和超工作内存预算的输入返回各自错误，无文件发布。 |
| CL14 | 通过 | 80,000×80,000 的 SVG 视口实际栅格化为 16×16，Pillow 成功回读。 |

### 截图交付

| 文件 | PNG 像素 |
| --- | --- |
| [01-单图转换.png](/Users/inostarlin/Downloads/test/v2/01-单图转换.png) | 1020×774 |
| [02-批量转换.png](/Users/inostarlin/Downloads/test/v2/02-批量转换.png) | 1660×1064 |
| [03-转换进度.png](/Users/inostarlin/Downloads/test/v2/03-转换进度.png) | 940×420 |
| [04-转换结果.png](/Users/inostarlin/Downloads/test/v2/04-转换结果.png) | 940×450 |
| [05-转换确认.png](/Users/inostarlin/Downloads/test/v2/05-转换确认.png) | 740×292 |

### 证据与边界

- **依据。** 旧构建触发统一像素尺寸的回归断言。布局首轮测试发现窗口初始与恢复高度不一致，修正后通过。最终构建通过规划、写入和独立解码检查，并继续覆盖 CRYSTAL exFAT 保存和指定 AVIF。 [旧版尺寸测试](../build-thumbnail-release/test-results/conversion-v2/dimensions-baseline.log) · [首轮布局测试](../build-thumbnail-release/test-results/conversion-v2/initial-ui.log)
- **推断。** 大图可以转换的实际范围取决于所选编解码器及机器资源。当前工作进程预算按物理内存计算，WebP 写入边长由所用 libwebp 决定。
- **未知。** 其他 macOS 或 Image I/O 版本的尺寸行为未经本轮实测。原生截图内嵌色彩配置产生 Qt libpng 警告，五张截图均可独立解码。 [截图记录](../build-thumbnail-release/test-results/conversion-v2/screenshots-final.log)

---

# 格式转换保存、尺寸联动与布局测试完成报告

2026-11-28，在 Apple Silicon arm64、macOS 27.0.1、Qt 6.12.0 Release 上执行。**11 条原子验收全部通过**，转换专项包含 32 个 Python 用例和 13 个 Cocoa QtTest 用例。已配置的 **CTest 回归 15/15 组通过**。 [完整回归日志](../build-thumbnail-release/test-results/conversion-followup/regression.log) · [构建日志](../build-thumbnail-release/test-results/conversion-followup/build.log)

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| CF01 | 通过 | 生产路径包含独占改名与独占创建。转换代码和五个翻译目录已移除原卷拒绝错误。 |
| CF02 | 通过 | 在真实 CRYSTAL exFAT 卷保存通用 PNG 和指定的 1.avif。Pillow 回读 AVIF 转出的 1200×1085 和 600×543，结果身份匹配，临时测试目录仅含完整输出，源文件 SHA-256 一致。 |
| CF03 | 通过 | exFAT 上用大写名称占位，skip 和 ask 分别跳过和报告占名，两并发任务分别生成 -2 与 -3。原文件保留，两份新输出均可回读。 |
| CF04 | 通过 | 在 APFS 验证独占改名、符号链接占位、两项任务取消和重试、目录替换拦截及失效租约清理。 |
| CF05 | 通过 | 逐键填写宽 2000 即显示高 1808，接着填写高 3000 即显示宽 3318，转换文件回读为 3318×3000。 |
| CF06 | 通过 | 解锁使配对值可独立编辑，再锁定采用最后编辑轴。清空基准恢复双 Auto，Original 与 Percentage 使用自身设定，Reset 恢复双 Auto 和锁定。 |
| CF07 | 通过 | 换成竖图后配对值重算，同宽高比批量实时显示共同值，加入不同宽高比后显示 Auto 和每张图的准确结果。百分比与物理单位用例也通过。 |
| CF08 | 通过 | 零、负数、小数、文字或超限值禁用转换。带空格和前导零的合法输入规范化后可提交。 |
| CF09 | 通过 | Cocoa 几何检查确认同窗宽下两种模式的 Save to 和命名行位置、宽高及目录字体一致，自动目录显示为实际只读文本，混入异目录源后清空并要求选择。 |
| CF10 | 通过 | 调整窗口高度并批量加入 16 项后，单图和批量的源与结果列表均为 200 逻辑 px，超出内容可滚动。 |
| CF11 | 通过 | 在 CRYSTAL 写入首块后定向注入 ENOSPC，返回写入错误并清除部分目标和暂存，撤除注入后可使用原候选名称重试成功。 |

**交叉核验。** 改动前原构建拒绝在同一 exFAT 目录执行。Darwin 独立探针确认独占改名及硬链接返回 ENOTSUP，独占创建的占名返回 EEXIST。以截断分配首个集群后，实测暂存文件 inode 在后续编码及重新打开时保持稳定。 [旧版复现](../build-thumbnail-release/test-results/conversion-followup/baseline.log) · [系统探针](../build-thumbnail-release/test-results/conversion-followup/native-probe.log) · [中途写入失败日志](../build-thumbnail-release/test-results/conversion-followup/copy-write-failure.log)

**范围与边界。** exFAT 使用独占创建，复制中途目标可能可见，应用被强制终止时可能留下不完整副本。有机会处理的写入错误已通过定向注入验证清理。本轮验证环境为本机 arm64，正式 Intel 与 macOS 15 发布矩阵及断电场景仍需独立验证。

---

# 格式转换交互与保存修复测试完成报告

2026-11-28，在 Apple Silicon arm64、macOS 27.0.1、Qt 6.12.0 Release 上执行。**16 条原子验收全部通过。** 转换专项共 29 个 Python 用例和 11 个 Cocoa QtTest 用例。已配置的 CTest 回归 **15/15 组通过**。 [完整回归日志](../build-thumbnail-release/test-results/conversion-fit/ctest-regression.log) · [构建日志](../build-thumbnail-release/test-results/conversion-fit/build.log)

| 验收项 | 结果 | 实测依据 |
| --- | --- | --- |
| FC01 | 通过 | 静态断言覆盖面板、规划器接口及全部翻译目录，结果区的 Rename Output 已移除。 |
| FC02 | 通过 | 事前设置名称时校正后缀并按需编号，原有文件字节一致，非法路径及显式 ask 冲突被拒绝。 |
| FC03 | 通过 | 单图和批量中，两种锁定状态的双 Auto 均保留每张图的原尺寸。 |
| FC04 | 通过 | 固定宽度时，两种模式和锁定状态均根据横、竖、方图各自比例计算高度。 |
| FC05 | 通过 | 固定高度时，两种模式和锁定状态均根据各自比例计算宽度。 |
| FC06 | 通过 | 同一边界分别得到 18×12、12×18 和 18×18，预检与独立回读一致。 |
| FC07 | 通过 | 解锁后各图均为 18×18。改变比例的源列出拉伸影响。 |
| FC08 | 通过 | EXIF 定向后计算尺寸，半像素进位为 123，极窄结果最小为 1 px。超 WebP 单边和总像素限制时拒绝，显式放大限制有效。 |
| FC09 | 通过 | 可见的 Width、Height 标签对应各自 Auto 字段，编辑和清空相互独立，切换锁定只更新预览。 |
| FC10 | 通过 | 从 8×6 源切至 6×8 源、切换预设、转为批量、增加和删除源时保留 Custom 参数。批量剩一张仍使用批量模式，Reset 恢复双 Auto、Lock ON。 |
| FC11 | 通过 | 零、负数、小数、字母及超限尺寸均阻止提交。带空格和前导零的合法像素输入失焦后显示为 4，无源时仍能预设。 |
| FC12 | 通过 | Cocoa 鼠标拖动更新数值框和预计体积，实际 JPEG 字节与同画质参考转换一致。数值框反向驱动滑块，JPEG 和 WebP 分别记忆画质，PNG 禁用画质控件。 |
| FC13 | 通过 | 结果移走时，打开请求被拦截并保留面板。有效结果发出正确的文件 URL 后收起面板，Fovelle 查看窗口收到一次 Esc 即关闭。 |
| FC14 | 通过 | 指定路径的 AVIF 在原尺寸和 Custom 模式分别回读为 1200×1085、600×543，Custom 的 PNG 和 JPEG 均可回读。便携 AVIF 夹具保留 alpha，原件通过 SHA-256 比较。 |
| FC15 | 通过 | 在真实 CRYSTAL 卷上，两种尺寸模式均在预检返回换目录提示，测试目录只含原先占名文件。在 APFS 上两种模式均发布并可回读。 |
| FC16 | 通过 | 在实际面板使用 Custom 4×4 和锁定执行转换，结果显示 Saved，输出回读为 4×3。 |

**复现与交叉核验。** 改动前，AVIF 被识别为不支持的源，同源 PNG 在 CRYSTAL 上的原尺寸与 Custom 转换都返回 `staged-file`。独立探针观察到 exFAT 暂存 inode 在首次写入时变化，`RENAME_EXCL` 返回 ENOTSUP。第一轮回归额外发现旧命令行调用可以省略尺寸模式，保留兼容后，WebP 边界及 SVG/SVGZ 历史用例复验通过。 [基线用例](../build-thumbnail-release/test-results/conversion-fit/baseline-python.log) · [系统探针](../build-thumbnail-release/test-results/conversion-fit/darwin-storage.log) · [第一轮回归](../build-thumbnail-release/test-results/conversion-fit/ctest-first-pass.log)

**验证范围。** Open Output 测试拦截 Qt 文件 URL 请求，并在实际 Fovelle 查看窗口送入 Esc。正式发布的 Intel 与 macOS 15 矩阵需要单独验证，本机 QtSvg 依赖带有 macOS 27 链接提示。对 CRYSTAL，输入可直接读取，输出使用支持独占改名的目录。

---

# 格式转换面板调整测试完成报告

2026-11-28 在 macOS 27.0.1、arm64、Qt 6.12.0 的 Release 构建执行。9 条本轮验收全部通过，转换专项含历史回归共运行 20 个 Python 用例及 7 个 Cocoa QtTest 用例。 [构建日志](../build-thumbnail-release/test-results/conversion-refinement/build.log) · [专项日志](../build-thumbnail-release/test-results/conversion-refinement/ctest-conversion.log)

| 验收项 | 结果 | 核验 |
| --- | --- | --- |
| CR01 | 通过 | 文件菜单和快捷键只保留单图、批量入口，旧任务快捷键会被清理，翻译目录移除旧动作。 |
| CR02 | 通过 | 界面无高级区。独立回读验证动画保留、静态取首帧或当前帧、TIFF LZW 多页和默认去除 GPS。 |
| CR03 | 通过 | 打开并取消 Cocoa 文件夹选择器后，原目录保持不变，转换面板重新取得焦点。 |
| CR04 | 通过 | 单图显示 File Name，批量控件、放大限制和单项输出数量均已移除。 |
| CR05 | 通过 | 同目录批量输出到源目录；混合目录要求选择。显式选定后的批量输出成功。只读目录报告写入失败，真实目录替换停止后续输出。 |
| CR06 | 通过 | 单图放大、两轴联动、解锁、批量边界及双自动输入均符合预期。小于 1 像素的输入切换到像素后保留为 1 像素。 |
| CR07 | 通过 | 像素、百分比、英寸、厘米和毫米经过实际输出回读。JPG、PNG、TIFF 和 BMP 的物理单位样本带有 96 px/in 的密度。 |
| CR08 | 通过 | BMP 的估计字节数与实际文件逐项相等。界面按量级在字节和更大的字节单位之间切换。 |
| CR09 | 通过 | 批量显示 File Name Suffix 和放大限制，源列表及结果列表的高度约束均为 140–280 逻辑像素。 |

改动前的专项复现了旧任务动作及同目录批量缺少默认输出目录。改动后复验了只读目的地和实际目录替换。完整 CTest 回归 15/15 组通过。Cocoa 本地应用包冒烟覆盖 PNG/SVG/EPS 浏览解码和六种实际转换输出。当前测试环境为 arm64，macOS 15 和 x86_64 的正式产物验收仍使用原发布矩阵。 [变更前复现](../build-thumbnail-release/test-results/conversion-refinement/red.log) · [目录专项](../build-thumbnail-release/test-results/conversion-refinement/destination.log) · [完整回归](../build-thumbnail-release/test-results/conversion-refinement/ctest-regression.log) · [本地包冒烟](../build-thumbnail-release/test-results/conversion-refinement/local-artifact-smoke.log)

---

# 图片格式转换测试完成报告

2026-11-28 在 Apple Silicon Mac15,7、macOS 27.0.1（26A434）、Qt 6.12.0 的 arm64 Release 构建执行。转换专项共 **19 个用例全部通过**，包括 14 个 Python 用例与 5 个 Cocoa QtTest 用例。原有历史报告保留在下方。 [专项日志](../build-thumbnail-release/test-results/conversion/ctest-conversion.log) · [构建日志](../build-thumbnail-release/test-results/conversion/build.log)

| 验收项 | 结果 | 核验 |
| --- | --- | --- |
| CV01 | 通过 | 三个文件菜单入口、工作进程模式、构建和独占发布接口均已接线。 |
| CV02 | 通过 | JPG、PNG、WebP、GIF、BMP、TIFF 均独立回读，BMP 为 24 位，源文件字节保持一致。 |
| CV03 | 通过 | 半透明源预检列出铺底，未确认时无写入，确认后为线性白底合成。 |
| CV04 | 通过 | WebP 原始 16,384×32 被拒绝，目标 16,383×32 可正确回读。 |
| CV05 | 通过 | 已有文件与悬空符号链接未被改写；换号生成第三个候选名，跳过无写入。 |
| CV06 | 通过 | 双页 TIFF 保留异尺寸页，拆分 PNG 名称及页序一致。 |
| CV07 | 通过 | Pillow 回读 GIF 与 WebP 的两帧、30/120 ms、无限循环及交替透明区域。 |
| CV08 | 通过 | SVG 和 SVGZ 按 16×12 栅格化，外部引用被拒绝，Bayer DNG 输出为 512×512。 |
| CV09 | 通过 | 源被换入后，携带原版本的请求无法发布。 |
| CV10 | 通过 | 混合输入只有在明确接受排除时发布有效项。 |
| CV11 | 通过 | JPG 和 PNG 默认去除 GPS，单独授权后可回读经纬度，EXIF 方向应用一次。 |
| CV12 | 通过 | 用 PNG 行数据及 TIFF 无压缩像素条带独立核对 256、20002、60000，JPG 和 PNG 的 sRGB ICC 可回读。 |
| CV13 | 通过 | 第一项提交后登记取消，保留首项。重试只新增第二项。 |
| CV14 | 通过 | 首项提交后换掉目的路径，旧目录保留首项，替代目录保持空。 |
| CV15 | 通过 | 空窗可进批量面板，单图动作冻结源，切图后仍发布初始图，Esc 收起后可从任务入口重开。 |
| CV16 | 通过 | alpha 为 1、17、128、255 的可见 RGB 和 alpha 值逐样相等。 |
| CV17 | 通过 | 启动清理删除身份匹配的暂存，保留已被替换的文件及其记录。 |
| CV18 | 通过 | 6,000×4,000 JPEG 转 JPG 90 并独立回读成功。30 次 CLI 端到端 P95 为 0.237 s。 |
| CV19 | 通过 | 同名失败后拒绝父路径，纠正后缀并以新名称发布，原占名文件字节保持一致。 |

## 回归与本地包

首轮完整回归发现转换对话框绕过统一消息框约定，以及新增 CTest 条目违反仓库时限规则。确认和退出决策已改用主题一致的专用对话框，CTest 条目恢复仓库的无固定时限配置。最终完整 CTest 回归 **15/15 组通过**，用时 100.55 秒。 [最终回归日志](../build-thumbnail-release/test-results/conversion/ctest-regression.log) · [首轮回归日志](../build-thumbnail-release/test-results/conversion/ctest-regression-initial.log)

本地 Release 应用副本装入仓库已有的固定版本 Ghostscript 后，产物冒烟通过 Cocoa 启动、PNG/SVG/EPS 浏览解码及六种实际转换输出的签名检查。qmake 6.12 首次构建暴露出生成的表单头文件缺少源码包含路径，补上该路径后完整构建成功，其应用通过 14 个 Python 转换用例。 [qmake 日志](../build-thumbnail-release/test-results/conversion/qmake.log) · [本地包冒烟](../build-thumbnail-release/test-results/conversion/local-artifact-smoke.log) · [24 MP 基准](../build-thumbnail-release/test-results/conversion/benchmark.log)

## 发布验证余项

当前实测覆盖本机 arm64。Homebrew QtSvg 链接时报告其构建目标为 macOS 27.0，因此 macOS 15、x86_64、Qt 5 全量回退、签名公证和 Gatekeeper 仍需在对应环境运行。CLI 基准包含进程启动与预检。面板 P95、浏览并发延迟、父子进程合计内存峰值、旁白（VoiceOver），以及卷掉线和系统更新中断尚未完成发布矩阵。动画独立回读覆盖所列夹具，跨浏览器短延时与有限循环矩阵仍待验证。当前同时执行一个活动批次，受限 SVG/SVGZ 之外的矢量内容与条件 HDR、HEIF、APNG、EPS 转换入口尚未启用。

---

# 设置页悬浮提示验收结果

2026-11-25 在 macOS 27.0.1、Qt 6.12.0 的 ARM64 Release 构建验证。设置专项 **3/3 通过**，耗时 7.56 秒。 [构建日志](../build-thumbnail-release/test-results/settings-hover/build.log) · [设置专项日志](../build-thumbnail-release/test-results/settings-hover/ctest-settings.log)

| 验收项 | 结果 | 核验 |
| --- | --- | --- |
| HT01 | 通过 | 确认 UI 属性、提示赋值和四种翻译均已移除。XML 和代码格式检查通过。 |
| HT02 | 通过 | 向原 1:1 标签、开关及快捷键两列发送悬浮事件。界面未弹出提示，标签伙伴、无障碍名称和可见编辑说明仍有效。 |
| HT03 | 通过 | 恢复默认快捷键后，表格显示正确绑定，未写入悬浮提示。 |

改动前的 QtTest 分别复现了 1:1 标签悬浮提示和编辑后表格仍有提示数据。设置静态审计中三项历史规则的结果与基线一致。验证范围为本机 Cocoa 及应用生成的提示。 [改动前复现](../build-thumbnail-release/test-results/settings-hover/baseline.log) · [静态核验](../build-thumbnail-release/test-results/settings-hover/static.log) · [历史规则对照](../build-thumbnail-release/test-results/settings-hover/static-baseline-comparison.log)

---

# 默认图像查看器开关验收结果

2026-11-25 在 macOS 27.0.1、Qt 6.12.0 的 ARM64 Release 构建验证。默认 CTest **13/13 通过**，耗时 98.34 秒。格式和改动相关静态检查通过。 [构建日志](../build-thumbnail-release/test-results/settings-viewer-switch/build.log) · [静态日志](../build-thumbnail-release/test-results/settings-viewer-switch/static.log) · [CTest 日志](../build-thumbnail-release/test-results/settings-viewer-switch/ctest.log)

| 验收项 | 结果 | 核验 |
| --- | --- | --- |
| AV01 | 通过 | 检查了表单和无障碍名称。浅色、深色截图均确认文件关联组只有标题和一行标签与开关。 |
| AV02 | 通过 | 激活路径分别接受鼠标和空格键，选中状态只随确认值更新。 |
| AV03 | 通过 | 使用系统只读结果交叉核对显示状态。进行中禁止重复点击，并在结束时重新核对。 |
| AV04 | 通过已执行用例 | 五种语言布局、三页设置、文件关联状态分类及替代请求的错误和取消行为通过。 |

更换已关联格式的默认查看器由 macOS 管理。测试未改写系统文件关联，真实系统授权与 macOS 15 实机显示尚未核验。 [浅色截图](../build-thumbnail-release/test-results/settings-viewer-switch/screenshots/general-light.png) · [深色截图](../build-thumbnail-release/test-results/settings-viewer-switch/screenshots/general-dark.png)

---

# 按方案优化 macOS 设置窗口的完成报告

2026-11-25 在 Apple M3 Pro、macOS 27.0.1、Qt 6.12.0 和 Cocoa 的 Release 构建中验证。最终默认 CTest **13/13 通过**，耗时 95.52 秒。 [技术设计](technical_design_document.md) · [验收规范](test_case_specification.md) · [最终回归日志](../build-thumbnail-release/test-results/settings-form/verified-ctest.log)

## 实现文件

- 设置页布局与表单组件见 [qvoptionsdialog.ui](../src/qvoptionsdialog.ui)、[qvoptionsdialog.cpp](../src/qvoptionsdialog.cpp) 和 [qvsettingswidgets.h](../src/qvsettingswidgets.h)。三页共用宽度和样式。开关使用 AppKit 的迷你开关绘制，Qt 保留键盘事件和可选中状态。数字输入沿用 SpinBox 的解析与步进，标签单独显示单位。
- [qvcocoafunctions.mm](../src/qvcocoafunctions.mm) 读取系统默认应用，按唯一内容类型串行发送授权请求，并返回失败或取消结果。界面把读取结果作为状态来源。
- 五种语言沿用原有翻译机制。CMake 注册设置布局、快捷键和数据模型三个专项测试。 [QtTest](../tests/tst_qviewtests.cpp) · [CTest 注册](../tests/CMakeLists.txt)

## 验收结果

| 编号 | 结果 | 核验 |
| --- | --- | --- |
| SF01 | 通过 | 三段原生顶部导航保留。标准场景宽 500 pt，切换高度随内容变化。五种语言布局、2× 缩放和首次居中通过。 [设置专项](../build-thumbnail-release/test-results/settings-form/verified-layout.log) · [缩放](../build-thumbnail-release/test-results/settings-form/verified-scaled.log) · [窗口](../build-thumbnail-release/test-results/settings-form/verified-window.log) |
| SF02 | 通过 | General 六组和 Mouse 三组使用圆角分组、轻量菜单、右侧控件和细分隔。步进按钮在实测点击后把 5.0 改为 5.1，原范围、精度和持久化键均通过。AppKit 开关的开启与关闭图像不同，Space 可更新原设置键。 [设置专项](../build-thumbnail-release/test-results/settings-form/verified-layout.log) |
| SF03 | 通过 | 按动作名和原生快捷键符号查找，未绑定显示为破折号。隐藏的动作无法编辑，清空搜索后原绑定与编辑索引一致，双击、冲突、取消和恢复默认通过。 [快捷键回归](../build-thumbnail-release/test-results/settings-form/verified-shortcuts.log) |
| SF04 | 通过已执行用例 | 对 macOS 执行只读查询，并测试已关联、部分、未关联和未知分类。替代请求通过真实串行调度，验证去重、失败保留、重复请求拦截和取消后停止。真实写入授权仍未实测。 [设置专项](../build-thumbnail-release/test-results/settings-form/verified-layout.log) |
| SF05 | 通过本机用例 | 浅色和深色三页均截图并审阅。Command–W、Space、数值步进及面板焦点通过。 [设置专项](../build-thumbnail-release/test-results/settings-form/verified-layout.log) · [窗口](../build-thumbnail-release/test-results/settings-form/verified-window.log) |
| SF06 | 构建及回归通过 | Release 构建通过，默认 CTest 13/13，格式和源码检查通过。核对了 macOS 15.0 部署配置与 AppKit API 可用性。实际运行系统为 macOS 27.0.1。 [构建](../build-thumbnail-release/test-results/settings-form/verified-build.log) · [静态检查](../build-thumbnail-release/test-results/settings-form/static.log) · [最终回归](../build-thumbnail-release/test-results/settings-form/verified-ctest.log) |

## 实际窗口截图

以下为真实 Cocoa 窗口的 2× Retina 截图。三页在该显示器上的窗口宽度均为 500 pt。含工具栏的截图高度分别为 General 720 pt、Shortcuts 590 pt、Mouse & Trackpad 485 pt。

| 面板 | 浅色 | 深色 |
| --- | --- | --- |
| General | [截图](../build-thumbnail-release/test-results/settings-form/screenshots/general-light.png) | [截图](../build-thumbnail-release/test-results/settings-form/screenshots/general-dark.png) |
| Shortcuts | [截图](../build-thumbnail-release/test-results/settings-form/screenshots/shortcuts-light.png) | [截图](../build-thumbnail-release/test-results/settings-form/screenshots/shortcuts-dark.png) |
| Mouse & Trackpad | [截图](../build-thumbnail-release/test-results/settings-form/screenshots/mouse-trackpad-light.png) | [截图](../build-thumbnail-release/test-results/settings-form/screenshots/mouse-trackpad-dark.png) |

## 回溯与验证边界

首轮截图和测试发现了原生开关裁切、下拉框边缘偏移及文件关联按钮在初始布局尚未完成时的几何问题。后续固定了控件的自然布局尺寸，复核了五种语言和视觉效果，并补测了深色步进箭头的点击。一次中途完整回归的缩略图套件出现窗口激活超时，最终同机重跑时该套件及设置专项均通过。 [首轮布局](../build-thumbnail-release/test-results/settings-form/initial-layout.log) · [中途回归](../build-thumbnail-release/test-results/settings-form/complete-ctest.log) · [最终回归](../build-thumbnail-release/test-results/settings-form/verified-ctest.log)

本次验证使用主机当前系统强调色，未实机复验 macOS 15、VoiceOver、提高对比度或减少透明度组合。真实关联授权及系统实际写入保持为未验证项。现有本机 QtSvg 动态库构建于 macOS 27，链接器对 macOS 15 部署目标给出版本提示。 [构建](../build-thumbnail-release/test-results/settings-form/verified-build.log)

---

# macOS 设置窗口重构测试完成报告

2026-11-25 在 Apple M3 Pro、macOS 27.0.1、Qt 6.12.0、Cocoa 和 Release 构建下完成验证。默认 CTest **12/12 通过**，耗时 94.85 秒。 [技术设计](technical_design_document.md) · [验收规范](test_case_specification.md) · [完整回归日志](../build-thumbnail-release/test-results/settings-redesign/ctest.log)

## 验收结果

| 编号 | 结果 | 证据 |
| --- | --- | --- |
| UI01 | 通过 | 从实际 AppKit 工具栏读到三个可见分段的标签和图标。发送分段动作能选中 Mouse & Trackpad 和 General。 [设置专项](../build-thumbnail-release/test-results/settings-redesign/complete-layout.log) |
| UI02 | 通过 | 五种语言均以 512 pt 客户区宽度切换面板，各页高度随内容变化，无水平滚动。生产应用探针报告三个面板共用 468 pt 内容区。 [设置专项](../build-thumbnail-release/test-results/settings-redesign/complete-layout.log) · [生产应用探针](../build-thumbnail-release/test-results/settings-redesign/system.log) |
| UI03 | 通过 | 验证五组的顺序、控件归属、原始设置值与次要文件关联按钮状态。 [设置专项](../build-thumbnail-release/test-results/settings-redesign/complete-layout.log) · [功能回归](../build-thumbnail-release/test-results/settings-redesign/complete-feature.log) |
| UI04 | 通过 | 三组共 10 个下拉框等宽、右缘对齐，组内采用统一行距。西班牙语长选项参与页内下拉框宽度测量。 [设置专项](../build-thumbnail-release/test-results/settings-redesign/complete-layout.log) |
| UI05 | 通过 | 两列表格的五个分类标题不可选择，每个动作行映射到正确编辑器，显示 macOS 原生快捷键符号。双击和按钮入口均通过。 [快捷键回归](../build-thumbnail-release/test-results/settings-redesign/complete-shortcuts.log) |
| UI06 | 通过 | 录入已占用快捷键时显示冲突并禁止保存。恢复当前动作默认值后可确认保存，取消和 Escape 流程通过。 [快捷键回归](../build-thumbnail-release/test-results/settings-redesign/complete-shortcuts.log) |
| UI07 | 通过 | 审阅三页在 Aqua 和 Dark Aqua 下的六张实际窗口截图，核对标题、对齐、对比度、滚动区域和复选标记。 [外观验证](../build-thumbnail-release/test-results/settings-redesign/complete-layout.log) |
| UI08 | 通过 | 应用与 QtTest Release 构建、格式、源码检查、四个非英语目录新增文案与默认 CTest 通过。 [构建日志](../build-thumbnail-release/test-results/settings-redesign/build-complete.log) · [完整回归日志](../build-thumbnail-release/test-results/settings-redesign/ctest.log) |
| UI09 | 通过 | 从主窗口打开设置时，第一帧与主窗口居中。设置保持非模态原生父子关系，切换面板不把焦点转移到外观下拉框。 [窗口回归](../build-thumbnail-release/test-results/settings-redesign/complete-window.log) |

## 真实窗口截图

截图来自 2× Retina。三个面板的原生窗口宽均为 512 pt。截图中的 General、Shortcuts、Mouse & Trackpad 高度分别为 584、472、452 pt，包含工具栏。

| 面板 | 浅色 | 深色 |
| --- | --- | --- |
| General | [截图](../build-thumbnail-release/test-results/settings-redesign/screenshots/general-light.png) | [截图](../build-thumbnail-release/test-results/settings-redesign/screenshots/general-dark.png) |
| Shortcuts | [截图](../build-thumbnail-release/test-results/settings-redesign/screenshots/shortcuts-light.png) | [截图](../build-thumbnail-release/test-results/settings-redesign/screenshots/shortcuts-dark.png) |
| Mouse & Trackpad | [截图](../build-thumbnail-release/test-results/settings-redesign/screenshots/mouse-trackpad-light.png) | [截图](../build-thumbnail-release/test-results/settings-redesign/screenshots/mouse-trackpad-dark.png) |

## 回溯与验证边界

视觉与回归测试发现紧凑工具栏会省略普通工具栏项的标签、Cocoa 布局边距会使混合控件偏移，以及工具栏挂载时原生窗口会报告临时内容尺寸。最终使用 AppKit 分段控件显式显示名称与图标，按同一页最宽的本地化选择项定宽，并用固定客户区加原生边距计算首次居中位置。 [早期布局结果](../build-thumbnail-release/test-results/settings-redesign/focused.log) · [早期定位日志](../build-thumbnail-release/test-results/settings-redesign/geometry-debug.log) · [最终回归](../build-thumbnail-release/test-results/settings-redesign/complete-window.log)

项目最低部署目标为 macOS 15.0。已核对所用 AppKit 接口的可用性，实际渲染覆盖 macOS 27.0.1 和主机当前系统强调色。macOS 15 实机外观与其他系统强调色仍待独立验证。本机 QtSvg 依赖构建于 macOS 27，链接器为 macOS 15 部署目标给出版本差异提示。 [构建日志](../build-thumbnail-release/test-results/settings-redesign/build-complete.log)

---

# 移除双图对比加载预算的测试完成报告

2026-11-25 在 Apple M3 Pro、36 GiB 统一内存、macOS 27.0.1、Cocoa、Qt 6.12.0 上验证 Release 构建。 [技术设计](technical_design_document.md) · [测试规范](test_case_specification.md)

## 基线复现

在改动生产代码前，用新测试运行现有比较实现。超大候选 SVG、超大参考 SVG 和多窗口持有候选三个场景均返回旧的预算错误。65 MiB JPEG、损坏文件替换和动画拒绝三个对照通过。静态检查发现旧预算接口和缺少分配异常处理。 [动态基线](../build-thumbnail-release/test-results/comparison-unlimited/baseline-dynamic.log) · [静态基线](../build-thumbnail-release/test-results/comparison-unlimited/baseline-static.log)

## 原子验收结果

| 编号 | 结果 | 观测 |
| --- | --- | --- |
| UB01 | 通过 | 候选入口只接收文件路径。源码和翻译检查确认比较预算及相关记账已移除。 |
| UB02 | 通过 | 80000 × 80000 SVG 替换 B，仍为矢量，保留完整逻辑尺寸。 |
| UB03 | 通过 | 80000 × 80000 SVG 作为 A 时，1000 × 800 BMP 候选完整加载，两侧路径和尺寸正确。 |
| UB04 | 通过 | 三个并存窗口均持有各自的 12500 × 12500 SVG 候选，完整尺寸与状态均通过。 |
| UB05 | 通过 | 带 65 MiB 编码文件的候选以完整 1600 × 1200 原生 SDR 加载。 |
| UB06 | 通过 | 源码检查确认解码前后复核版本和取消状态，比较队列仍串行执行，提交受请求编号、活动状态和错误结果保护。 |
| UB07 | 通过 | PPM 尺寸可读取而像素解码失败，窗口显示错误并保留 B，重试后提交最近的有效候选。 |
| UB08 | 通过 | 四帧 GIF 显示动画拒绝提示，B 继续显示。 |
| UB09 | 通过 | 最大化窗口的两边均以 8064 × 6048 原生 HDR 加载同一路径。 |
| UB10 | 通过 | 最大化窗口的两边均提交独立的 16384 × 9216 HDR 图像，实际呈现 RGBA16Float 首帧。测试执行且无跳过。 |
| UB11 | 通过 | 发起加载后退出并再进入，旧任务未向新会话提交。 |
| UB12 | 通过 | 发起替换后移除 B，旧任务未重新填充候选，A 继续显示。 |
| UB13 | 通过（静态） | `std::bad_alloc` 处理分支返回可翻译的内存错误。动态故障覆盖使用 UB07 的确定性解码失败。 |

## 回归与验证边界

应用及 QtTest 构建成功。双图 6 项静态检查通过。常规动态阶段 30 项通过，独立 16K 阶段 3 项通过，两者的计数均包含套件初始化和清理，无跳过。默认 CTest 10/10 通过，总耗时 88.12 秒。仓库格式检查、比较测试文件的格式检查以及 `git diff --check` 通过。 [构建日志](../build-thumbnail-release/test-results/comparison-unlimited/build.log) · [CTest 日志](../build-thumbnail-release/test-results/comparison-unlimited/ctest.log) · [格式检查](../build-thumbnail-release/test-results/comparison-unlimited/format.log)

UB13 通过源码验证。实际耗尽系统内存、系统强制终止以及不同设备上的 GPU 分配失败均未实测。本机 QtSvg 面向 macOS 27 构建，链接器对项目的 macOS 15 部署目标提示版本差异。本轮运行覆盖 macOS 27.0.1。 [构建日志](../build-thumbnail-release/test-results/comparison-unlimited/build.log)

---

# 最大化双 16K HDR 对比测试完成报告

验证环境为 Apple M3 Pro、36 GiB 统一内存、macOS 27.0.1、Cocoa、Qt 6.12.0 和 Release 构建。本次可用比较预算为 16 GiB。 [技术设计与正确性论证](technical_design_document.md) · [逐条测试规范](test_case_specification.md)

## 基线复现

用上一轮预算实现打开 16384 × 9216 增益图 JPEG 作为参考，再将同文件作为候选。最大化窗口的候选预算为 0，出现原预算错误。源码契约也确认旧路径存在比较预览回退。 [基线动态复现](../build-thumbnail-release/test-results/comparison-16k-hdr/baseline-16k-window.log) · [静态基线](../build-thumbnail-release/test-results/comparison-16k-hdr/baseline-static.log)

## 原子验收结果

| 编号 | 结果 | 观测 |
| --- | --- | --- |
| K01 | 通过 | 最大化窗口成功加载两张内容不同的 16384 × 9216 图像。两侧拥有不同的原生 HDR 对象，源尺寸均完整。 |
| K02 | 通过 | 以测试 EDR 余量 2.0 等待两侧首帧。两侧均报告有效的 HDR、原生 Metal 首帧和 RGBA16Float，内容亮度余量大于 1。 |
| K03 | 通过 | 8064 × 6048 便携 HDR JPEG 在最大化下可用同一路径加载到两侧，两侧均保留原生 HDR。 |
| K04 | 通过 | 对普通 JPEG，预算少 1 字节时返回错误且没有图像或预留，恰好足额时返回完整尺寸的原生 SDR 候选。 |
| K05 | 通过 | 65 MiB 有效 JPEG 的真实文件字节参与预算。少 1 字节时拒绝，足额时完整加载。 |
| K06 | 通过 | 超大 SVG 替换触发预算错误，原候选继续显示。 |
| K07 | 通过 | 活结果耗尽进程共享余量后，另一个候选被拒绝。释放结果后重试成功并按保留成本持有预留。 |
| K08 | 通过 | 物理内存容量函数、Retina 画布计费、64 Mi 像素估算分界及饱和扣减均通过，16K 配对在 16 GiB 配置满足预算。 |
| K09 | 通过 | 在完整解码前校验窗口和进程预留，解码后复核文件版本和保留量，交付仍受选择编号保护。比较加载器仅有完整解码路径。 |

## 回归与补充实测

应用和 QtTest 构建完成。双图专项 CTest 3/3 通过，无失败或跳过。默认 CTest 10/10 通过。格式和 `git diff --check` 均通过。初次全量回归发现新增测试的 CTest 超时配置与仓库约定不符，统一为仓库现有配置后重新执行。 [构建](../build-thumbnail-release/test-results/comparison-16k-hdr/build.log) · [双图专项](../build-thumbnail-release/test-results/comparison-16k-hdr/focused.log) · [默认回归](../build-thumbnail-release/test-results/comparison-16k-hdr/default-ctest.log)

独立载入用户文件 `1.JPG`，在 1728 × 984、DPR 2 的最大化窗口向 B 选择相同路径。结果为两侧均保持原生 HDR。最终双 16K 专项进程的最大常驻集约 5.87 GiB，系统记录的峰值内存足迹约 12.29 GiB。这两个系统指标采用不同统计口径。 [原始样本复验](../build-thumbnail-release/test-results/comparison-16k-hdr/actual-sample.log) · [最终双 16K 专项资源记录](../build-thumbnail-release/test-results/comparison-16k-hdr/16k-dynamic.log)

验证覆盖本机可解码的 ISO 增益图 JPEG 和该机的 Metal 渲染路径。其他硬件和格式的实际峰值仍未知。16K 压力用例根据比较预算判断运行条件。当前本机 QtSvg 链接器提示，其构建面向 macOS 27，而项目部署目标为 macOS 15。 [构建与部署目标日志](../build-thumbnail-release/test-results/comparison-16k-hdr/build.log)

## 复现命令

```bash
cmake --build build-thumbnail-release --target Fovelle fovelle_tests -j 8
ctest --test-dir build-thumbnail-release -R '^FovelleComparison' --output-on-failure -V
ctest --test-dir build-thumbnail-release --output-on-failure
```

---

# 双图对比 HDR 加载预算测试完成报告

基线为 `f8cd0cd`。验证环境为 Apple Silicon、macOS 27.0.1、Cocoa、Qt 6.12.0 和 Release 构建。 [技术设计与正确性论证](technical_design_document.md) · [原子验收标准与测试用例](test_case_specification.md)

## 基线复现

基线确认 8064 × 6048 的 A 已进入原生 HDR 路径，拖入同尺寸增益图 JPEG 后，B 未加载且显示 “This image exceeds the comparison memory budget.”。基线还在窗口余量恰好 16 MiB、便携 RAW 预览和释放进程预留后重试三个场景中失败。本次新增的静态预算契约在基线失败，完整原生候选与拒绝后保留旧图两个对照通过。 [基线动态日志](../build-thumbnail-release/test-results/comparison-hdr-budget/baseline-dynamic.log) · [基线静态日志](../build-thumbnail-release/test-results/comparison-hdr-budget/baseline-static.log)

## 逐项验收

| 编号 | 结果 | 验证证据 |
| --- | --- | --- |
| HC01 | 通过 | 48.8 MP 增益图 JPEG 成功进入 B，状态为 “SDR preview”，预览长边不超过 1024，A 保持原生 HDR。 |
| HC02 | 通过 | 3600 × 3600 PNG 成功替换 B，并保持文件的逻辑尺寸。 |
| HC03 | 通过 | 窗口余量比 16 MiB 少 1 字节时拒绝，恰好 16 MiB 时接受。 |
| HC04 | 通过 | 64 MiB + 1 字节的文件报告预算错误，结果无预留。 |
| HC05 | 通过 | 便携 DNG 在 10 MiB 窗口余量下返回 512 × 512 预览，预留符合窗口上限。 |
| HC06 | 通过 | 预算足够的候选图以原生 HDR 加载，交换和调整窗格后继续使用原生视口。 |
| HC07 | 通过 | 超大 SVG 被拒绝，原候选仍显示。 |
| HC08 | 通过 | 静态检查核对窗口余量、进程级原子预留、解码前的预留顺序和交付前的预留收缩。 |
| HC09 | 通过 | 进程中保留 61 个结果时拒绝新预览，释放后同一输入重试成功。 |
| HC10 | 通过 | 声明 16000 × 16000 的 JPEG 即使有 512 MiB 窗口余量也被进程级预算拒绝。 |
| HC11 | 通过 | EXIF 方向 6 得到 768 × 1024 预览和 1200 × 1600 逻辑尺寸。 |
| HC12 | 通过 | 解码结束后，预留等于实际栅格字节的两倍加 8 MiB。 |

## 回归与验证范围

应用及 QtTest 均构建成功。双图专项的 5 项静态检查和 QtTest 报告的 30 项动态结果全部通过，专项再连续运行三轮均通过。默认 CTest 9/9 通过。仓库格式检查、比较测试文件的格式检查及 `git diff --check` 通过。 [构建日志](../build-thumbnail-release/test-results/comparison-hdr-budget/build.log) · [双图专项](../build-thumbnail-release/test-results/comparison-hdr-budget/focused.log) · [专项三轮](../build-thumbnail-release/test-results/comparison-hdr-budget/repeat.log) · [默认回归](../build-thumbnail-release/test-results/comparison-hdr-budget/default-ctest.log)

用本机相机样本直接调用生产加载器补测。48.8 MP HDR JPEG 和 ProRAW 互作参考及候选时成功。其余 DNG、NEF 和生成的单帧 HEIC 也返回长边为 1024 的预览。实际用户文件和系统编解码器的进程峰值内存仍未知。本机链接器提示所用 QtSvg 构建面向 macOS 27，而项目部署目标为 macOS 15。 [相机样本日志](../build-thumbnail-release/test-results/comparison-hdr-budget/camera-sample.log) · [HEIC 样本日志](../build-thumbnail-release/test-results/comparison-hdr-budget/heif-sample.log)

## 复现命令

```bash
cmake --build build-thumbnail-release --target Fovelle fovelle_tests -j 8
ctest --test-dir build-thumbnail-release -R '^FovelleComparison' --output-on-failure -V
ctest --test-dir build-thumbnail-release -R '^FovelleComparison' --repeat until-fail:3 --output-on-failure
ctest --test-dir build-thumbnail-release --output-on-failure
```

---

# 退出双图后拖动和 Z 键的测试完成报告

验证基线为 `871ec1b`。本机使用 Apple Silicon、macOS 27.0.1、Qt 6.12.0、Cocoa、Release。 [技术设计与正确性论证](technical_design_document.md) · [逐条测试规范](test_case_specification.md) · [恢复实现](../src/qvgraphicsview.cpp)

## 修复前后的证据

基线有 3 个动态失败、1 个新增静态失败。记录同为 175% 时，旋转镜像的视图实际矩阵仍是单位比例。300% 的小图退出后，鼠标拖动未改变滚动位置。约 48% 的适合视图退出后，Z 留在同一倍率。双图内先把倍率改为不同值的对照组通过，定位到同倍率的提前返回。 [基线动态](../build-thumbnail-release/test-results/comparison-exit/baseline-dynamic.log) · [基线静态](../build-thumbnail-release/test-results/comparison-exit/baseline-static.log)

| 编号 | 结果 | 已核验行为 |
| --- | --- | --- |
| EXIT01 | 通过 | 同倍率及不同倍率两组都恢复进入前的 175%、旋转镜像矩阵和可见中心。由 B 按 Esc 后焦点回到 A，窗口保持打开。 |
| EXIT02 | 通过 | 按 Esc 后，300% 参考图的视口响应通过 Qt 视口投递的鼠标按下、移动和释放事件，水平滚动位置改变。 |
| EXIT03 | 通过 | 按 Esc 后第一次 Z 使适合视图实际到达 100% 并产生滚动范围，第二次 Z 恢复初始适合倍率和实际变换。 |
| EXIT04 | 通过 | 已加载视口直接提交几何，启动无图路径沿用原缩放入口。恢复中心先于还焦。 |

Fovelle 应用及 QtTest 构建通过。双图专项连续三轮通过，每轮无失败或跳过。默认 CTest 9/9 通过，格式和差异检查通过。 [应用与测试构建](../build-thumbnail-release/test-results/comparison-exit/build.log) · [专项三轮](../build-thumbnail-release/test-results/comparison-exit/focused-repeat.log) · [静态逐项](../build-thumbnail-release/test-results/comparison-exit/static.log) · [默认回归](../build-thumbnail-release/test-results/comparison-exit/default-ctest.log)

本轮验证覆盖本机 Cocoa 的事件分发、滚动范围和视图变换。其他 macOS 版本及外接显示器上的物理输入未实测。本地 QtSvg 构建针对 macOS 27，链接器报告其与项目 macOS 15 部署目标的差异。

## 复现命令

```bash
cmake --build build-thumbnail-release --target Fovelle fovelle_tests -j 8
ctest --test-dir build-thumbnail-release -V -R '^FovelleComparison' --repeat until-fail:3
ctest --test-dir build-thumbnail-release --output-on-failure
```

---

# 双图分隔条与初始等宽测试完成报告

仓库基线为 `796e521`。验证环境为 Apple Silicon、macOS 27.0.1、Qt 6.12.0、Cocoa、Release。实现见 [对比分隔器](../src/qvcomparison.cpp) 和 [Cocoa 指示层](../src/qvcocoafunctions.mm)。设计与用例见 [技术设计](technical_design_document.md) 和 [测试规范](test_case_specification.md)。

## 基线复现

同一版新增测试在修复前得到 6 个动态失败、1 个新增静态失败。三种初始窗口宽度分别得到左右 350 / 603、351 / 603 和 251 / 432 个逻辑像素。静止手柄未按要求绘制中央笔画，拖动时现有橡皮筋未进入 Cocoa 根图层的前景。 [基线动态](../build-thumbnail-release/test-results/comparison-divider/baseline-dynamic.log) · [基线静态](../build-thumbnail-release/test-results/comparison-divider/baseline-static.log)

## 逐条结果

| 编号 | 结果 | 已核验行为 |
| --- | --- | --- |
| DIV01 | 通过 | 偶数、奇数和窄窗口均平分扣除分隔条后的可用空间，两列最多差一个逻辑像素。 |
| DIV02 | 通过 | Qt 手柄覆盖实际间隙，抓取的像素显示笔画沿中线对称，边缘为底色。 |
| DIV03 | 通过 | 偏心按下后，临时线的中心仍正确。临时原生层与 HDR 视口相交时高于重叠的窗口根子层。拖动中列宽保持，释放后指示线撤除，最终手柄中心与最后指示位置一致。 |
| DIV04 | 通过 | 丢失鼠标抓取即撤掉指示线，旧释放不会改变宽度，双击恢复等宽。 |
| DIV05 | 通过 | 静态契约覆盖对称最小宽度、合法拖动位置及 Cocoa 指示层入口。 |

应用和测试构建通过，默认 CTest 9/9 通过，双图专项连续三轮通过，`git diff --check` 及 C++ 格式检查通过。 [构建](../build-thumbnail-release/test-results/comparison-divider/build.log) · [默认回归](../build-thumbnail-release/test-results/comparison-divider/default-ctest.log) · [专项重复](../build-thumbnail-release/test-results/comparison-divider/focused-repeat.log) · [静态逐项](../build-thumbnail-release/test-results/comparison-divider/static.log)

## 验证边界

额外以 `QT_SCALE_FACTOR=2` 运行 6 个新增动态用例。Qt 将测试窗口判定为超出已知屏幕，在开启警告即失败时终止。在保留警告并继续执行时，6 个用例均通过。该验证使用模拟缩放与实际 Cocoa 图层树。macOS 15／26 和外接 EDR 显示器的物理呈现仍待对应硬件验证。 [模拟缩放警告](../build-thumbnail-release/test-results/comparison-divider/scale-2.log) · [模拟缩放继续执行](../build-thumbnail-release/test-results/comparison-divider/scale-2-no-fatal.log)

## 复现命令

```bash
cmake --build build-thumbnail-release --target Fovelle fovelle_tests -j 8
ctest --test-dir build-thumbnail-release --output-on-failure
ctest --test-dir build-thumbnail-release -V -R '^FovelleComparison' --repeat until-fail:3
```

---

# 双图对比模式测试完成报告

本轮以 `31f2918` 的生产代码和 [双图方案](design.md) 为基线。在 Apple Silicon、macOS 27.0.1、Qt 6.12.0、Cocoa、Release 下重新构建 Fovelle 与 QtTest。实现位于 [双图界面与控制器](../src/qvcomparison.cpp)，采用 [技术设计及正确性论证](technical_design_document.md) 和 [逐条测试规范](test_case_specification.md)。

## 结果

- 16 条原子验收通过，包括 2 条静态契约和 14 条 QtTest 行为。专项 CTest 连续运行三轮，每轮均无失败和跳过。 [专项日志](../build-thumbnail-release/test-results/comparison/focused-repeat.log) · [静态逐项日志](../build-thumbnail-release/test-results/comparison/static.log)
- 默认 CTest 9/9 通过，耗时 78.93 秒。覆盖已有快速检查、便携 HDR 样本、适合窗口和缩略图回归。 [默认回归日志](../build-thumbnail-release/test-results/comparison/default-ctest.log)
- CMake 成功构建应用和测试。源码格式、简繁中翻译 XML 和 `git diff --check` 通过。本机 QtSvg 最低系统版本为 27.0，连接器仍报告与 15.0 部署目标的版本差异。 [构建日志](../build-thumbnail-release/test-results/comparison/build.log)

| 编号 | 执行结果 | 已核验行为 |
| --- | --- | --- |
| CMP01 | 通过 | 入口随图片就绪变化，Esc 恢复单图和进入前倍率。 |
| CMP02 | 通过 | 跨目录 B 提交，A 不变，两视口不重叠。 |
| CMP03 | 通过 | 两列应用共同因子，倍率饱和保留比例，反向立即响应。 |
| CMP04 | 通过 | 关闭缩放联动后 B 改变倍率且 A 的视口变换不变。 |
| CMP05 | 通过 | 源端剩余 20 像素时目标移动 10，回拖立即响应，无滚动范围的源轴不带动另一列，关闭联动后目标不动。 |
| CMP06 | 通过 | 不等宽交换两次恢复位置，焦点和手动倍率随图移动。 |
| CMP07 | 通过 | 坏文件保留原 B，随后最新请求提交到交换后的位置。 |
| CMP08 | 通过 | 退出并重进时旧候选无法回填，普通打开可继续使用。 |
| CMP09 | 通过 | 超大 SVG 被准入检查拒绝，原 B 保留。 |
| CMP10 | 通过 | HDR 增益图交换后原生裁切坐标与 Qt 视口一致，原生内容代次保持。 |
| CMP11 | 通过 | 菜单、同步选项、文件选择、无障碍名称与构建接入存在。 |
| CMP12 | 通过 | 串行工作队列、解码前后版本检查和提交前请求失效检测存在。 |
| CMP13 | 通过 | 合成手势跨栏仍由起始栏处理，交换后旧输入失效，新序列可接管。 |
| CMP14 | 通过 | 联动的 100% 应用于两列，关闭后只有活动 B 回到适合视口。 |
| CMP15 | 通过 | 移除 B 后交换禁用，请求取消并拒绝迟到结果。 |
| CMP16 | 通过 | 9000 × 5000 JPEG 经受限路径显示有标记的 SDR 预览，仍用源尺寸计算适合倍率。 |

## 回溯与未验证项

基线的两条新增静态契约失败，验证了测试能识别缺失的对比路径。第一次完整回归发现，旧缩放源代码契约检查单图菜单直达原视口入口。生产代码保留这条调用，并为对比增加活动视口分支，原有静态与动态回归随后均通过。

已测的是本机 Cocoa、候选提交、原生几何和已有 HDR 样本。macOS 15／26 实机、多屏及双 EDR 的最终亮度、真实触控板惯性、VoiceOver 播报、显示器可见帧 P95 和进程／GPU 峰值未实测。512 MiB 是准入估算阈值。候选需有可确定尺寸，编码文件上限 64 MiB。超预算普通 JPEG 可尝试受限 SDR 预览，缺少受限解码能力的文件保留当前画面并报告原因。

## 复现命令

```bash
cmake --build build-thumbnail-release --target Fovelle fovelle_tests -j 8
ctest --test-dir build-thumbnail-release --output-on-failure
ctest --test-dir build-thumbnail-release -V -R '^FovelleComparison' --repeat until-fail:3
```

---

# 文件操作、缓存、URL 和异步预查测试完成报告

验证基线为 `6c26ba4`。最终本机环境为 Apple Silicon、macOS 27.0.1、Qt 6.12.0、Ghostscript 10.08.0 和 Cocoa，使用 Debug、默认 CTest 选择并启用更新安装测试。项目的格式检查使用固定的 clang-format 23.1.3。本机 Homebrew QtSvg 的最低系统版本是 27.0，构建保留对应链接警告。

## 基线复现

四项新源码契约在基线均失败。动态基线确认重命名替换、两层旧缓存、读取中替换、两种 URL 格式误判及两个前台提交时序问题。合法 EPS 基线已加载出矢量图，测试第一次把关闭窗口误作对象销毁而过早检查租约。修正后，清理断言在窗口对象析构、文件句柄关闭之后执行。 [基线静态](../build-about-update/test-results/file-io/baseline-static.log) · [基线缓存](../build-about-update/test-results/file-io/baseline-cache.log) · [基线窗口](../build-about-update/test-results/file-io/baseline-window.log)

## 原子验收

| 编号 | 代码用例 | 核验结果 |
| --- | --- | --- |
| IO01 | `testRenameKeepsConfirmedIdentity:replacement` | 通过。替换图留在原路径，未产生新名，应用显示拒绝提示。 |
| IO02 | `testRenameKeepsConfirmedIdentity:unchanged` | 通过。新路径保存原像素，窗口打开新文件。 |
| IO03 | `test_IO03_rename_checks_original_directory_entry` | 通过。读取目录项身份，改名前验证，成功之后才发出新路径。 |
| IO04 | `testCacheDetectsSameMetadataReplacement:bitmap` | 通过。普通请求交付新版本和蓝色像素。 |
| IO05 | `testCacheRetriesReplacementDuringRead` | 通过。门闩内替换触发第二次读取，只交付一次且为新图。 |
| IO06 | `testCacheDetectsSameMetadataReplacement:eps-reload` | 通过。强制重载返回新的矢量和蓝色像素。 |
| IO07 | `test_IO07_caches_compare_strong_worker_versions` | 通过。验证两层版本、工作线程复验和结果发布前的重试分支。 |
| IO08a | `testDownloadUsesFinalImageFormat:redirect-to-png` | 通过。302 后按最终 PNG 路径交付并打开，源字节保留。 |
| IO08b | `testDownloadUsesFinalImageFormat:png-at-eps-url` | 通过。识别 PNG 内容并修正强制 EPS 的后缀。 |
| IO08c | `testDownloadUsesFinalImageFormat:genuine-eps` | 通过。EPS 文件名、原始字节、矢量渲染和租约清理均符合预期。 |
| IO09 | `test_IO09_redirect_and_file_publication_are_ordered` | 通过。验证最终响应地址和暂存文件的关闭、改名及发布顺序。 |
| IO10 | `testOpenAndNavigationYieldForFileProbe:superseded-open` | 通过。两个前台席位被占用期间界面事件继续，解除阻塞后只交付最后一次打开。 |
| IO11 | `testOpenAndNavigationYieldForFileProbe:missing-neighbor` | 通过。阻塞期间界面可处理事件，恢复后跳过已删除的邻居并打开下一张。 |
| IO12 | `testAsyncDirectoryOpen` | 通过。从目录入口打开排序后的第一张有效图。 |
| IO13 | `test_IO13_metadata_is_worker_owned` | 通过。文件分类、导航候选、缓存复验、物理目录根和标题元数据的获取符合线程约定。 |

[静态结果](../build-about-update/test-results/file-io/final-static.log) · [主图用例 XML](../build-about-update/test-results/fast/ImageLoaderTests.xml) · [窗口用例 XML](../build-about-update/test-results/fast/WindowBehaviorTests.xml)

## 最终回归

| 检查 | 结果 |
| --- | --- |
| 新增验收 | 11 条动态场景、4 项源码契约均通过，零失败、零跳过。 |
| 默认 CTest | 9/9 通过，109.59 秒，含 Sparkle 安装与缩略图矩阵。 |
| 补充回归 | 16 条动态场景通过，含缓存保留与 EPS 缓存复用、8 个首尾导航和别名缩放场景，以及原始下载内容、APNG、清理和超时。零失败、零跳过。 |
| 构建与格式 | 应用及测试目标构建成功。固定版本格式检查、四套翻译目录解析和 `git diff --check` 均通过。 |

[默认 CTest](../build-about-update/test-results/file-io/final-ctest.log) · [补充缓存](../build-about-update/test-results/file-io/final-extra-cache.log) · [补充导航](../build-about-update/test-results/file-io/final-extra-navigation.log) · [补充下载](../build-about-update/test-results/file-io/final-extra-download.log) · [构建日志](../build-about-update/test-results/file-io/final-build.log)

磁盘验证使用可控工作池席位和实际本地文件。真实 SMB 或离线卷的阻塞时间和文件服务器元数据粒度尚未测量。本地 Debug 构建的结果对应上述系统和依赖组合。

---

# 缩略图六项修复测试完成报告

使用 Apple Silicon、macOS 27.0.1、Qt 6.12.0 和 Cocoa 的 Release 构建。动态测试以缩略图条尚未打开的邻居为观察对象。临时样本由测试销毁，真实图库样本通过临时目录引用并复核源文件版本。

| 验收 | 固化测试 | 核验内容 |
| --- | --- | --- |
| TH01a–TH01c | `testThumbnailLiveListing` 三行 | 新增、删除、向原本无图的递归子目录加入文件。 |
| TH02a–TH02b | `testThumbnailLiveReplacement` 两行 | 原地覆盖与原子替换均更换可见像素和版本。 |
| TH03 | `test_live_subscription_and_file_version` | 事件、重扫、取消旧订阅和读前读后版本核对贯通。 |
| TH04–TH05 | `testThumbnailOffscreenDecode`、`test_decode_uses_two_independent_bounded_slots_and_cancels_orphans` | 滚出 EPS 后终止模拟渲染进程，新可见 PNG 在限时内出现。 |
| TH06–TH08 | `testThumbnailClickWithBusySharedPool`、`testThumbnailValidationRetry`、`testThumbnailLateValidation`、`test_metadata_admission_and_timeout_cancellation` | 共享线程全满时仍能点击。校验接纳满载和实际读阻塞两种超时均可重试。迟到的旧结果无切图。 |
| TH09a–TH09b | `testThumbnailExpandedWebp`、`testThumbnailLargeTiff` 与 `testThumbnailLargeTiffRejected` | 4200 万像素 WebP、编码大小超旧阈值及像素超旧阈值的整数 16 位 TIFF 均得到预览。高位深输入超估算预算时显示占位。 |
| TH10 | `testThumbnailEmbeddedRaw`、`test_over_budget_raw_is_embedded_only` | 6800 万像素 DNG 使用已有的 128 × 64 预览，方向 6 后蓝左红右。超预算分支禁止触发传感器解码。 |
| TH11 | `testThumbnailPreviewStates` | 加载、读取失败、超预算的状态可区分。超缩略图预算的 SVG 能从占位格打开主图。 |
| TH12–TH13 | `testThumbnailLoopContinuity`、`testThumbnailLoopDeduplication` | 跨首尾滚动保持位移和主图，两图目录逆向滚动仍连续且无重复格。 |
| TH14a–TH14b | `testThumbnailIncrementalDrawing` 四行 | 分别核验 Qt 与原生绘制的分数滚动、受影响格回填、上传计数和成品像素。 |
| TH15 | `test_native_content_and_geometry_can_change_independently`、现有 Qt 和原生交接、HDR、切图过渡和全屏用例 | 栅格与布局分离。覆盖层保持裁剪、命中、动画和后端交接。 |

修复前的 Cocoa 探针复现了目录和像素过期、屏外 EPS 阻塞、校验超时无法立即重试和循环边缘跳变。新增五项源码检查在原版本均未通过。初次组合运行在淡出反转用例开始失去 Cocoa 窗口焦点，后续用例受影响。最终测试夹具显式激活测试窗口，保留原有的窗口活动、动画和结果断言。 [修复前探针](../build-thumbnail-release/test-results/thumbnail-repair/baseline-probes.log) · [修复前静态检查](../build-thumbnail-release/test-results/thumbnail-repair/baseline-static.log) · [中间焦点异常记录](../build-thumbnail-release/test-results/thumbnail-repair/extended-focus-interrupted.log)

## 最终结果

| 验证 | 结果 | 日志 |
| --- | --- | --- |
| 默认 CTest | 7/7 通过，耗时 70.34 秒。缩略图静态检查 14 项通过，动态代表矩阵 45 项通过。 | [默认回归](../build-thumbnail-release/test-results/thumbnail-repair/final-ctest.log) · [逐项日志](../build-thumbnail-release/test-results/thumbnail-repair/final-ctest-detail.log) |
| 完整 Cocoa 缩略图矩阵 | 89 项通过，耗时 43.21 秒。TH01a 至 TH15 全部通过，另覆盖原有交互与解码回归。 | [扩展矩阵](../build-thumbnail-release/test-results/thumbnail-repair/final-extended.log) |
| 本地真实图库 | 25 张图集样本通过。独立验收的 TIFF 和两张超大 PNG 全部通过。TIFF 输出 272 × 208，与独立参考亮度相关系数 0.998636。 | [真实图集](../build-thumbnail-release/test-results/thumbnail-repair/final-corpus.log) · [大文件样本](../build-thumbnail-release/test-results/thumbnail-repair/final-gallery.log) |

动态矩阵计数包含初始化和清理，均无失败或跳过。一像素滚动在两种路径都产生 0 次背景重栅、0 次单格重栅和 0 次原生上传。覆盖同一邻居时只重栅该格的等待和就绪两帧，Qt 背景重栅为 0 次，原生上传为 2 次。Qt 控件和 WindowServer 原生窗口取样均保留上下色带方向。

Release 应用及测试程序构建完成。CI 固定版 clang-format 与 `git diff --check` 均通过。本机 Homebrew QtSvg 构建目标高于项目声明的 macOS 15.0，链接仍有部署版本提示。运行验证覆盖 macOS 27.0.1 的本地目录。真实 SMB、云占位、跨出监控目录树的符号链接变更、VoiceOver、物理跨屏和 120 Hz 呈现均待实机验证。 [Release 构建](../build-thumbnail-release/test-results/thumbnail-repair/verified-build.log)

```sh
cmake --build build-thumbnail-release --target Fovelle fovelle_tests --parallel 4
ctest --test-dir build-thumbnail-release --output-on-failure
cmake -S . -B build-thumbnail-release -DFOVELLE_EXTENDED_TESTS=ON
ctest --test-dir build-thumbnail-release -R '^FovelleThumbnail' --output-on-failure
```

---

# SVG 拖动性能测试完成报告

2026-11-17 在 Apple M3 Pro、macOS 27.0.1、Qt 6.12.0 和 2× 显示器上验证 Release。使用修改前复制的同一工作区 bundle 与最终 bundle，交替进行三轮原生全屏 32 步拖动。每轮分别计算应用绘制 p50 和 p95，再各取三轮中位数。

| 验收 | 固化测试 | 结果 |
| --- | --- | --- |
| SV01 | `vector_performance_static.py` | 7 项通过，覆盖共享对齐、预算、SVG 视框裁剪、异步色彩转换和全视口重绘。 [静态日志](../build-thumbnail-release/test-results/svg-pan/final-static.log) |
| SV02 | `testSvgPanPixelGrid` | 无显式视框、偏移视框页边、偏移视框旋转三行通过。修复前前两行有密度误差，修复后整数像素平移重用瓦片，页外标记保持不可见。 |
| SV03 | `testSvgPanPartialTile` | 通过。修复前透明重用区显示洋红预览，修复后显示绿色背景，图形及裸露带分别保留白色和洋红。 |
| SV04 | `testVectorDragFrameBudgetForEPSAndSVG`、`testVectorPanRepaintsOnlyExposedStrip`、`testVectorPaintClearsStalePixelsBeforeTileReady` | 通过。使用指定 SVG 和 EPS，鼠标拖动首帧均覆盖整个视口，透明像素检查无残留，释放后恢复最小更新并完成细化。 [窗口日志](../build-thumbnail-release/test-results/svg-pan/final-drag.log) |
| SV05 | `vector_pan_native.py --repeat 3 --require-opaque-copy` | 通过。三轮均通过全屏终点、退出锚点和窗口几何检查。基线 132 次绘制均未对齐；候选 136 次绘制全部对齐并覆盖不透明瓦片。p50 从 6.25 ms 降至 3.22 ms（约 49%），p95 从 7.99 ms 降至 5.31 ms（约 34%）。 [原生对照日志](../build-thumbnail-release/test-results/svg-pan/final-native.log) |
| SV06 | `testSvgPanOpaqueTile` 和静态检查 | 1.0、0.5 不透明度两行均匹配独立合成参考，绘制后合成模式复原。原生日志确认实际样本使用不透明覆盖分支。 |

首次实现仅启用像素对齐，三轮对照虽全数走对齐路径，但 p50 为 5.92 → 6.05 ms，p95 为 7.46 → 7.57 ms。最终实现加入 worker Alpha 检查和省略已被完整覆盖的背景绘制，达到 SV05 的改善标准。记录来自应用绘制事件，显示器实际呈现帧率超出本次测量范围。 [首次实现对照](../build-thumbnail-release/test-results/svg-pan/green-native.log)

修复前的像素回归有 3 项失败。最终图元与颜色回归 28 项通过，窗口回归 6 项通过，两组均含初始化和清理。默认 CTest 7/7 通过，用时 56.92 秒。CI 固定版本 clang-format 和 `git diff --check` 通过。本机 QtSvg 链接仍产生 macOS 15.0 部署目标的版本警告。 [修复前 Qt 日志](../build-thumbnail-release/test-results/svg-pan/red-dynamic.log) · [最终 Qt 日志](../build-thumbnail-release/test-results/svg-pan/final-dynamic.log) · [默认 CTest 日志](../build-thumbnail-release/test-results/svg-pan/final-ctest.log)

## 复现

```sh
cmake --build build-thumbnail-release --target Fovelle fovelle_tests fovelle_native_drag_helper
ctest --test-dir build-thumbnail-release --output-on-failure

sample='/Volumes/CRYSTAL/仓库/Fovelle App/sdr_test/7.svg'
QT_QPA_PLATFORM=cocoa FOVELLE_TEST_SUITE=ImageLoaderTests \
  build-thumbnail-release/tests/fovelle_tests \
  testSvgPanPixelGrid testSvgPanPartialTile testSvgPanOpaqueTile
QT_QPA_PLATFORM=cocoa FOVELLE_TEST_SUITE=GraphicsViewTests FOVELLE_SVG_SAMPLE="$sample" \
  build-thumbnail-release/tests/fovelle_tests testVectorDragFrameBudgetForEPSAndSVG
python3 tests/vector_pan_native.py \
  --helper "$PWD/build-thumbnail-release/tests/fovelle_native_drag_helper" \
  --app "$PWD/build-thumbnail-release/Fovelle.app" \
  --baseline-app "$PWD/build-thumbnail-release/test-results/svg-pan/Baseline.app" \
  --image "$sample" --repeat 3 --require-opaque-copy
```

---

# EPS 拖动性能测试完成报告

2026-11-17 在 Apple M3 Pro、macOS 27.0.1、Qt 6.12.0 上验证 Release。原生对照使用相同的 2× 显示器、同一份 `sdr_test/6.eps`、同一套系统输入和相同应用日志开关。

| 验收 | 固化测试 | 结果 |
| --- | --- | --- |
| EP01 | `vector_performance_static.py` | 6 项通过。修复前的静态用例缺少 PDF 对齐契约。 [静态日志](../build-thumbnail-release/test-results/eps-pan/final-static.log) |
| EP02 | `testEpsPanPixelGrid` | 内部、页面边缘、旋转三行通过。修复前前两行因栅格密度误差失败。 |
| EP03 | `testEpsPanPartialTile` | 通过。旧帧处于同一透明区域时，修复前显示洋红预览，修复后显示正确的绿色背景；裸露带继续使用预览。 |
| EP04 | `testEpsPanPaintBudget` | 指定 EPS 的热缓存、跨界 CPU p95 分别为 3.02 ms、3.07 ms，栅格参考为 1.78 ms，验收门槛为 8.33 ms。 |
| EP05 | `testVectorDragFrameBudgetForEPSAndSVG`、`testVectorPanRepaintsOnlyExposedStrip`、`testVectorPaintClearsStalePixelsBeforeTileReady` | 全部通过。EPS/SVG 首帧覆盖率均为 100%，合成检查各有 0 个残留像素，释放后恢复最小更新且细化完成。 [Qt 拖动日志](../build-thumbnail-release/test-results/eps-pan/final-drag.log) |
| EP06 | `vector_pan_native.py --baseline-app …` | 通过。两版均收到 32 步系统拖动输入并通过全屏几何断言。对齐采样帧数从 0/32 增至 34/37。应用绘制耗时中位数从 10.71 ms 降到 5.27 ms，p95 从 25.40 ms 降到 10.97 ms。多个绘制帧可来自同一步鼠标输入。 [配对日志](../build-thumbnail-release/test-results/eps-pan/final-native.log) |
| EP07 | `fovelle_native_drag_helper` 加 `3.jpeg` | 通过。接近底部、退出锚点、恢复窗口几何均正确。 [JPEG 日志](../build-thumbnail-release/test-results/eps-pan/final-native-jpeg.log) |

指定样本的图像加载和矢量相关测试共 18 项通过，Qt 拖动组共 5 项通过，合计含两组初始化和清理。默认 CTest 7/7 通过，用时 55.81 秒。CI 固定版本 clang-format 和 `git diff --check` 通过。 [修复前动态日志](../build-thumbnail-release/test-results/eps-pan/red-dynamic.log) · [最终图像测试日志](../build-thumbnail-release/test-results/eps-pan/final-dynamic.log) · [默认 CTest 日志](../build-thumbnail-release/test-results/eps-pan/final-ctest.log)

指定样本在旧版的两个像素测试中也失败。旧断言直接比较带透明度的 PDF 渲染和已与视口背景合成的图元；现将独立参考转为 sRGB 并与同一背景合成，同时保留原像素容差和裁剪检查。 [旧版像素日志](../build-thumbnail-release/test-results/eps-pan/baseline-existing-pixels.log)

离屏 QImage 微基准中，修复前热缓存、跨界 CPU p95 分别为 0.84 ms、1.30 ms；修复后离屏耗时增加，两组仍在验收预算内。原生窗口耗时按应用绘制日志计算，显示器实际呈现帧率超出本次测量范围。构建时 QtSvg 产生本机系统版本高于 macOS 15.0 部署目标的既有链接警告。

## 复现

```sh
cmake --build build-thumbnail-release --target Fovelle fovelle_tests fovelle_native_drag_helper
ctest --test-dir build-thumbnail-release --output-on-failure

sample='/Volumes/CRYSTAL/仓库/Fovelle App/sdr_test/6.eps'
FOVELLE_TEST_SUITE=ImageLoaderTests FOVELLE_EPS_SAMPLE="$sample" QT_QPA_PLATFORM=cocoa \
  build-thumbnail-release/tests/fovelle_tests \
  testEpsPanPixelGrid testEpsPanPartialTile testEpsPanPaintBudget

python3 tests/vector_pan_native.py \
  --helper "$PWD/build-thumbnail-release/tests/fovelle_native_drag_helper" \
  --app "$PWD/build-thumbnail-release/Fovelle.app" \
  --baseline-app "$PWD/build-install-release/Fovelle.app" \
  --image "$sample"
```

---

# 大 TIFF 缩略图测试完成报告

2026-11-14 在 Apple Silicon、macOS 27.0.1、Qt 6.12.0 和 Cocoa 上构建并验证 Release。测试使用应用的真实导航条、后台解码和缓存，从独立的起始图观察邻居槽。

| 验收 | 固化测试 | 结果 |
| --- | --- | --- |
| TT01 | `FovelleThumbnailStatic` | 通过。验证大小、签名、类型、位深和像素分流顺序，以及后台解码和版本复验。 |
| TT02 | `testThumbnailLargeTiff` 三个超限数据行 | 通过。编码大小、像素数、两项同时超限分别得到 sRGB 缩略图；顺时针旋转的灰阶条纹方向正确。 |
| TT03 | `testThumbnailLargeTiffRejected` 六个数据行 | 通过。分别覆盖 512 MiB、1 亿像素、32768 单边、16 位样本、JPEG 扩展名伪装和损坏 TIFF 目录。正常邻居继续显示。 |
| TT04 | `testThumbnailReportedSample:jaguar-tiff` | 通过。原图缩略图为 272 × 208，和独立 sips 参考的亮度相关系数为 0.998636。槽位尺寸、sRGB、主图和源文件版本均满足要求。 |
| TT05 | `testThumbnailGalleryLargePng` 两个数据行 | 通过。编码最大（1,385,269,031 字节）的画作与像素最多（729,669,102 像素）的画作均显示预览。 |
| TT06 | `testThumbnailLargeTiff:ordinary` | 通过。普通 RGB TIFF 色阶与槽位尺寸正确。 |
| TT07 | `testThumbnailCorpus` | 独立 Cocoa 进程中 25 张图集样本全部通过。 [图集日志](../build-thumbnail-release/test-results/large-tiff/corpus.log) |
| TT08 | `FovelleThumbnailDynamic`、完整 Cocoa 缩略图矩阵 | 通过。完整矩阵为 67 个数据行或独立用例，加上初始化和清理，共 69 项通过。 [完整矩阵日志](../build-thumbnail-release/test-results/large-tiff/extended-thumbnail.log) |

修复前，对原始画作和三个超旧预算的合成样本均复现空缩略图。修复后均通过。全目录读取头部并核对尺寸与大小，排除了 AppleDouble 伴生文件和 `.DS_Store`，共识别 153 个图像文件。43 张 PNG 超过 256 MiB，仍在现有流式 PNG 准入范围内。像素级核对覆盖上述两张 PNG，其他 PNG 完成头部和预算检查。 [修复前结果](../build-thumbnail-release/test-results/large-tiff/baseline-final-fixtures.log) · [修复后结果](../build-thumbnail-release/test-results/large-tiff/acceptance.log)

默认 CTest 7/7 通过，耗时 57.00 秒，内部快速门禁 45 个阶段通过。独立的 TIFF 和同目录 PNG 验收共 13 个数据行、15 项（含初始化和清理）通过。CI 固定版本的 clang-format 检查和 `git diff --check` 通过。 [默认 CTest 日志](../build-thumbnail-release/test-results/large-tiff/default-ctest.log)

将新用例与旧图集放在同一 Cocoa 进程的一次组合运行中，`sdr_test/9.png` 等待预览发布超时，`hdr_test/1.JPG` 的导航条未显示。独立图集复跑中两者均通过，另一次组合运行中这两个数据行也通过。异常未稳定复现，未定位成因。 [异常组合运行日志](../build-thumbnail-release/test-results/large-tiff/combined-initial.log) · [较早组合运行日志](../build-thumbnail-release/test-results/large-tiff/combined-earlier.log)

本机 QtSvg 二进制的部署版本高于项目的 macOS 15.0 链接目标，构建产生版本警告。本次运行验证覆盖 macOS 27.0.1。大 TIFF 的 ImageIO 内部内存随文件而异，独立探针测得当前样本的峰值 RSS 约 474 MiB。应用保留串行缩略图解码。修复交付到工作区的 Release 构建 `build-thumbnail-release/Fovelle.app`，本机已安装的副本未替换。

## 复现

```sh
cmake --build build-thumbnail-release --target Fovelle fovelle_tests
ctest --test-dir build-thumbnail-release --output-on-failure
FOVELLE_TEST_SUITE=WindowBehaviorTests QT_QPA_PLATFORM=cocoa \
FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1 \
FOVELLE_REPORTED_THUMBNAIL_TIFF='/Volumes/CRYSTAL/画作/GALLERY/141 Jaguar Attacking a Horse - Henri Rousseau 1910.tif' \
FOVELLE_THUMBNAIL_GALLERY='/Volumes/CRYSTAL/画作/GALLERY' \
  build-thumbnail-release/tests/fovelle_tests \
    testThumbnailReportedSample:jaguar-tiff testThumbnailGalleryLargePng
FOVELLE_TEST_SUITE=WindowBehaviorTests QT_QPA_PLATFORM=cocoa \
FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1 \
FOVELLE_THUMBNAIL_CORPUS='/Volumes/CRYSTAL/仓库/Fovelle App' \
  build-thumbnail-release/tests/fovelle_tests testThumbnailCorpus
```

---

# 默认完整测试套件提速完成报告

2026-11-14 在 Apple Silicon、macOS 27.0.1 和 Qt 6.12.0 上使用已构建的 Release 测试程序验证。完整默认 CTest 从 122.74 秒降至 52.23 秒，7/7 目标通过。内部默认门禁执行 45 个阶段，其中包含十个 Qt 套件、真实 HDR 样本和独立色彩回归。编译在计时前完成。 [默认 CTest 日志](../build-thumbnail-release/test-results/full-fast-default.log)

| 编号 | 固化测试 | 结果 |
| --- | --- | --- |
| FT01 | `test_long_regressions_stay_available_in_extended_gate`、`review_fixes_static.py`、CTest 注册检查 | 通过。默认 7 个目标，扩展配置 83 个目标，两种配置均保留原执行超时策略 |
| FT02 | 完整默认 CTest，带原始 JPEG | 7/7 通过，墙钟时间 52.64 秒。 [原图 CTest 日志](../build-thumbnail-release/test-results/full-fast-original.log) |
| FT03 | `FovelleEPSRendererTimeout` | 通过，30.15 秒。应用报告真实生产超时，渲染进程已回收。 [扩展 EPS 日志](../build-thumbnail-release/test-results/full-fast-extended-eps.log) |

启动菜单测试合并到默认进程后，曾把最大化几何写入下一用例。补上测试设置恢复后，两条导航按钮绘制路径均通过。缩略图代表用例由独立 Cocoa 进程执行，保留了原有的焦点断言。生命周期慢启动和平台延迟、完整缩略图矩阵及真实 EPS 超时由扩展配置提供。CI 单独启用的 Sparkle 安装门禁沿用原配置。

```sh
FOVELLE_FIT_REGRESSION_JPEG="$HOME/Downloads/Snipaste_2026-11-14_15-57-50.jpg" \
  /usr/bin/time -p ctest --test-dir build-thumbnail-release --output-on-failure
```

---

# 默认适合窗口的双滚动条测试完成报告

2026-11-14 在 Apple Silicon、macOS 27.0.1、Qt 6.12.0 和 Cocoa 上验证。Debug 与 Release 均构建了应用和 Qt Test。本机 QtSvg 的最低部署版本高于项目的 macOS 15.0 链接目标，构建产生警告，以下测试在当前系统完成。

## 本机精简验收

| 输入 | CTest 目标 | 本机实测耗时 |
| --- | --- | --- |
| 用户原图副本 | 3/3 通过 | 1.47 秒 |
| 同尺寸临时 JPEG | 3/3 通过 | 1.42 秒 |

耗时为已构建的 Release 测试程序从 CTest 启动到退出的墙钟时间。两种输入各运行两个临界尺寸，共用一次 100% 切换、调整尺寸及旋转检查，并各运行一次分数 DPR 重采样。项目完整回归仍可通过默认 CTest 命令运行。 [原图日志](../build-thumbnail-release/test-results/default-fit-quick-original.log) · [临时 JPEG 日志](../build-thumbnail-release/test-results/default-fit-quick-generated.log)

## 修复前后对照

原图与同尺寸的临时 JPEG 均复现。可用视口为 642 × 365 DIP 时，计入 32 DIP 标题栏后，旧场景高 397.583 DIP，超出 397 DIP，最终横向滚动范围为 [0, 17]，纵向为 [-32, -14]。可用视口为 642 × 366 DIP 时，旧场景宽 642.732 DIP，横向范围为 [0, 18]，纵向为 [-32, -15]。修复后，原图在两个尺寸下的两轴范围均为 [0, 0]。 [修复前日志](../build-about-update/test-results/default-fit/baseline-jpeg.log) · [修复后日志](../build-about-update/test-results/default-fit/fixed.log)

| 编号 | 固化测试 | 结果 |
| --- | --- | --- |
| FW01 | `test_fit_uses_one_calculation` | 通过。适配和切换共用浮点目标计算 |
| FW02 | `test_fit_leaves_scrollbar_policies_to_qt` | 通过。默认策略为 AsNeeded |
| FW03 | `testDefaultFitScrollBars:height-overflow` | 通过。横条隐藏且范围为空 |
| FW04 | `testDefaultFitScrollBars:width-overflow` | 通过。纵条隐藏且范围为空 |
| FW05 | `testDefaultFitScrollBars` | 通过。两种边界几何均满足浮点尺寸约束 |
| FW06 | `testDefaultFitScrollBars` | 通过。100% 时两条滚动条可见且均可滚动 |
| FW07 | `testDefaultFitScrollBars` | 通过。返回后即时及稳定时的比例一致，两轴范围为空 |
| FW08 | `testDefaultFitScrollBars` | 通过。调整窗口和旋转后无滚动范围 |
| FW09 | `testDefaultFitScrollBarsAfterRefinement` | 通过。DPR 2.6 下实际替换背板，按原倍率换算的宽度为 643.077 DIP，修复后场景不超过 643 DIP，两轴范围为空 |
| FW10 | `testDefaultFitScrollBars:height-overflow`、`:width-overflow`（原图副本） | 通过。使用原图验证默认打开、100% 切换、调整窗口及旋转 |

精简后每次运行 2 项静态检查、2 个 JPEG 数据行和 1 个重采样场景。既有缩放、滚动范围、小图 1:1 和导航回归中，Qt Test 汇总为 24 项通过（含初始化和清理）。CI 锁定的 clang-format 23.1.3 和 `git diff --check` 通过。 [既有回归日志](../build-about-update/test-results/default-fit/related-graphics.log)

精简前，Release 配置默认注册的 10 个 CTest 目标全部通过，耗时 122.74 秒，包含原图用例、重采样、快速门禁、生命周期和缩略图回归。修复通过工作区构建交付。 [Release CTest 日志](../build-about-update/test-results/default-fit/release-ctest.log)

## 复现命令

```sh
cmake --build build-thumbnail-release --target fovelle_tests
FOVELLE_FIT_REGRESSION_JPEG=/Users/inostarlin/Downloads/Snipaste_2026-11-14_15-57-50.jpg \
  ctest --test-dir build-thumbnail-release -L '^default-fit$' --output-on-failure
```

---

# 缩略图键盘跨可见边缘导航测试完成报告

2026-11-14 在 Apple Silicon、macOS 27.0.1、Qt 6.12.0 和 Cocoa 上验证。应用和 Qt Test 的 Release 构建均成功。构建时，本机 Homebrew 的 QtSvg 触发了部署目标版本差异的链接警告，测试在当前系统完成。

## 修复前后对照

修复前，TK01 缺少独立的键盘移动入口，静态检查失败。Cocoa 的左右回归都在第一次跨边缘时失败。起始浏览位置为 8，左右目标分别为 5 和 11，实际浏览位置均停在 8。目录首尾和滚轮组合的 5 个回归数据行在基线上已通过。 [基线日志](../build-thumbnail-release/test-results/thumbnail-keyboard/baseline.log)

| 编号 | 固化测试 | 修复后结果 |
| --- | --- | --- |
| TK01 | `test_keyboard_movement_and_versioned_activation_are_separate` | 通过。方向键调用焦点移动，确认保留版本化打开入口 |
| TK02 | `testThumbnailKeyboardScroll:left` | 通过。左侧屏外目标可见并居中 |
| TK03 | `testThumbnailKeyboardScroll:right` | 通过。右侧屏外目标可见并居中 |
| TK04 | `testThumbnailKeyboardScroll:right` | 通过。目标已可见的每一步均保持原浏览位置 |
| TK05 | `testThumbnailKeyboardScroll:left` 和 `:right` | 通过。两方向各 7 步均保持原主图，且未启动导航加载 |
| TK06 | `testThumbnailKeyboardBounds:first-closed` | 通过。首项外侧按键保持位置，确认打开索引 0 |
| TK07 | `testThumbnailKeyboardBounds:last-closed` | 通过。末项外侧按键保持位置，确认打开索引 16 |
| TK08 | `testThumbnailKeyboardBounds:first-wraps` | 通过。首项左移到可见的末项，确认打开索引 16 |
| TK09 | `testThumbnailKeyboardBounds:last-wraps` | 通过。末项右移到可见的首项，确认打开索引 0 |
| TK10 | `testThumbnailKeyboardAfterWheel` | 通过。滚轮移到索引 6 后，右移并确认打开索引 7 |
| TK11 | `testThumbnailKeyboardScroll:left` 和 `:right` | 通过。跨边缘后继续移动并确认，分别打开索引 1 和 15 |

新增的 7 个动态数据行全部通过。默认 CTest 共 7 个目标全部通过，耗时 120.57 秒。缩略图静态目标通过 8 项，Cocoa 动态目标共 59 项通过（含初始化和清理），零失败、零跳过。CI 锁定的 clang-format 23.1.3 检查和 `git diff --check` 均通过。 [修复后日志](../build-thumbnail-release/test-results/thumbnail-keyboard/fixed.log) · [CTest 汇总](../build-thumbnail-release/test-results/thumbnail-keyboard/ctest.log)

## 复现命令

```sh
cmake --build build-thumbnail-release --target Fovelle fovelle_tests --parallel 5
ctest --test-dir build-thumbnail-release --output-on-failure
QT_QPA_PLATFORM=cocoa FOVELLE_TEST_SUITE=WindowBehaviorTests FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1 \
  build-thumbnail-release/tests/fovelle_tests \
  testThumbnailKeyboardScroll testThumbnailKeyboardBounds testThumbnailKeyboardAfterWheel -v1
```

---

# GitHub Actions 格式检查修复测试完成报告

首轮验证日期为 2026-11-12。失败运行 `43248926333` 的环境校验通过，锁定版本为 clang-format 23.1.3。格式检查的 38 条诊断可在本机复现。 [原始失败运行](https://github.com/inostarlin-passion/Fovelle/actions/runs/43248926333)

| 编号 | 执行入口 | 结果 |
| --- | --- | --- |
| C01 | `.github/scripts/check_format.py` | 通过。用 clang-format 23.1.3 执行全量检查，修复前退出码 1，修复后退出码 0 |
| C02 | `tests/ci_runner_policy_tests.py` | 通过。13 条政策测试全部通过 |
| C03 | CMake 构建及 `FovelleThumbnail` CTest | 通过。应用和测试目标构建成功，缩略图静态和动态作业均通过。本机以 CI 测试档运行全部 9 个 CTest 目标，也均通过 |
| C04 | `Build Fovelle` 手动触发 | 部分验证。GitHub 格式作业通过。截至 2026-11-12 23:44（北京时间），macOS 构建仍排队，API 显示未分配 runner |

本机与验证提交的源码、测试及工作流一致。托管构建和打包结果仍待 GitHub runner 执行。Clang 原始词法标记对比确认五个修复文件的标记内容与顺序一致。验证提交为 `59989bbf5f843b74d946d71c0888544c398565f8`，验证分支为 `codex/fix-thumbnail-ci`。 [验证运行](https://github.com/inostarlin-passion/Fovelle/actions/runs/43249624290)

## 复现命令

```sh
# 当前 PATH 中的 clang-format 应为 23.1.3，Python 环境应已安装 PyYAML
clang-format --version
python .github/scripts/check_format.py
python tests/ci_runner_policy_tests.py
cmake --build build-about-update --target Fovelle fovelle_tests -j 8
ctest --test-dir build-about-update -R 'FovelleThumbnail' --output-on-failure
FOVELLE_TEST_PROFILE=ci ctest --test-dir build-about-update --output-on-failure
gh run view 43249624290 --json headSha,status,conclusion,jobs
```

---

# 长截图与 RAW 缩略图方向测试完成报告

测试日期为 2026-11-12。环境为 Apple Silicon、macOS 27.0.1、Qt 6.12.0 和 Cocoa。应用与 Qt Test 目标构建成功。

| 编号 | 固化测试 | 结果 |
| --- | --- | --- |
| P01 | `testThumbnailLongPng` | 通过，7200 万像素 PNG 的上下色块、纵横比和尺寸均正确 |
| P02 | `testThumbnailRawOrientation:exif6` | 通过，缩略图与主图同向 |
| P03 | `testThumbnailRawOrientation:exif8` | 通过，缩略图与主图同向 |
| P04 | `testThumbnailReportedSample:fireshot-png` | 通过，原截图有实际像素、色调变化和正确比例 |
| P05 | `testThumbnailReportedSample:sony-arw` | 通过，原始 ARW 缩略图为竖向，像素结构与主图同向 |
| P06 | `testThumbnailReportedSample:nikon-nef` | 通过，原始 NEF 缩略图为横向，像素结构与主图同向 |
| P07 | `test_large_png_exception_is_format_and_subsample_bounded` | 通过，扩容路径具有 PNG 类型、8 倍子采样、位深和像素上限约束 |
| P08 | `test_raw_thumbnail_uses_oriented_decode_graph` | 通过，草稿和普通模式均取已配置方向的 RAW 解码图 |

生产代码改动前，P01 因没有预览失败，P04 因没有预览失败，P05/P06 因缩略图纵横比与主图方向相反而失败。P02/P03 在改动前也通过，作为已有方向行为的回归。P07/P08 在改动前失败。动态用例见 [thumbnail_acceptance.inc](../tests/thumbnail_acceptance.inc)，静态用例见 [thumbnail_static.py](../tests/thumbnail_static.py)。

## 回归结果

P01–P08 全部通过。缩略图套件的 6 条静态测试和 42 条动态用例通过，42 条动态用例在强制 2× 缩放下再次通过。三个原样本在默认缩放及强制 2× 下均通过，无跳过。现有快速回归与 4 组生命周期回归共 5 组全部通过。

## 复现命令

```sh
cmake --build build-about-update --target Fovelle fovelle_tests -j 8
ctest --test-dir build-about-update -R 'FovelleThumbnail' --output-on-failure
QT_SCALE_FACTOR=2 ctest --test-dir build-about-update -R '^FovelleThumbnailDynamic$' --output-on-failure
ctest --test-dir build-about-update -R 'Fovelle(FastTests|LifecycleFix)' --output-on-failure
QT_QPA_PLATFORM=cocoa FOVELLE_TEST_SUITE=WindowBehaviorTests FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1 \
  FOVELLE_REPORTED_THUMBNAIL_PNG='/Users/inostarlin/Downloads/FireShot Capture 001 - 油车配置选择建议 - [chatgpt.com].png' \
  FOVELLE_REPORTED_THUMBNAIL_ARW='/Users/inostarlin/Downloads/DSC07019.ARW' \
  FOVELLE_REPORTED_THUMBNAIL_NEF='/Volumes/CRYSTAL/仓库/Fovelle App/hdr_test/4.nef' \
  build-about-update/tests/fovelle_tests testThumbnailReportedSample -v1
```

## 验证边界

原样本测试在缩略图条中读取临时副本，使用原始文件字节。三个原文件未写入，私有样本不进入仓库。普通 CTest 使用可分发的 PNG 和 DNG 测试数据。RAW 若无法获得定向解码图会显示占位。Homebrew QtSvg 仍报告 macOS 部署目标差异，本轮运行验证使用 macOS 27.0.1。

---

# 缩略图切换过渡与横向浏览测试完成报告

测试日期为 2026-11-12。环境为 Apple Silicon、macOS 27.0.1、Qt 6.12.0 和 Cocoa。应用与测试目标均已成功构建。

| 编号 | 固化测试 | 结果 |
| --- | --- | --- |
| S01 | `testThumbnailTransition` | 通过，提交后出现中间透明度，过渡期间禁用命中，完成后居中 |
| S02 | `testThumbnailWheelBrowse` | 通过，离散轮滚动一格，主图、缩放和滚动位置保持一致 |
| S03 | `testThumbnailScrollMomentum` | 通过，半格像素位移正确，停顿并移出面板后仍由条接收更新和惯性 |
| S04 | `testThumbnailWheelOutside` | 通过，面板外保留原有主图导航 |
| S05 | `testThumbnailScrollBounds` | 通过，首末端限制正确，继续滚动不切图 |
| S06 | `testThumbnailClickAfterScroll` | 通过，点击从屏外滚入的格打开正确路径 |
| S07 | `testThumbnailNativeBrowse` | 通过，原生横移和左滑只改变浏览位置 |
| S08 | `testThumbnailReopenRecenters` | 通过，收起并重新呼出后以当前图居中 |
| S09 | `test_browsing_and_native_transition_wiring` | 通过，滚动路径不触发打开，原生逐帧修改透明度 |
| S10 | `testThumbnailTransitionResize` | 通过，窗口变窄、槽位减少时，切图过渡继续 |
| S11 | `testThumbnailTransitionRetarget` | 通过，连续提交后续接过渡，最后一张居中 |

实现前 S09 因滚动入口和原生新旧层尚未接入而失败。生产实现完成后，默认缩放下的 4 条静态测试和 39 条动态用例全部通过，强制 2× 下 39 条动态用例也全部通过，无跳过。测试代码见 [静态接线](../tests/thumbnail_static.py) 与 [Cocoa 动态用例](../tests/thumbnail_acceptance.inc)。

## 回归结果

S01–S11 全部通过。现有快速回归与 4 组生命周期回归共 5 组全部通过。

## 复现命令

```sh
cmake --build build-about-update --target Fovelle fovelle_tests -j 8
ctest --test-dir build-about-update -R 'FovelleThumbnail' --output-on-failure
QT_SCALE_FACTOR=2 ctest --test-dir build-about-update -R '^FovelleThumbnailDynamic$' --output-on-failure
ctest --test-dir build-about-update -R 'Fovelle(FastTests|LifecycleFix)' --output-on-failure
```

## 验证边界

滚轮和手势使用 Qt 合成事件投递给实际 Cocoa 窗口。物理触控板和不同系统手势配置未进行人工操作验证。强制 2× 属于软件缩放。Homebrew QtSvg 在本机构建中仍产生部署目标版本提示。

---

# 缩略图内容与尺寸修复测试完成报告

测试环境为 Apple Silicon、macOS 27.0.1、Qt 6.12.0、Cocoa 和本机 Ghostscript。测试日期为 2026-11-12。

## 原子验收

| 编号 | 固化测试 | 结果 |
| --- | --- | --- |
| R01 | `testThumbnailCenter` | 通过，标准格 144×104 pt，首末项均居中 |
| R02 | `testThumbnailCompact` | 通过，紧凑格 112×80 pt，392/488 pt 断点符合设计 |
| R03 | `testThumbnailContent:jpeg` | 通过，2400 万像素 JPEG 邻图显示绿色实像 |
| R04 | `testThumbnailContent:png` | 通过，500 万像素 PNG 邻图显示红色实像 |
| R05 | `testThumbnailContent:raw` | 通过，仓库 DNG 样本显示非透明实像 |
| R06 | `testThumbnailContent:eps` | 通过，EPS 缩略图保留黑白图案 |
| R07 | `testThumbnailContent:svg` | 通过，6000×4000 的逻辑画布显示蓝色实像 |
| R08 | `testThumbnailContent:ppm` | 通过，PPM 显示绿色实像 |
| R09 | `testThumbnailContent:corrupt` | 通过，损坏 PNG 保留占位槽 |
| R10 | `test_native_preview_has_independent_admission` | 通过，原生优先、独立预算和回退顺序的静态合同满足 |

所有有效内容用例都断言了输出像素尺寸上限。测试源见 [动态验收](../tests/thumbnail_acceptance.inc) 和 [静态验收](../tests/thumbnail_static.py)。R10 在生产代码变更前因原生和 Qt 回退尚未分离而失败。

## 构建与回归

应用和测试目标构建成功。R01–R10 全部通过。缩略图套件共执行 3 条静态测试和 29 条动态用例，均通过。29 条动态用例在 `QT_SCALE_FACTOR=2` 下再次通过，未跳过用例。现有快速回归和 4 组生命周期回归全部通过。

## 复现命令

```sh
cmake --build build-about-update --target Fovelle fovelle_tests -j 8
ctest --test-dir build-about-update -R 'FovelleThumbnail' --output-on-failure
QT_SCALE_FACTOR=2 ctest --test-dir build-about-update -R '^FovelleThumbnailDynamic$' --output-on-failure
ctest --test-dir build-about-update -R 'Fovelle(FastTests|LifecycleFix)' --output-on-failure
```

## 验证边界

有效格式的测试覆盖上表样本。其他文件仍受系统解码器、文件访问权限和预览预算约束。2× 用例使用 Qt 强制缩放，未测量实际跨屏或不同刷新率下的性能。构建使用的 Homebrew QtSvg 仍有部署目标版本提示。

---

# 视口底部缩略图条测试完成报告

测试日期为 2026-11-12。环境为 Apple Silicon、macOS 27.0.1、Qt 6.12.0 和 Cocoa。使用 CMake 构建了应用和 Qt Test 目标。

## 缩略图验收结果

24 条通过，0 条失败，0 条跳过。包含 2 条静态测试与 22 条动态测试。动态测试在默认缩放与 `QT_SCALE_FACTOR=2` 下均通过。第二轮的强制缩放产生了 Qt 窗口定位警告，Qt 改用主屏继续执行。

| 编号 | 测试代码 | 结果 |
| --- | --- | --- |
| T01 | `testThumbnailCenter` | 通过 |
| T02 | `testThumbnailCompact` | 通过 |
| T03 | `testThumbnailLoop` | 通过 |
| T04 | `testThumbnailHover` | 通过 |
| T05 | `testThumbnailHide` | 通过 |
| T06 | `testThumbnailClick` | 通过 |
| T07 | `testThumbnailInvalidPress` | 通过 |
| T08 | `testThumbnailVersion` | 通过 |
| T09 | `testThumbnailKeyboard` | 通过 |
| T10 | `testThumbnailPreview` | 通过 |
| T11 | `test_build_and_native_overlay` | 通过 |
| T12 | `test_background_budget_and_versioned_foreground` | 通过 |
| T13 | `testThumbnailSingle` | 通过 |
| T14 | `testThumbnailPreference` | 通过 |
| T15 | `testThumbnailBackendHandoff` | 通过 |
| T16 | `testThumbnailSupersededValidation` | 通过 |
| T17 | `testThumbnailVersionChangesDuringRead` | 通过 |
| T18 | `testThumbnailPreferenceDoesNotRescan` | 通过 |
| T19 | `testThumbnailFadeReversal` | 通过 |
| T20 | `testThumbnailFullscreenTransition` | 通过 |
| T21 | `testThumbnailVersionedCacheReuse` | 通过 |
| T22 | `testThumbnailFocusRefreshesDirtyListing` | 通过 |
| T23 | `testThumbnailNativeHDR` | 通过 |
| T24 | `testThumbnailDragOwnership` | 通过 |

静态用例见 [thumbnail_static.py](../tests/thumbnail_static.py)，动态用例见 [thumbnail_acceptance.inc](../tests/thumbnail_acceptance.inc)。T23 使用仓库内的 gain-map JPEG，覆盖原生 HDR 合成。T15 覆盖原生 SDR 与 Qt 绘制移交。

## 回归结果

现有 `FovelleFastTests` 和 4 组 `FovelleLifecycleFix` CTest 全部通过。快速回归包括目录扫描代次、导航、缩放保留、加载器取消、原生菜单、可移植 HDR 和源文件生命周期用例。未运行需要更新安装包的 Sparkle 安装测试。

## 复现命令

```sh
cmake --build build-about-update --target Fovelle fovelle_tests -j 8
ctest --test-dir build-about-update -R 'FovelleThumbnail' --output-on-failure
QT_SCALE_FACTOR=2 ctest --test-dir build-about-update -R '^FovelleThumbnailDynamic$' --output-on-failure
ctest --test-dir build-about-update -R 'Fovelle(FastTests|LifecycleFix)' --output-on-failure
```

在实现前，接线静态测试按预期失败。动态验证中，几何测试最初在主图的延后适配完成前取基线，随后改为在窗口激活和视口稳定后驱动悬停。缓存用例显式保留目标在原有预读需求列表中，使其满足已缓存的前置条件。

## 验证边界

- 本轮对缩放使用单一物理显示器和 Qt 强制缩放。实际跨屏、VoiceOver 实机操作、真实 SMB 与云占位环境，以及 100／10,000 张目录和 60／120 Hz 下的 P95 性能目标仍需实测。
- 预览无法在预算内生成时显示格式占位，部分 RAW 和 EPS 会走此路径。原生层按面板图像更新内容，淡入淡出仅更新透明度。
- 本机构建使用的 Homebrew QtSvg 以 macOS 27.0 构建，链接器提示部署目标为 15.0。当前环境通过构建和运行，macOS 15 的运行结果需要在相应系统上验证。

---

# 图片导航边界缩放测试完成报告

## 原子验收结果

| 标准 | 用例 | 修复后结果 |
|---|---|---|
| A01 首张请求上一张保留缩放 | S01、D01 | 通过。非循环边界在候选查找前返回。原文件名和不同大小写路径两行均保留 175%。 |
| A02 末张请求下一张保留缩放 | S01、D02 | 通过。原文件名和不同大小写路径两行均保留 175%。 |
| A03 单图目录请求上一张保留缩放 | S01、S02、D03 | 通过。关闭循环和开启循环两行均保留 175%。静态检查确认同索引保护要求当前路径非空。 |
| A04 单图目录请求下一张保留缩放 | S01、S02、D04 | 通过。关闭循环和开启循环两行均保留 175%。 |
| A05 非循环边界发送对应方向的提示信号 | D01–D04 | 通过。六行非循环请求均发送一次正确方向的提示信号，两行单图循环请求均为零次。 |
| A06 非循环边界发送幻灯片停止信号 | D01–D04 | 通过。六行非循环请求均发送一次停止信号，两行单图循环请求均为零次。 |
| A07 切换到不同文件时应用重置缩放设置 | D05 | 通过。普通下一张和循环上一张均成功打开第二张并恢复适合窗口。 |
| A08 切换到不同文件时应用保留缩放设置 | D06 | 通过。普通上一张和循环下一张均成功打开第一张并保留手动缩放 175%。 |

D01–D04 的全部八行也验证了当前文件路径、手动缩放模式和视图变换保持一致，文件和缩放变更信号均为零次。

## 修复前后对比

- 修复前，S01 和 S02 均失败。动态测试的 12 行中有四行失败，分别是 `first-previous-alias`、`last-next-alias`、`single-loop-previous-alias` 和 `single-loop-next-alias`。四行都在请求后从 175% 重置到约 66.7%。其余八行通过。
- 修复后，静态脚本 7 项通过，新增动态测试 12 行通过，零跳过。现有边界提示测试也通过，覆盖方向、本地化、显示时序和循环切换。

## 回归与验证范围

- 本机使用 macOS 27.0.1 arm64、macOS SDK 27.0、Qt 6.12.0 和 CMake 4.4.5。沿用 `build-about-update` 的本地配置，包含便携 HDR、About 更新和更新安装测试。
- 应用及测试目标构建成功。链接器提示本机 QtSvg 使用了比项目部署目标 macOS 15.0 更新的系统版本。本次运行结果适用于上述本机环境。
- CTest 7/7 通过，总用时 123.29 秒。其中默认快速门禁 45/45 阶段通过，快速门禁的 QtTest XML 确认执行了新增的全部 12 行。
- 仓库 C++ 格式检查、修改区间的 `.inc` 格式检查和 `git diff --check` 均通过。

## 复现命令

```bash
cmake --build build-about-update --parallel 4
python3 tests/navigation_boundary_hint_static.py
export QT_QPA_PLATFORM=cocoa FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1
FOVELLE_TEST_SUITE=GraphicsViewTests ./build-about-update/tests/fovelle_tests \
  testBoundaryNavigationKeepsZoom testSuccessfulNavigationAppliesZoomPreference
FOVELLE_TEST_SUITE=WindowBehaviorTests ./build-about-update/tests/fovelle_tests \
  testNavigationBoundaryHintFeedbackAndAppearance
FOVELLE_TEST_PROFILE=ci ctest --test-dir build-about-update --output-on-failure
```

定向结果保存在 `build-about-update/test-results/navigation-boundary-zoom/`，其中 `baseline.xml` 和 `fixed.xml` 分别记录修复前后的动态结果，`boundary-hint.xml` 记录提示回归。完整日志位于 `build-about-update/Testing/Temporary/LastTest.log`，快速门禁摘要位于 `build-about-update/test-results/fast/summary.json`。

---

# WebP 与超大 PNG 缩略图测试完成报告

本机验证日期为 2026-11-13（北京时间）。环境为 Apple Silicon、macOS 27.0.1、Qt 6.12.0，使用 Cocoa 平台插件。测试从普通 PNG 打开缩略图条，检查邻居槽位中后台提交的真实像素。

## 原子验收

| 编号 | 执行入口 | 结果 |
| --- | --- | --- |
| TW01 | `FovelleThumbnailStatic` | 6 项静态检查通过，包含预算、文件身份、队列和构建接线 |
| TW02 | `testThumbnailLargeWebp` | VP8L 与 VP8X 两行通过，验证位置、透明度、颜色、比例和输出范围 |
| TW03 | `testThumbnailStreamingPng` | RGB8 与带 EXIF 6、Display P3 声明的 Adam7 RGBA16 两行通过 |
| TW04 | `testThumbnailStreamingPngRejected` | 文件、面积、单边和截断四行通过，确认占位及正常邻居仍可显示 |
| TW05 | `testThumbnailCorpus` | 25 张实际图片全部通过，包括 10 张 SDR、5 张 HDR、4 张混合目录图片和 6 张截图样本 |
| TW06 | `FovelleThumbnailStatic`、`FovelleThumbnailDynamic` | 两个 CTest 目标均通过。动态 QtTest 记录 52 项通过，含初始化、清理及 8 个新增数据行 |

修复前的 Cocoa 回归复现 6 个失败，覆盖三张实际问题图片、透明 VP8L，以及两种超大 PNG。测试用独立 ImageIO 参考图的 8 × 8 亮度结构和尺寸比例验证三张实际问题图。实际槽位图像为 `5.webp` 288 × 165、`9.png` 152 × 208、`macOS 2.webp` 208 × 208。样本版本戳在各测试前后相同。

## 解码与构建验证

- 对 `9.png`，独立逐行解码探针在最长边 288 像素时输出 211 × 288，耗时 8.47 秒，峰值 RSS 为 28,884,992 字节。直接强制 ImageIO 以 8 倍子采样生成预览的独立探针峰值 RSS 为 1,424,228,352 字节。计时包含本机文件读取，结果受缓存和磁盘影响。该测量针对解码器进程，整套 Cocoa 测试的内存还包含应用渲染、预读和其他样本。
- Debug 与 Release 的应用和测试目标均构建成功，qmake 构建完成。CMake 应用包含 libpng 与 libwebp 许可文件，两项依赖静态链接。两套静态库均生成 arm64 和 x86_64 切片，通过双架构链接探针。
- 项目格式检查、变更 C++ 源码的 clang-tidy 和 `git diff --check` 均通过。Homebrew 的 QtSvg 在链接时提示其最低系统版本为 macOS 27.0。本机运行验收使用 macOS 27.0.1。
- 使用含 PyYAML 与 Pillow 的项目虚拟环境重跑 Release 默认 CTest，7 个目标全部通过，包含快速套件、生命周期检查和缩略图验收。本次环境未启用历史扩展矩阵或更新安装测试。
- 专用 PNG 解码上限为 2 GiB、10 亿像素和 65,536 单边像素。超过上限、损坏或专用路径无法转换的颜色声明保留占位。逐行解码仍须读取完整压缩数据。

## 复现命令

```sh
cmake --build build-thumbnail-release --target Fovelle fovelle_tests --parallel 8
ctest --test-dir build-thumbnail-release -R '^FovelleThumbnail' --output-on-failure

FOVELLE_THUMBNAIL_CORPUS='/Volumes/CRYSTAL/仓库/Fovelle App' \
QT_QPA_PLATFORM=cocoa FOVELLE_TEST_SUITE=WindowBehaviorTests \
FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1 \
build-thumbnail-release/tests/fovelle_tests testThumbnailCorpus
```

---

# GitHub Actions 的 libwebp 头文件测试完成报告

验证日期为 2026-11-13（北京时间）。运行 `43430398089` 在 macOS Build 步骤报告 `webp/decode.h` 缺失。保留 runner 的编译和检查设置，修复点为 vendored `webpdecoder` 的 CMake 构建接口。 [原始失败作业](https://github.com/inostarlin-passion/Fovelle/actions/runs/43430398089/job/131902344346)

| 编号 | 执行入口 | 验收证据 |
| --- | --- | --- |
| CIW01 | `FovelleThumbnailStatic` | 修复前两目标解析到 Homebrew 的头文件，两条断言均失败。修复后两目标均解析到 vendored `src/webp/decode.h`，静态套件通过 |
| CIW02 | `tests/thumbnail_webp_compile_test.py`、Release 构建、CTest | 修复前移除 Homebrew 回退后复现 `file not found`。修复后探针成功编译应用和测试目标的 Cocoa 对象。Release 构建和 CI 测试档 7/7 个 CTest 目标通过，含 VP8L、VP8X 两个用例和完整缩略图套件的 52 项记录 |

锁定版本 clang-format 23.1.3 的格式检查、13 项 CI 配置测试及 `git diff --check` 均通过。本机 clang-tidy 23.1.3 显式指定与 Qt 本地依赖一致的 Command Line Tools SDK 后，通过两条 Cocoa 编译命令的检查。

验证分支为 `codex/fix-webp-ci-headers`，远端运行对应代码提交 `71c3a1c`。首轮格式检查通过，macOS 作业因托管 runner 容量不足被取消。重试后，Build、Test、Qt 应用包校验、解包校验及产物上传均通过，工作流最终结论为 success。 [GitHub Actions 验证运行](https://github.com/inostarlin-passion/Fovelle/actions/runs/43434733863)

```sh
python3 tests/thumbnail_webp_compile_test.py build-thumbnail-release
ctest --test-dir build-thumbnail-release -R '^FovelleThumbnail' --output-on-failure
FOVELLE_TEST_PROFILE=ci ctest --test-dir build-thumbnail-release --output-on-failure
```

## 2026-11-29 双图间距、参考图稳定性与 CI

### 验收结果

| 编号 | 结果与证据 |
| --- | --- |
| CMP-01 | 通过。Fit Both 所在的命令排在宽窗及折行窄窗中，相邻三个空隙均为 8 个逻辑点。原实现测得 12 点。 |
| CMP-02 | 通过。Replace 与 Remove 在宽窗及折行窄窗中均相距 8 个逻辑点。原实现测得 4 点。 |
| CMP-03 | 通过。常规窗口和最小高度窗口中，适应窗口的参考图在候选图等待解码、提交及布局稳定后保持相同的位置、视口、缩放、变换和滚动位置。原实现显示加载提示时，常规窗口中的参考视口缩短了 20 点。 |
| CMP-04 | 通过。手动缩放到 175% 并改变水平和垂直滚动位置后，首次加载第二张图没有触发参考视口移动、缩放或滚动信号。 |
| CMP-05 | 通过。截断的候选图产生错误提示并保留此前的候选图。随后重新加载有效图成功，两个阶段均未改变参考图。 |
| CMP-06 | 通过。键盘将分隔线向参考侧移动后，参考视口变窄，适应窗口的缩放比例下降。 |
| CI-01 | 通过。`clang-format 23.1.3` 的全仓门禁退出 0。原运行与本地基线都报告相同的 11 个违规文件。逐文件比较确认其中 9 个文件只包含固定格式化器产生的改动。 |
| CI-02 | 通过。13 项 CI 配置契约和 11 项预读与工作流检查通过。默认、回归、扩展配置分别检查了 10、30、103 个 CTest 注册项，三个配置均包含完整的双图动态回归。 |
| CI-03 | 通过。清除外部动态库路径，并确认构建产物尚未内置 Qt 后，`FovelleConversion` 共运行 38 项，35 项通过。另有 3 项依赖额外的 ExFAT 挂载点，本机没有配置该挂载点。 |
| CI-04 | 通过。Cocoa 测试键入 ` 0004 ` 后切换焦点，观察到一次编辑完成信号、文本 `4` 和转换按钮恢复可用。 |
| CI-05 | 通过。下载失败及主动取消都各自创建并移除临时目录。失败回调同时移除了共享根下的独立目录，测试自有根的清理断言仍成立。 |

### 证据与环境

- GitHub Actions 运行 `46176017354` 在格式阶段失败，后续 macOS 作业跳过。打包前 Qt 加载失败、尺寸编辑测试和下载清理测试的失败证据来自本地回归执行。 [GitHub 失败作业](https://github.com/inostarlin-passion/Fovelle/actions/runs/46176017354/job/141074734529)
- 本机为 ARM64 macOS 27.0.1，使用 Qt 6.11.2、CMake 4.4.2 和 LLVM 23.1.3。使用本机 Xcode/SDK 27.2、Python 3.14.10 及最低部署目标 macOS 15。GitHub 主通道的具体 Xcode 和 Python 版本不同。
- 本地 Release 构建启用 C++ 与 Objective-C++ 的 clang-tidy、CI 回归、更新安装及真实 HDR 验收。已在临时副本上验证 Qt 部署、应用包依赖、临时签名和 ZIP 解压后的依赖完整性。
- 最终构建的完整 CTest 首轮通过 28/30，全部双图目标和本次修复的测试断言均通过。快速套件的原生导航按钮用例发生一次窗口激活超时，缩略图套件发生滚轮显示和原地替换预览等待失败。串行复跑通过两个失败目标，快速套件的 46 个阶段全部通过。合计 30 个 CTest 目标均有通过记录，完整首轮的两项失败保留为间歇性记录。 [完整运行日志](/tmp/fovelle-compare-release-verified.log) [失败目标复跑日志](/tmp/fovelle-compare-release-rerun.log)
- 修改保留在当前工作区。包含这些修改的 GitHub Actions 运行尚未生成，本地结果不能确认远端作业状态。

## 2026-11-29 General 页纵向滚动条

### 修复前复现

Qt 6.11.2 Cocoa 在已有 984 点可用高度的显示器上，仍在首次显示时给 General 分配了 587 点视口。内容高度为 623 点，因此产生 36 点滚动范围。排队布局完成后视口增至 623 点，滚动范围归零。原代码上的新增 QtTest 还观察到直接打开时垂直栏可见，从其他分类返回 General 时触发一次垂直栏显示事件。真正溢出的控制用例在原代码上通过。 [布局探针](/tmp/fovelle-general-probe.log) [修复前用例](/tmp/fovelle-general-baseline.log)

### 原子验收

| 编号 | 结果 | 执行证据 |
| --- | --- | --- |
| GEN-01 | 通过 | 预先准备与直接显示两种路径分别连续构造两次对话框。首次可观察状态已无滚动范围，队列布局后没有垂直栏显示事件，两次打开视口尺寸一致。 |
| GEN-02 | 通过 | 从原生 Shortcuts 和 Mouse & Trackpad 分别返回 General。窗口过渡及稳定过程的显示事件数为零，最终纵向范围为零。 |
| GEN-03 | 通过 | 在真实 Cocoa 对话框中加入超过工作区的测试内容。垂直栏可见，范围为正，滚到底时末尾标记完整位于视口内，水平范围为零。 |
| GEN-04 | 通过 | 移除额外的高内容并触发布局重算。同一窗口的垂直栏隐藏，纵向位置、横向范围和纵向范围均为零。 |

### 构建与回归

- ARM64 macOS 27.0.1、Qt 6.11.2、Xcode/SDK 27.2 的 Release 应用和测试目标构建成功。C++ 与 Objective-C++ 使用 clang-tidy 23.1.3，固定版本 clang-format 检查和 `git diff --check` 通过。
- 本地默认配置 **12/12** 个 CTest 目标通过。回归配置选取的 **7/7** 个目标通过，覆盖设置外观、快捷键、数据模型及五种语言。General 动态目标单独连续 **5/5** 次通过。 [默认测试](/tmp/fovelle-general-final-local.log) [相关回归](/tmp/fovelle-general-final-related.log) [重复测试](/tmp/fovelle-general-final-repeat.log)
- 主窗口打开设置的居中、原生父子窗口关系和分类切换焦点三个既有用例通过。静态及动态 General 目标在默认、回归、扩展三种 CTest 清单中均已核对。 [打开路径回归](/tmp/fovelle-general-final-presentation.log)
- 小空间由测试表单增加临时内容复现，物理屏幕工作区保持 984 点。本次验证覆盖本地 Cocoa，实际外接屏幕组合和 GitHub 托管环境的执行结果未知。

## 2026-11-29 General 首屏完整显示

### 基线与复核

上一版在主窗口居中打开时首帧为 500 × 653 点，稳定后为 500 × 689 点。顶部和底部打开时，首帧外框越过工作区。常规布局只差 5 点即可填满工作区的用例仍有 15 点滚动范围，常规布局超出工作区 36 点的用例有 56 点滚动范围。刷新隐藏布局后的试验把首帧恢复为 500 × 689 点，证明预测尺寸可以与显示后尺寸一致。 [基线失败日志](/tmp/fovelle-general-first-baseline.log) [隐藏布局探针](/tmp/fovelle-general-fit-invalidate-probe.log)

| 编号 | 结果与证据 |
| --- | --- |
| FIRST-01 | 通过。从主窗口实际打开，首帧与稳定后的外框均为 500 × 689 点。底部开关在视口内，纵向范围为零。 |
| FIRST-02 | 通过。以工作区顶部、底部的主窗口为锚，首帧与稳定后外框都完整位于工作区。实际外框顶部分别为 34 和 329 点，末尾设置首屏可见。 |
| FIRST-03 | 通过。常规布局所需外框比工作区低 5 点时，保留常规分组间距，末尾标记完整可见，纵向范围为零。 |
| FIRST-04 | 通过。常规布局超出工作区 36 点时，首屏改用紧凑分组间距，末尾标记完整可见，纵向范围为零。默认查看器开关的尺寸和字体与常规布局一致。 |
| FIRST-05 | 通过。额外内容超过紧凑布局容量时可滚到底部。移除额外内容后恢复常规间距，滚动位置和范围归零。 |
| FIRST-06 | 通过。两条静态用例验证初始滚动条策略、常规与紧凑的试算顺序、刷新隐藏布局，以及打开前按工作区放置。 |
| FIRST-07 | 通过。从 Shortcuts 或 Mouse & Trackpad 切回 General 的同一事件返回时，General 已获得完整视口，初始和稳定后的纵向范围均为零。 |

### 执行结果

- 本地 Cocoa Release 构建和固定版本的 clang-format、clang-tidy 检查通过。默认配置通过 **12/12** 个目标，相关回归通过 **7/7** 个目标，General 专项连续 **5/5** 次通过。既有居中、原生窗口关系和切换焦点三个用例通过。 [默认测试](/tmp/fovelle-general-first-final-local.log) [相关回归](/tmp/fovelle-general-first-final-related.log) [重复测试](/tmp/fovelle-general-first-final-repeat.log) [窗口回归](/tmp/fovelle-general-first-final-presentation.log)
- 另用 `QT_SCALE_FACTOR=1.5` 缩小同一屏幕的逻辑工作区。居中、顶部和底部打开时首帧均为 500 × 614 点，底部设置首屏可见，纵向范围为零。直接显示、准备后显示和分类返回用例也通过。实际外接显示器组合未测试。 [缩放验证](/tmp/fovelle-general-first-scaled.log)

## 2026-11-29 General 固定布局与滚动边界

修复前，超出工作区时 General 会把分组间距缩到 8 点。常规布局高出工作区 1 点和 36 点的用例都会触发此行为。本次将滚动判定建立在原布局的尺寸上。 [基线日志](/tmp/fovelle-general-fixed-baseline.log)

| 编号 | 验收结果 |
| --- | --- |
| FIXED-01 | 通过。Qt Designer 表单与原文件一致。三个静态用例核对原间距、显示前定位与按需滚动判定。 |
| FIXED-02 | 通过。比工作区低 1 点和恰好等高时，首帧完整显示，纵向滚动范围为零。 |
| FIXED-03 | 通过。常规外框超高 1 点和 36 点时可以纵向滚动。分组间距、标题间距、窗口边距、开关字号及尺寸保持原值，滚到底可见末尾。 |
| FIXED-04 | 通过。大幅溢出时也保留原间距。移除临时内容后滚动范围和位置均归零。 |
| FIXED-05 | 通过。居中、靠顶部和靠底部打开的首帧都在工作区内，从其他分类切回 General 时视口立即完整。 |

本地 Cocoa Release 构建和固定版本 clang-format、clang-tidy 检查通过。默认测试 **12/12**、设置相关回归 **7/7** 通过，General 专项连续 **5/5** 次通过。高度边界使用真实 Cocoa 窗口和校准测试内容复现，实际外接显示器组合未实测。 [默认测试](/tmp/fovelle-general-fixed-local.log) [设置回归](/tmp/fovelle-general-fixed-related.log) [重复测试](/tmp/fovelle-general-fixed-repeat.log)

## 2026-11-29 切入 General 的过渡

修复前，原生工具栏切入 General 后动画仍处于 Stopped，新增动态用例与入口静态检查均复现失败。修复后，General 与其他分类共用窗口尺寸动画。 [修复前日志](/tmp/fovelle-general-transition-baseline.log)

| 编号 | 验收结果 |
| --- | --- |
| ANIM-01 | 通过。分类切换共用动画入口，首次布局仍直接提交尺寸，系统减少动态效果判断仍生效。 |
| ANIM-02 | 通过。Shortcuts 和 Mouse & Trackpad 切入 General 时，动画均进入 Running，时长为 180 ms。两条路径的真实半程窗口高度均介于起点与终点之间，各收到一次完成信号。 |
| ANIM-03 | 通过。完整表单过渡中没有滚动条显示事件，结束后视口尺寸与直接打开一致。切回超高表单仍能滚到底，移除超高内容后纵向范围归零并保留原布局。 |

本地 ARM64 Cocoa Release 构建与格式检查通过。默认测试 **12/12**、设置相关回归 **7/7** 通过，General 动态专项连续 **5/5** 次通过。本机系统减少动态效果处于关闭状态，该偏好开启的分支通过源码核对。 [半程验证](/tmp/fovelle-general-transition-midpoint.log) [默认测试](/tmp/fovelle-general-transition-final-local.log) [设置回归](/tmp/fovelle-general-transition-final-related.log) [重复测试](/tmp/fovelle-general-transition-final-repeat.log)

## 2026-11-29 General 溢出滚动条与 macOS CI

修复前，General 的溢出用例已得到正滚动范围，但 Qt 报告滚动条采用临时样式（实际值 `1`，预期 `0`）。新的静态作用域检查也失败。修复后，同一台使用系统覆盖式滚动条的 macOS 机器通过下列检查。 [修复前动态测试](/tmp/fovelle-general-bar-red-dynamic.log)

| 编号 | 验收结果 |
| --- | --- |
| BAR-01 | 通过。General 的纵向栏独占样式代理，非临时样式提示之外的设置交由基础样式处理。 |
| BAR-02 | 通过。首次打开和从 Mouse 切回时均有正滚动范围。切回后空闲 1 秒，原生绘制的滑块与轨道像素可区分，表单末尾可达。 |
| BAR-03 | 通过。表单放得下时首开和切回均未显示纵向栏。移除超高内容后纵向范围、滚动位置和水平范围归零。 |
| MACCI-01 | 通过。新文件的首次显示与首次绘制均通过颜色、名称和尺寸检查。损坏文件显示占位图且禁止提交。 |
| MACCI-02 | 通过。工作区里的居中场景、边界约束、无所有者场景和手动定位均通过。 |
| MACCI-03 | 通过。便携 JPEG、DNG、JPEG 三次导航均产生独立的挂起帧，旧帧在接替前保留，新帧按原有阈值呈现。 |
| MACCI-04 | 通过。本机允许动画，测试按实测尺寸差和系统偏好核验即时状态，验证 180 ms 配置及 Mouse 页关闭重开。 |

本地 ARM64 Cocoa Release 构建通过，使用 Qt 6.11.2 及 LLVM 23.1.3 格式与静态分析工具。六组针对性 CTest 全部通过。 [构建日志](/tmp/fovelle-general-bar-build.log) · [专项测试](/tmp/fovelle-general-bar-targeted.log)

本地以 `FOVELLE_TEST_PROFILE=ci` 完整执行 **32/32** 组 CTest，通过格式、CI 配置及预加载策略检查。用 `QT_SCALE_FACTOR=1.65` 缩小逻辑工作区后，转换面板放置及 Mouse 页重开再测通过。Qt 部署、应用包依赖验证、压缩及解包后的验证均通过。 [完整 CTest](/tmp/fovelle-general-bar-ci.log) · [缩放复测](/tmp/fovelle-general-bar-narrow.log) · [打包验证](/tmp/fovelle-general-bar-package.log)

GitHub Actions 最近一次运行对应修复前的 `4b3a9e0`，格式与构建通过，测试阶段复现同样四组失败。本地系统为 macOS 27.0.1，托管工作流使用 macOS 26。本次改动尚未在托管 runner 上执行。 [GitHub Actions 日志](https://github.com/inostarlin-passion/Fovelle/actions/runs/46224641906/job/141227002648)
