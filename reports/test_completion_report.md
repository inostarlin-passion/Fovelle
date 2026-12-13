# 目录缩略图连续右滚测试完成报告

2026 年 12 月 13 日，macOS 27.2.1、Qt 6.11.2、Cocoa、Release。A1 至 A3 通过。应用和测试程序均构建为 arm64 与 x86_64 通用二进制，实际运行在 arm64。

## A1 原目录复现与对照

从 `i-img1200x974-17913362480193tfvbmi35.jpg` 向右滚至 `Shintaro Kago hand written manuscript art"Hand" .avif`。应用枚举的零基索引为 351 到 385，每次运行发送 272 次水平滚动更新。三次复测均收到全部事件，目标居中，AVIF 预览加载成功，序号像素通过，主图保持为初始 JPEG。未修改图片。

| 独立进程 | 主线程最大回调间隔 | Qt 报告的字体别名查找耗时 |
| --- | ---: | ---: |
| 修复前 | 117.73 ms | 162 ms |
| 修复后第一次 | 10.29 ms | 168 ms |
| 修复后第二次 | 10.27 ms | 169 ms |
| 修复后第三次 | 10.61 ms | 169 ms |

三次最大间隔均小于本次设定的 50 ms。测试使用 8 ms 精确定时器与真实窗口中的合成滚轮事件，测量主事件循环响应，未测屏幕实际帧率。每次清空进程内缓存，系统缓存未清空。

另用 macOS `sample` 采样。基线在位置 373.125 出现 145.14 ms 间隔，主线程有 107 个样本落在序号绘制的字体互斥量等待栈。修复后采样运行的最大间隔为 20.49 ms，后台仍在为 SVG 查找字体，主线程样本中未见该等待栈。修复只改变序号绘制，缺失字体的 Qt 提示可能继续出现。

## A2 合成回归

临时目录中带缺失字体的 SVG 成功显示。128 次更新的最大间隔由 184.59 ms 降至 10.47 ms。额外设置 `QT_SCALE_FACTOR` 为 0.5 和 1.5，序号像素与连续滚动均通过。新增静态检查在基线上检出同步文字绘制，修复后通过，并在扩展到序号合成函数后独立复跑通过。

## A3 构建与回归

- 选定的 11 个 CTest 分组全部通过，用时 94.93 秒。QtTest 汇总无失败、无跳过。覆盖 SVG、缩略图架构、响应性、窗口交互、缓存、帧条、标题与焦点、目录滚动、点击、版本校验和大图。
- Qt 与原生叠层的空闲滚动提交中位时间分别为 0.29 和 0.65 ms。已有小幅滚动用例的背景重绘、图块重绘、上传增量均为零。
- 旧的 `build-thumbnail-release` 缓存混用 Command Line Tools 与 Xcode 头文件，未用于测量。基线与修复均用 `build-audit-clean`。仓库格式脚本、修改的 `.inc` 行及 `git diff --check` 通过。`.inc` 其他行有既有格式差异，保持原样。

## 复跑

```sh
cmake --build build-audit-clean --target Fovelle fovelle_tests fovelle_architecture_thumbnail
ctest --test-dir build-audit-clean -R '^(Fovelle(SvgCss(Static|Dynamic)|ResponsiveUi(Static)?|WindowInteractionAudit|Thumbnail.*|FrameThumbnails)|fovelle_architecture_thumbnail)$' --output-on-failure
for run in 1 2 3; do
    QT_QPA_PLATFORM=cocoa FOVELLE_TEST_SUITE=WindowBehaviorTests \
    FOVELLE_DISABLE_AUTO_UPDATE_CHECK=1 \
    FOVELLE_SCROLL_START="$HOME/Downloads/i-img1200x974-17913362480193tfvbmi35.jpg" \
    FOVELLE_SCROLL_TARGET="$HOME/Downloads/"'Shintaro Kago hand written manuscript art"Hand" .avif' \
    build-audit-clean/tests/fovelle_tests testThumbnailContinuousScroll || break
done
```

---

<details>
<summary>保留的前次报告，以下提交与远端 CI 记录仅对应前次任务</summary>

# 缩略图缓存、帧预览加载与 CI 测试完成报告

2026 年 12 月 13 日。A1 至 A4 均通过。已推送到 `origin/main` 的提交 `07e5e6240126f2f52e31740cc6dbbb6f3eae60c8` 通过了 GitHub Actions 的格式检查、构建、50 项测试和 macOS 打包验证。 [Build Fovelle](https://github.com/inostarlin-passion/Fovelle/actions/runs/49088551232)

## 验收结果

| 验收 | 基线与最终观测 |
| --- | --- |
| A1 缓存容量 | 新增测试对 24 MiB 基线运行时，底部目录缓存与顶部帧缓存两个子项分别失败。修复后两个实际构造参数均为 64 MiB（67,108,864 字节），本地与远端测试通过。 |
| A2 顶部加载 | 占满三个缩略图解码工作线程后，当前帧立即显示正确像素，邻帧仍待解码。解除阻塞并浏览此前未缓存的后续帧，新预览加载完成，整个过程只创建一个预览解码器。验证针对队列依赖和解码器复用。 |
| A3 交互和复用 | 顶部缓存重开、尺寸切换和换源通过，底部目录版本失效和两条缩略图的交接通过。播放、暂停、选帧与焦点回归通过。 |
| A4 推送与 CI | 推送包括此前尚在本地的缩略图、标题栏和远端图片改动。GitHub Actions 按推送提交核对，50 项 CTest 全部通过，Qt 应用包部署、签封验证、归档解包验证和产物上传均通过。 |

## 执行记录

- 本地 ARM64 测试使用 macOS 27.2.1、Xcode 27.2、Qt 6.11.2，按 CI 的测试开关运行 CTest，50 项全部通过，耗时 235.29 秒。另在通用构建上运行 9 个相关 CTest 分组和 2 项独立缩略图架构用例，全部通过。
- 本地固定版本的 clang-format 检查通过。CI 测试注册检查确认 50 项 CTest 均配置无超时，且使用 QtTest 的默认 watchdog 设置。
- 前次远端运行的短窗比较用例在观察期间经历了原生高度变化。本次调整测试窗高并等待 Qt 与 AppKit 内容高度一致后再开始采样，保留原有比较断言。该用例本地与远端通过。 [前次 CI 结果](https://github.com/inostarlin-passion/Fovelle/actions/runs/49064106787)
- 本地换源用例复跑时观察到一次原生指针离开后重新播放。用例改为通过显式焦点保持帧条打开，之后保留原来的换源与播放状态断言并通过。
- 远端 CTest 共用时 361.76 秒。`FovelleComparisonStability`、`FovelleThumbnailCacheBudget` 和 `FovelleFrameThumbnails` 均通过。可下载的压缩包产物已上传。 [远端构建与测试日志](https://github.com/inostarlin-passion/Fovelle/actions/runs/49088551232/job/150999686327) [Fovelle-macOS 构建产物](https://github.com/inostarlin-passion/Fovelle/actions/runs/49088551232/artifacts/16665858747)

</details>
