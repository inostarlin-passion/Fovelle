# 文件与动图帧缩略图条测试完成报告

2026 年 12 月 13 日。验收标准 A1 至 A6 均通过。最终生产代码执行了 18 项相关 CTest，合并全套运行与定向复跑的结果均通过。新增验收组覆盖 19 个参数化场景。独立缩略图架构测试的两个场景均通过。本轮相关测试没有跳过项。

## 验收结果

| 验收 | 实测结果 |
| --- | --- |
| A1 | 文件条和帧条的序号位于项目下方居中。空位无序号。实测增加第六个文件后首项从 `1/5` 更新至 `1/6`，滚到末项可见 `6/6`。 |
| A2 | GIF、APNG、WebP、HEIC 和旋转轨道 AVIF 测试文件均能显示不同帧的实际预览并选中末帧。HEIC 和 AVIF 验证了原生 HDR 叠层。View 的帧条悬停开关和聚焦入口可独立使用。英文动作和简体中文、繁体中文、日语、西班牙语目录均核对通过。 |
| A3 | 运行中的动图打开帧条后暂停并标记当前帧。渐隐反转期间仍处于暂停，完全隐藏后恢复推进。预先暂停或已结束的动图浏览后保持原状态。换文件能清除旧帧条。 |
| A4 | 鼠标和键盘都能选择别帧。已发布帧与条内标记一致，关闭后保持暂停。原缩放回归用例覆盖高质量手动缩放、高质量适应窗口和双线性手动缩放。 |
| A5 | 动图的 File Info 隐藏 `Frame` 控件并显示 `Frame Count`。静态 HEIC 多图文件继续通过 `Image` 浏览。相关窗口及 File Info 回归通过。 |
| A6 | 七个小视口场景覆盖键盘焦点、跨边拖拽、带阶段滚轮、原生平移、两类缺失结束通知及快速往返悬停。两条几何区相交时，共享坐标只命中可见条。显式切换后，旧序列的迟到事件未改变新条的浏览位置，也未触发文件或帧切换。 |

## 执行与复核

- 在生产改动前，新增测试确认 View 缺少帧条入口。另有用例在 Cocoa 窗口激活或悬停准备阶段提前超时，这些结果只用于改进测试准备条件。
- 完整回归涵盖缩略图动态行为、Info 本地化与布局、窗口交互、响应性、Go 菜单、动图恢复、HEIF 解码和原生呈现、HDR File Info 及色彩渲染。首次最终回归有一个 HDR 自然播放用例在轮询目标帧索引时超时。该用例改为收到目标帧发布信号时暂停，并在该用例内关闭悬停触发。更新后，HDR 用例定向连续通过三次，新增验收组也重新全部通过。
- 应用程序和 QtTest 程序均构建为 arm64、x86_64 通用 Release 二进制。运行验证使用 macOS 27.2.1 arm64、Qt 6.11.2 和 Cocoa。鼠标、滚轮和原生手势由 QtTest 投递，原生叠层用例读取实际渲染器状态。
- 四套语言目录均由 Qt 编译。另核对了翻译模板、占位符、`git diff --check` 和改动范围的 `clang-format`。

## 定向复跑命令

```sh
cmake --build build-audit-clean --target fovelle_tests Fovelle fovelle_architecture_thumbnail
ctest --test-dir build-audit-clean -R '^FovelleFrameThumbnails$' -V
ctest --test-dir build-audit-clean -R '^FovelleHdrHeifPlayback$' --repeat until-fail:3 -V
QT_QPA_PLATFORM=cocoa build-audit-clean/tests/fovelle_architecture_thumbnail -v1
```
