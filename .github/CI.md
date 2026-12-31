# Fovelle 持续集成与发布

主分支及发布使用本机的隔离 macOS 27 arm64 执行环境。Xcode 与 macOS SDK 均固定为 27.3，应用的最低运行系统为 15.0。编译时由 xcrun 选择 sysroot。主程序、Info.plist 与 Sparkle 更新源的最低版本保持一致。Apple 的[支持表](https://developer.apple.com/xcode/system-requirements/)和 [Qt 的部署说明](https://doc.qt.io/qt-6.11/macos.html#target-platforms)解释了这两个版本的作用。

| 入口 | 编译任务 | 下游验收 |
|---|---|---|
| main 推送 | 本机 fovelle-build | 静态分析、回归、开发 ZIP |
| 面向 main 的 PR | 托管 xcode-27 | 同上，另生成临时签名 DMG，在 macOS 15 和 26 分别安装 |
| 手动 Build Fovelle | main 走本机，其他分支走托管 | 与 PR 一样，无分发凭据 |
| main 手动 Release 或 v* 标签推送 | 先跑主 CI，再由本机 fovelle-sign 构建开启更新的候选 | 验证签名、公证、appcast 和两个系统的安装与升级。只有标签推送发布 |

每次编译前，test.yml 在 ubuntu-24.04-arm 上检查格式和策略。发布复用该检查。编译阶段的 CI 环境配置在 [ci-environment.json](ci-environment.json)，实际对比逻辑见 [verify_environment.py](scripts/verify_environment.py)。PR 使用 [GitHub 的 xcode-27 镜像](https://github.com/actions/runner-images/blob/main/images/macos/xcode-27-arm64-Readme.md)与 Xcode_27.3.app 路径。镜像变化时检查会失败，不回退至默认 Xcode。

## 在本机准备一次性 Runner

本仓库公开。遵循 [GitHub 安全指引](https://docs.github.com/en/actions/reference/security/secure-use#hardening-for-self-hosted-runners)，仅在一次性、无个人数据的隔离环境内运行。脚本负责注册和任务筛选，虚拟机或专用可还原的系统镜像负责隔离。禁用宿主共享目录、剪贴板、SSH agent 和个人钥匙串映射。准备好有图形会话的 macOS 27 arm64 环境，完成 Xcode 27.3 的首次启动，安装官方 Qt 6.11.2 及 qtimageformats 和 Homebrew Ghostscript。构建前检查 Qt 的 Cocoa、WebP 插件，确保 GUI 和 Metal 可用。签名使用单独的干净实例。

在可信镜像内安装 Python 3.14.7，在已审查的项目根目录执行以下命令。若安装路径不同，使用 FOVELLE_CI_TOOLS 和 FOVELLE_CI_QT 指向工具虚拟环境及 Qt macos 目录。

```bash
python3.14 -m venv "$HOME/fovelle-ci/tools"
"$HOME/fovelle-ci/tools/bin/python" -m pip install -r .github/requirements-ci.txt -r .github/requirements-dmg.txt
```

从 GitHub 仓库的 Actions Runner 设置获取适合 macOS ARM64 的 Runner 发行包，按 GitHub 的说明校验并解压。将可信的 .github/scripts 和版本清单放在 Runner 工作区之外的项目副本。进入新解压的 Runner 目录，设置 TRUSTED_REPO 为可信副本的绝对路径，APPROVED_SHA 为人工核对过的完整提交 ID。禁止把来自 PR 的脚本当作注册脚本。

```bash
export FOVELLE_DISPOSABLE_GUEST=1
bash "$TRUSTED_REPO/.github/scripts/start-runner.sh" build "$APPROVED_SHA"
```

按终端提示输入一次性注册令牌。发布需等主 CI 通过，在另一干净实例中用 sign 替换 build。两个角色分别带有 fovelle-build 与 fovelle-sign 标签，并共享 self-hosted、macOS、ARM64、fovelle-27。脚本设置[任务前钩子](https://docs.github.com/en/actions/how-tos/manage-runners/self-hosted-runners/run-scripts)，核对仓库、事件、ref、SHA 和 job。标签和钩子只提供额外检查。必须通过外部隔离、受保护的 main 与发布标签、审核过的工作流及凭据访问控制保障安全。不要设置长期服务。每个实例只接受[一次任务](https://docs.github.com/en/actions/reference/runners/self-hosted-runners#ephemeral-runners-for-autoscaling)，收集诊断后销毁或恢复快照。无匹配实例时任务排队，不能自动转为托管签名。

## 验收和故障排查

- 编译使用 Release、Ninja、arm64、翻译、回归、真实 HDR 样本和更新安装测试。主 CI 开启 C++、Objective-C++ clang-tidy。开发版禁用在线检查，正式版要求 HTTPS 更新源及 SPARKLE_PUBLIC_ED_KEY 仓库变量。正式私钥与 Apple 凭据只在发布打包步骤引用。不要将秘密文件复制到仓库或工作目录。
- 在 Cocoa 会话串行运行测试。测试包装脚本暂时移动 Dock，退出时恢复。查看 ci-diagnostics 和 release-diagnostics 中的环境、CTest、HDR 与更新验收证据。不要以放宽时间或跳过用例的方式绕过失败。
- PR 和手动构建将已编译的应用复制到临时目录，使用正式打包程序的 RELEASE_UNSIGNED 模式部署 Qt、从固定源码构建 Ghostscript 10.07.1、临时签名并验证 DMG。主程序 SDK 精确为 27.3，内嵌依赖允许其他 SDK，所有切片均须为 arm64 且 minOS 不得高于 15.0。
- 正式发布仅接受与 VERSION 一致的稳定版本。先对应用签名、公证、装订，再对 DMG 独立签名、公证、装订。Sparkle 签名覆盖最终字节。release-compatibility.yml 供两个入口复用，操作系统矩阵为 macos-15 与 macos-26。下载同一候选，核对 SHA-256、只读安装和启动。正式路径另验两处签名和票据、Gatekeeper、appcast 以及从历史稳定包替换升级。证据分别为 runtime-macos-15、runtime-macos-26。
- 发布节点重新下载原 signed-release-candidate，校验 DMG 和 appcast 摘要后才创建 GitHub Release。手动 Release 也会使用分发密钥并提交 Apple 公证。无正式签名演练请选择 **Build Fovelle**。
- 本机可运行 python tests/ci_runner_policy_tests.py、python tests/release_pipeline_tests.py、actionlint。使用单独安装了 PyYAML 和 z3-solver 的解释器运行 python tests/ci_sdk_model.py。测试模型不需要发布权限。
