# Info 帧滑块恢复播放测试完成报告

## 结论

本次修复的验收项全部通过。拖动 Frame 滑块仍会暂停并显示所选帧。触发 Resume 后，首帧及后续帧的显示尺寸维持所选倍率，时间轴继续播放，滑块跟随帧号。三行新增回归用例在默认缩放环境下连续通过五轮，并在 `QT_SCALE_FACTOR=1.3` 下通过一轮，共 18 行通过。相邻的 14 项 CTest 中有 12 项通过，两项静态图缩放精化测试在修复前后均出现同一断言失败。

## 修复前后对照

| 回归用例 | 修复前的结果 | 修复后的结果 |
| --- | --- | --- |
| 高质量缩放，手动 50% | 恢复首帧为 16 × 16 设备像素，期望 8 × 8 | 通过，恢复首帧及下一帧都符合 8 × 8 的尺寸要求。 |
| 高质量缩放，适应窗口，上限 200% | 恢复首帧为 16 × 16 设备像素，期望 32 × 32 | 通过，恢复首帧及下一帧都符合 32 × 32 的尺寸要求。 |
| 双线性缩放，手动 50% | 通过 | 通过。 |

修复前的两个失败都发生在实际画面尺寸断言处。选帧、暂停、恢复、逻辑倍率、Info 倍率和缩放模式断言均已通过。修复后，同一份测试还验证了恢复后的两个连续帧号及其滑块位置。[修复前日志](animation-zoom-baseline.log) [修复后日志](animation-zoom-fixed.log)

## 相邻回归

| 结果 | CTest 用例 |
| --- | --- |
| 通过 | `FovelleGoToolsRegressions`、`FovelleFileInfoPresentation`、`FovelleFileInfoLocalizationAudit`、`FovelleInspectorStatic` |
| 通过 | `FovelleMovieResumeStatic`、`FovelleMovieResumeDynamic`、`FovelleHdrHeifDecoding`、`FovelleHdrHeifPlayback` |
| 通过 | `FovelleDefaultFitScrollBars`、`FovelleDefaultFitScrollBarsStatic`、`FovelleViewportInteraction`、`FovelleZoomInputAcceptance` |
| 修复前后均失败 | `FovelleZoomScrollbarExpensiveRefinement` 的静态图精化计时器活动状态断言，以及 `FovelleDefaultFitScrollBarsRefinement` 的静态图位图缓存键变化断言。两项都用修复前二进制按相同测试环境重新执行。 |

[主 CTest 日志](animation-zoom-ctest.log) [补充 CTest 日志](animation-zoom-fit-refinement.log) [计时器断言前后对照](animation-zoom-refinement-comparison.log) [缓存键断言基线日志](animation-zoom-fit-refinement-baseline.log)

## 环境与复跑方式

在 macOS 27.2.1 arm64、Qt 6.11.2、Cocoa 平台执行。Release 应用和 Qt Test 的 arm64/x86_64 通用目标均构建成功，动态测试在 arm64 运行。本次执行聚焦相关回归。首次使用旧构建目录时遇到 SDK 与 libc++ 头文件搜索顺序错误，随后复用显式指定 SDK 的官方 Qt 构建目录，在相同环境内完成修复前后对照。仓库 clang-format 检查和 `git diff --check` 均通过。[修复后构建日志](animation-zoom-build-fixed.log)

```bash
cmake -S . -B build-audit-clean -DFOVELLE_EXTENDED_TESTS=ON
cmake --build build-audit-clean --target Fovelle fovelle_tests -j 10
env QT_QPA_PLATFORM=cocoa FOVELLE_TEST_SUITE=WindowBehaviorTests \
  FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1 build-audit-clean/tests/fovelle_tests \
  testAnimationInfoSeekResumeKeepsZoom -v1
ctest --test-dir build-audit-clean --output-on-failure -R '^FovelleGoToolsRegressions$'
```
