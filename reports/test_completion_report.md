# 缩略图条与 File Info 测试完成报告

## 结论

A1 至 A3 均通过。缩略图条在指针离开保留区后完全隐藏，指针返回底边时能重新显示。File Info 的宽高均锁定在当前内容适配值，窗口仍随内容自动增减高度，超出部分可在内部滚动。

四个新增场景、14 项相关 CTest 均通过。选定的 CTest 没有跳过项。应用和测试程序均完成 arm64、x86_64 Release 构建。运行环境为 macOS 27.2.1 arm64、Qt 6.11.2、Cocoa。仓库 clang-format 检查和 `git diff --check` 均通过。

## 修复前后对照

| 验收 | 验证场景 | 修复前 | 修复后 |
| --- | --- | --- | --- |
| A1、A2 | 图片水平滚动条接收 `Enter` | 正确触发了悬停显示，离开后透明度停在 1。 | 透明度归零，旧缩略图无法命中，重新悬停后恢复。 |
| A1、A2 | 主 `QWidget` 接收 `Leave` | 正确触发了悬停显示，离开后透明度停在 1。 | 透明度归零，旧缩略图无法命中，重新悬停后恢复。 |
| A1、A2 | 主 `QWindow` 接收并向控件分发 `Leave` | 通过，对照用例。 | 通过。 |
| A3 | File Info 尺寸及内容变化 | 试图缩小时宽度仍为 540，高度从 459 缩至 379。 | 双轴放大和缩小请求均受限。AppKit 的最小和最大内容尺寸与窗口实际尺寸一致。长内容出现时窗口增高且纵向可滚动，清除之后恢复紧凑尺寸。 |

[修复前 QtTest 日志](thumbnail-info-baseline.log) [修复后 QtTest 日志](thumbnail-info-fixed.log)

## macOS 原生鼠标复核

使用 CoreGraphics 发出系统鼠标事件。修复前后都执行了三次直接越过窗口底边和三次经过水平滚动条后离开。两轮均观察到缩略图条先显示再完全隐藏，主窗口一直保持激活。间歇性残留在上述两个定向 Qt 事件用例中复现。

对 File Info 底边发出向下 70 点的拖拽。修复前内容尺寸从 540 × 522 点变为 540 × 592 点。修复后保持 540 × 522 点，原生尺寸上下限与该值一致。 [原生基线日志](thumbnail-info-native-baseline.log) [修复后原生复核日志](thumbnail-info-native-smoke.log)

## 相关回归

| 范围 | CTest |
| --- | --- |
| 缩略图、窗口及视口 | `FovelleThumbnailStatic`、`FovelleThumbnailDynamic`、`FovelleWindowInteractionAudit`、`FovelleViewportInteraction` |
| File Info 与 HDR 信息显示 | `FovelleFileInfoPresentation`、`FovelleFileInfoLocalizationAudit`、`FovelleInspectorStatic`、`FovelleHDRInfoOutputStatic`、`FovelleHDRInfoOutputDynamic`、`FovelleHDRInfoRestoreStatic`、`FovelleHDRInfoRestoreDynamic` |
| 响应性和动画控制 | `FovelleResponsiveUiStatic`、`FovelleResponsiveUi`、`FovelleGoToolsRegressions` |

[CTest 日志](thumbnail-info-ctest.log) [基线构建日志](thumbnail-info-build-baseline.log) [修复后构建日志](thumbnail-info-build-fixed.log)

```bash
cmake -S . -B build-audit-clean -DFOVELLE_EXTENDED_TESTS=ON
cmake --build build-audit-clean --target Fovelle fovelle_tests --parallel 8
ctest --test-dir build-audit-clean --output-on-failure -R '^Fovelle(Thumbnail(Static|Dynamic)|FileInfo(Presentation|LocalizationAudit)|InspectorStatic|GoToolsRegressions|HDRInfo(Output|Restore)(Static|Dynamic)|WindowInteractionAudit|ViewportInteraction|ResponsiveUi(Static)?)$'
```
