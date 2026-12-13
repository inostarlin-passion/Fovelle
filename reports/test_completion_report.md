# 缩略图、标题栏和网络图片测试完成报告

2026 年 12 月 13 日。A1 至 A5 均通过。最终选定的 20 项相关 CTest 全部通过，独立缩略图架构测试的两个场景通过。相关运行没有跳过项。

## 验收结果

| 验收 | 基线和最终观测 |
| --- | --- |
| A1 描边位置 | 基线中，顶部与底部的原生叠层都未通过预览区上下边缘的像素断言，两个 Qt 绘制对照用例通过。修复后，Qt 和原生叠层的四个组合均通过。普通选中框对齐预览区，键盘描边只出现在预览图块内，序号带边缘留空。 |
| A2 缩略图复用 | 基线顶部重新打开时，已解码帧的图像标识发生变化。底部在关闭、重开和滚回之后复用了原图像。修复后，顶部也保留同一标识，切换到紧凑尺寸取得不同预览，切回原尺寸命中原预览，换源取得新预览。原有目录文件版本失效测试通过。 |
| A3 标题栏 | 基线 Minimal 模式只显示文件名，Verbose 的序号在其他字段之前。最终在五图目录中验证首项和末项后缀，单张显示 `1/1`，其余模式也以当前目录序号结尾。自定义文本已有同一后缀时只出现一次。 |
| A4 HTTP 准入 | 相对跳转和合法终点成功。回环测试拦截了无效或缺失的 Location、非 HTTP(S) 地址、凭据、循环和第六次跳转。回环 TLS 的有效 HTTPS 图片成功，HTTPS 降级返回错误，明文目标收到零次请求。部分响应、异常长度、非 identity 编码和超限分块失败。闲置、总期限、取消和临时目录清理通过。 |
| A5 内容与资源 | 伪装成图片的 HTML、空响应、4100 × 4100 PNG、1025 帧的 1 × 1 GIF、远端 EPS、带外部引用或 DTD 的 SVG 均未交付。`.eps` URL 返回的实际 PNG 以 `.png` 交付。PNG 的 ICC 和元数据、APNG 原始动画、增益图 JPEG、DNG 及简单 SVG 均验证保留原字节。本地 EPS 回归通过。 |

## 执行环境与补充发现

- 使用 macOS 27.2.1 arm64、Qt 6.11.2 和 Cocoa。应用和测试程序均完成 arm64、x86_64 通用 Release 构建。原生缩略图像素取自窗口合成结果。
- 20 项回归覆盖缩略图、动图播放与恢复、窗口与标题、File Info、应用下载与文件生命周期、HEIF/HDR 以及静态接口检查。最终回归耗时约 140 秒。
- 四套翻译目录及模板通过 XML 核对，应用翻译目录已由 Qt 编译。改动范围的 `clang-format` 和 `git diff --check` 均通过。
- 另行运行的 `FovelleActionsRegressionContracts` 有一项既有失败。其全屏 HDR 检查仍查找 `bottomPixelErrors <= 2`，当前全屏测试改用底边坐标误差断言。从改动前的 `HEAD` 导出原文件后复跑，得到相同失败。

## 定向复现

```sh
cmake --build build-audit-clean --target Fovelle fovelle_tests fovelle_architecture_thumbnail
ctest --test-dir build-audit-clean -R '^Fovelle(ThumbnailTitleCorrections|RemediationDynamic)$' -V
QT_QPA_PLATFORM=cocoa build-audit-clean/tests/fovelle_architecture_thumbnail -v1
```
