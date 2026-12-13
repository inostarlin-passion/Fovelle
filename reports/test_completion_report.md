# 测试完成报告

2026-12-13 至 2026-12-14，macOS arm64，Qt 6.12.1，Release，Ninja，基线 9fb4413。测试版本启用翻译，关闭 Ghostscript 打包。应用及两个测试目标构建成功。以下为本次需求的定向回归，不涵盖全部历史测试或发布打包。

## 验收结果

|编号|结果|证据|
|---|---|---|
|A|通过|旧版空绑定实际显示 U+2014，配置 F6 后底部条未打开。修改后逐行核对格式、搜索、编辑入口、默认空键、冲突及恢复成功。关闭两条悬停设置后，测试临时绑定的 F6、F7 能分别打开文件和帧缩略图。|
|B|通过|旧版右键菜单名称断言失败。修改后主菜单和右键菜单的 Official Website 都在项目主页与检查更新之间，拦截到原网站 URL，四个 QM 的名称均匹配。|
|C|通过目录和运行时检查|英文模板及四套译文各覆盖 611/611 个运行时键。检查所有有效条目，无重复、空译、未完成译文、参数、链接或复数错误。打开命令与悬停命令分别核对。|
|D|通过|旧版从底部切到顶部后仍有提示。第一版只找宿主的子窗口，复用其他控件的提示时仍失败。跟踪实际窗口后，交接、焦点收起、移出单元格、淡出和其他控件接管的用例均通过。即时隐藏使用同一事件回合断言。|
|E|通过|两个阻塞读在释放前都已开始，反向任务仍在等候。重复提交、提升和交付验证只读一次。实图验证连续两步、转向、跳转防抖及循环去重，旧设置、预算、取消和关闭回归通过。|

## 翻译复核

|目录|有效条目|相对基线改动的消息数|
|---|---:|---:|
|简体中文|830|36|
|繁体中文|816|35|
|日语|825|11|
|西班牙语|825|20|
|英文模板|824|源键同步|

四套译文共 3,296 条，包含历史保留项。以源码提取结果、动态转换对话框键和系统菜单键交叉核验。去掉菜单助记符和省略号后，对照同名菜单及快捷键，没有发现译文差异。改动数按新键或译文有变化的消息计算。语言审阅结合对照表和自动检查，未做独立母语审校。

Qt lcheck 的占位符检查全部通过。启用所有检查时仍报告 298 项格式差异，其中 286 项涉及助记符或 & 符号，9 项涉及版权文字和单位缩写的句末标点，3 项涉及东亚语言全角括号前的空格。保留各语言现有排版习惯。编译四个 QM 时均为 0 条未完成。

## 预加载实测

快速场景固定相同的目标集合和优先级，模拟每张读取约 144 ms，停留 95 ms，连续切换 7 次。表中等待时间来自加载器，未计入窗口显示。

|策略|提前读完|中位等待|P95 等待|模拟缓存峰值|
|---|---:|---:|---:|---:|
|串行前瞻|0/7|50.58 ms|50.74 ms|12 MiB|
|允许前瞻重叠|4/7|0.08 ms|50.26 ms|16 MiB|

模拟中位等待缩短，P95 接近。重叠读取使本轮模拟峰值多 4 MiB，未使用的预读多 320 KiB。第二轮独立快速样本同样提前读完 4/7。线程池上限、目标窗口和资源准入规则保持不变。

另用 8 张 2600 × 1600 JPEG、每次停留 240 ms 测量请求到首帧显示。最终构建关闭预加载时中位数 78.31 ms，P95 为 91.50 ms，7 次均超过 50 ms。开启后分别为 19.89 ms 和 38.20 ms，0 次超过 50 ms。旧版开启预加载时单次运行分别为 24.35 ms 和 49.46 ms。开关对照反映整体预加载效果，小样本和系统调度波动不足以给出普遍提速比例。

## 复现与边界

- 首轮相关 CTest 11/11 通过。扩展提示复用和快速翻图测试后，最终构建的 10 组窗口、翻译、性能和缩略图 CTest 全部通过。独立加载器全套 QtTest 为 29 通过、0 失败、0 跳过，包含初始化与清理。
- 额外运行完整 ShortcutSettingsTests，以及目录加载、系统菜单、重命名、悬停、旧设置和缩放切换回归，均通过。缩略图静态检查 15/15、预读策略 11/11、架构检查 8/8、项目格式化检查和 git diff --check 通过。
- 额外的旧脚本 tests/shortcut_toggle_acceptance_static.py 在 ST-SC-03 失败。它搜索旧的 finishZoomTransition 和 recalculateZoom(false 调用。对 9fb4413 的原始文件运行后，结果 JSON 与当前逐字节相同。未修改相关缩放逻辑或放宽断言。对应的真实缩放切换及方向锚点测试通过。
- 本机 QtSvg 按 macOS 27 构建，链接器对项目的 macOS 15 部署目标发出警告。本机运行正常，未验证 macOS 15。提示窗口同步关闭在本机 Qt 上验证，若 Qt 未暴露标签窗口则使用其标准隐藏接口。

```sh
cmake -B build -G Ninja -DBUILD_TESTS=ON -DFOVELLE_BUILD_TRANSLATIONS=ON -DFOVELLE_BUNDLE_GHOSTSCRIPT=OFF
cmake --build build --target Fovelle fovelle_tests fovelle_imageloader_lifecycle_tests -j 10
ctest --test-dir build -R '^Fovelle(WindowInteractionAudit|PreloadWindow|PreloadVisible|FrameThumbnails|SettingsShortcuts|Thumbnail.*|AboutPresentation|PerformanceContracts|FileInfoLocalizationAudit)$' --output-on-failure
build/tests/fovelle_imageloader_lifecycle_tests -v1
python3 tests/ui_catalog_audit.py lupdate
python3 tests/thumbnail_static.py --build-dir build --webp-source build/_deps/fovelle_libwebp-src
python3 tests/preload_policy_quality.py
python3 tests/architecture_boundaries.py
```
