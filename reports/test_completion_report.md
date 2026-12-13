# HDR 提亮延迟测试完成报告

2026-12-14，macOS 27.2.1 arm64，Qt 6.12.1，CMake/Ninja Release，源码基线 d17626b。已完成修复。本机真实屏幕上，1.JPG 在约 163 ms 开始提亮，原来约需 1252 ms。最终内容余量保持 4.9473。

## 真实屏幕验证

在屏幕余量回落到约 1.2 后分别启动应用打开原图。未设置屏幕覆盖值。按 Metal 呈现回调累计帧间隔，以第一帧为零点。独立 AppKit 进程以约 10 ms 周期记录主屏当前余量，用应用首次记录原生图层可见的时间对齐。屏幕到达上限与应用追上的时间差为近似值，包含采样和对齐误差。

|指标|修复前|修复后|修复后再测并回读像素|
|---|---:|---:|---:|
|首帧余量|1|1|1|
|首次超过 1.01（ms）|1252|163|163|
|最接近 500 ms 的帧余量|1.000|2.143|2.143|
|屏幕达到 4.9473（约 ms）|1092|1093|1101|
|呈现帧达到 4.9473（ms）|1619|1146|1146|
|落后屏幕（约 ms）|527|52|45|

三次记录中余量和混合比例均单调不减。两次修复后实测均满足首次超过 1.01 在 300 ms 内、屏幕达到上限后约 150 ms 内收敛的验收标准。第二次回读 Metal 纹理中线五个位置，最大线性 RGB 分量从首帧 0.864 上升到第 21 帧 1.310、第 31 帧 1.761，最终为 3.420。采样位置只代表局部像素。数据衡量应用的帧输出，未用光度计测量面板亮度。

反向验证中，修复前先打开 2.DNG 约 1437 ms 才到终点，接着打开 1.JPG 约 512 ms 即到终点。可见打开顺序和可用余量会影响比较。仍需等待物理屏幕提供足够的余量，修复消除了应用等待数值完全稳定才开始提亮的延迟。文件读取、解码和首帧准备不包含在上述时间内。

## 受控回归

新增 testHDRBrightnessFollowsRisingHeadroom 已纳入 FovelleHDRInteractionDynamic。修改生产代码前，仓库样图与 1.JPG 在第 20、50、60 次采样均为 1，两个用例均在提亮断言失败。修改后 CTest 中两者分别为 1.387 / 2.64 / 2.94 和 1.382 / 2.61 / 2.91。随后均达到 3 并暂停显示链路。

在测试进程内将当前余量固定为 4，逐张打开同目录原图。五张的首帧均为 1，最终余量取内容上限与 4 中较小者。以下为首帧至混合完成的观测值，含观察期和帧队列时间。

|原图|修复前（ms）|修复后（ms）|修复后中间帧数|
|---|---:|---:|---:|
|1.JPG|523|511|21|
|2.DNG|520|522|21|
|4.nef|518|520|21|
|5.DNG|526|533|19|
|6.ARW|513|512|21|

## 执行记录与范围

- `cmake --build build --target Fovelle fovelle_tests --parallel 8` 成功。链接器提示本机 QtSvg 按 macOS 27.0 构建，项目部署目标为 15.0。本次未验证旧系统和发布打包。
- `ctest --test-dir build -R '^FovelleHDR(Navigation|InteractionStatic|InteractionDynamic)$' -V` 通过 3/3。设置 FOVELLE_HDR_BRIGHTNESS_FILES 为五个换行分隔的绝对路径，FOVELLE_HDR_JPEG_SAMPLE、FOVELLE_HDR_NAVIGATION_JPEG 和 FOVELLE_HDR_FOCUS_SAMPLE 指向 1.JPG，FOVELLE_HDR_NAVIGATION_DNG 指向 2.DNG。覆盖短脉冲、注入 150 ms 停顿、SDR、焦点、导航、静态表面和预算。
- 额外运行 HDRPolicyTests 的曲线、线性像素、端点颜色、原图纹理、屏幕限制和合成表面一致性测试，QtTest 汇总 15 项通过。ImageCoreAndMovieTests 的余量与信息窗口恢复测试汇总 15 项通过。两组均含初始化与清理，无失败或跳过。
- 亮度、导航、余量恢复和交互静态检查共 13 项通过。导航静态检查最初要求已在 67ba9f9 移除的预测时间戳，基线源码也没有该调用。对照 [Apple 显示链路时间定义](https://developer.apple.com/documentation/quartzcore/cametaldisplaylink/update) 和 [Metal 实际呈现时间](https://developer.apple.com/documentation/metal/mtldrawable/presentedtime)，将该测试改为分别验证动画时钟和呈现回调记录。未更改原动画时长或放宽现有动态阈值。
- 修改的 Objective-C++ 和 C++ 文件通过 clang-format 检查，git diff --check 通过。验证覆盖本任务相关路径，未运行全仓库历史套件。原图未改动，应用构建在 build/Fovelle.app，未替换已安装版本。
