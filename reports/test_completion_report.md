# Fovelle 测试完成报告

测试日期 2026-12-12，基线提交 `50554a6`。主验证环境为 Apple M3 Pro、macOS 27.2.1、Xcode 和 macOS SDK 27.2、官方 Qt 6.11.2、CMake 4.4.2、Ninja 1.13.2 和 LLVM 23.1.3。性能对照的两个二进制均使用同一套 Homebrew Qt 6.12.0。

## 功能和交付结果

| 范围 | 结果 |
| --- | --- |
| CTest | 47 项均取得通过结果。完整执行中 44 项通过，三项失败。修正开发包测试的 Qt 加载环境及 HDR 序列测试的活动窗口和异步亮度断言后，补测的 6 项全部通过，涵盖全部先前失败项。Portable HDR 的全屏用例在完整执行中出现一次呈现代数未追平，原断言在补测中通过。 |
| 双图对比 | 滚动归属、取消、同步缩放标题合并，以及候选图加载、替换与分隔线回归通过。补跑换边、同步平移、手势归属、退出恢复、实际尺寸和窗格排版，QtTest 共 30 项通过。 |
| 平移与缩放 | 视口与原生缩放预算通过。EPS 和 SVG 首帧重绘覆盖率为 1，残影探针均为零。EPS 切换到 SVG 后，新图块完成精化。120 Hz 尺寸下的矢量重绘 CPU p99 为 0.31–0.60 ms。该 CPU 指标独立于屏幕采样帧率。 |
| 格式转换和架构 | 现有 CTest 转换覆盖、架构边界、独立转换组件和实际文件读写通过。64 KiB 多块管道请求与 8 MiB 文件输入成功转换，超限请求被拒绝，输出尺寸、像素和源文件字节检查通过。 |
| App 启动和退出 | Finder 延迟打开、分批窗口复用、无效事件、设置刷新保留退出策略均通过。官方 Qt 构建和 qmake 构建均验证两个 CLI 文件成功加载并正常退出。 |
| 编译和 CI | 完成 CMake Universal 构建、ARM64 clang-tidy 构建和本机 qmake 构建。删除 offscreen 插件后 Ninja 能恢复原字节。clang-format、actionlint、13 个 CI 策略测试及 47 项的 CTest 注册检查通过。 |
| Release | 本地 ad hoc Universal DMG 完成只读挂载、安装、签名检查和两种架构各 34 个 Mach-O 切片的验证。安装后的启动、PNG/SVG/EPS 解码、固定 Ghostscript 10.07.1 和六种转换格式共通过 11 项。实际下载的 v1.5.2 历史包通过代码签名、启动和 PNG 解码检查。发布脚本 10 项和公证票据重试策略 9 项通过。Sparkle 19 项通过，包含取消、损坏签名拒绝、安装和重新启动。通过非默认框架目录也取得同样结果。 |

## 性能对照

同一台 120 Hz 设备，对每个图像和版本交替执行三轮缩放和平移。表格记录三轮中位数。输入处理耗时取每轮 p95，帧速率取 ScreenCaptureKit 采样到的内容变化频率。

| 夹具 | 缩放输入 p95，ms | 平移输入 p95，ms | 缩放采样 FPS | 平移采样 FPS |
| --- | --- | --- | --- | --- |
| SVG | 0.079 → 0.069 | 0.037 → 0.032 | 118 → 119 | 119 → 119 |
| 7200 × 4800 SDR JPEG | 0.052 → 0.042 | 0.023 → 0.022 | 118 → 105 | 118 → 109 |
| HDR gain-map JPEG | 0.049 → 0.045 | 0.024 → 0.026 | 93 → 93 | 109 → 109 |

缩放输入处理在三类夹具中都更短。对比模式的一轮连续缩放会合并两个窗格的标题布局更新。SVG 和 HDR 的最终样本中位帧率接近基线，大幅 SDR JPEG 的最后三轮采样低于基线。此前一轮采样的 SDR 中位数变化方向相反，现有数据未验证稳定的屏幕帧率提升。

## 复现记录与验证边界

- 修复前重现了对比滚动结束后仍路由到原窗格、缩放标题每次同步更新、转换请求短读、单源 worker 帧超限、CLI 只加载一个窗口和设置刷新覆盖退出策略。基线主 CI 在 clang-format 阶段失败，构建未执行。[基线主 CI 日志](https://github.com/inostarlin-passion/Fovelle/actions/runs/48928489803)
- 本地证据包括 [完整 CTest 执行](../build-audit-tidy/test-results/audit/ctest-verified.log)、[六项补测](../build-audit-tidy/test-results/audit/ctest-followup.log)、[矢量绘制与 CPU 预算](../build-audit-tidy/test-results/audit/vector-final.log)、[性能原始采样](../build-thumbnail-release/test-results/audit/performance.json)、[DMG 两架构验证](../build-audit-package-final/installed-contract.json) 和 [已安装应用烟测](../build-audit-package-final/smoke/smoke.json)。
- Universal 包在 ARM64 上运行验证，x86_64 完成编译和 Mach-O 切片检查。正式 GitHub runner、Apple Developer ID 签名、公证和 macOS 15 实机安装属于发布环境验证，当前结果来自本机 SDK 27.2 和临时签名产物。

## 1.6.0 发布复验补充

原标签提交 `ed20eda` 的本机 47 项 CTest 全部通过。GitHub Release 首次运行在签名前由预加载与 HDR 测试挡住。独立的 `33dec0c` 恢复候选加入了活动窗口夹具、显示回调中断和亮度过渡内的可重复暂停。在相同 Qt 6.11.2 本机环境重新构建后，7 项重点验证及完整 47 项 CTest 均通过。完整执行用时 219.26 秒，包含实际便携 HDR 样本和更新安装测试。两组平移都保持同一请求编号，只呈现最后一组几何，随后停下显示链。中断组从备用显示链恢复。[首次 Release 证据](https://github.com/inostarlin-passion/Fovelle/actions/runs/48939630064/attempts/1)

独立图层恢复提交在本机通过完整 47 项测试，并通过 GitHub 主 CI。正式 Release 的 macOS 15 测试通过 46/47 项，独立 SDK 15 复验也记录了同一个平移用例的迟到呈现回报。该用例改为记录本次交互的实际提交数、最终呈现的请求编号和暂停后的渲染次数。持久表面用例继续检查三次几何更新，并用交互期间 GPU 提交数不变证明平移只走合成器。调整后的两组 HDR 套件在本机通过。[GitHub 主 CI](https://github.com/inostarlin-passion/Fovelle/actions/runs/48943335406) [macOS 15 Release 试跑](https://github.com/inostarlin-passion/Fovelle/actions/runs/48943335713)
