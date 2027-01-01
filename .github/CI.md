# Fovelle 持续集成与发布

主 CI 和 Release 在同一台 Apple silicon Mac 上按角色串行运行。GitHub Actions 负责调度、日志和产物存储。编译、Cocoa 测试、打包、安装与发布任务都用本机 macOS 27、Xcode 27.3 和 SDK 27.3。最低目标为 macOS 15.0。保留 API 可用性判断和依赖最低版本检查，未对旧系统作运行验证。见 [Apple 支持表](https://developer.apple.com/xcode/system-requirements/)和 [Qt 部署说明](https://doc.qt.io/qt-6.11/macos.html#target-platforms)。

| 入口 | 按顺序启动的角色 | 验收范围 |
|---|---|---|
| main 推送或在 main 手动执行 Build Fovelle | build | 格式、策略、clang-tidy、编译、CTest、临时签名 DMG 安装及开发 ZIP |
| 在 main 手动执行 Release Fovelle | build → sign | 重跑 CI，构建开启更新的候选，正式签名、公证、安装和升级，止于上传候选 |
| 推送 v* 版本标签 | build → sign → publish | 同上，最后下载候选，复核 DMG 和 appcast 的 SHA-256，创建 GitHub Release |
| 面向 main 的 PR | 无本机角色 | 独立的只读 Linux 格式与策略检查，不是主 CI 或 Release 的前置依赖 |

## 准备本机

使用干净、可还原的 macOS 27 图形会话，安装 Xcode 27.3 至 /Applications/Xcode.app，完成首次启动。安装官方 Qt 6.11.2 macos、qtimageformats、Homebrew Ghostscript、GitHub CLI 和 Python 3.14.7。确保登录用户是图形控制台用户，Cocoa 和 Metal 可用。工具版本见 [ci-environment.json](ci-environment.json)。在已审查的仓库中执行以下命令。

~~~bash
export FOVELLE_CI_TOOLS="$PWD/.tmp/runner-check/tools"
export FOVELLE_CI_QT="$HOME/Qt/6.11.2/macos"
python3.14 -m venv "$FOVELLE_CI_TOOLS"
"$FOVELLE_CI_TOOLS/bin/python" -m pip install -r .github/requirements-ci.txt -r .github/requirements-format.txt -r .github/requirements-dmg.txt
~~~

## 启动一次任务

用具有仓库管理权限的 gh 会话在可信副本中执行。先用 gh run list 和 gh run view 核对工作流、事件、分支、完整提交 SHA 和运行 ID，审核提交及依赖。推送会排队，启动脚本才提供执行资源。不同角色共用同一运行 ID，逐个等待前一任务成功后再启动下一个角色。不要同时运行多个图形测试。

~~~bash
export FOVELLE_CI_TOOLS="$PWD/.tmp/runner-check/tools"
gh run list --branch main --limit 5
gh run view "$RUN_ID" --json headSha,event,workflowName,status,jobs
bash .github/scripts/start-runner.sh build "$APPROVED_SHA" "$RUN_ID"
gh run view "$RUN_ID"
~~~

正式候选把 build 换成 sign，标签发布最后换成 publish。无正式签名演练请选择 Build Fovelle。sign 使用仓库变量 SPARKLE_PUBLIC_ED_KEY，只有打包步骤接收 Apple 和 Sparkle 发布密钥。不要将个人凭据文件复制到工作区。发布要求标签匹配 VERSION，提交属于 main 历史。正式流程需要 GitHub、依赖源和 Apple 公证服务联网。

脚本校验官方 Runner 包摘要，申请[一次性 JIT 配置](https://docs.github.com/en/rest/actions/self-hosted-runners#create-configuration-for-a-just-in-time-runner-for-a-repository)，使用运行 ID 和角色标签路由。工作区外的[任务前钩子](https://docs.github.com/en/actions/how-tos/manage-runners/self-hosted-runners/run-scripts)校验仓库、运行 ID、SHA、事件、ref 和任务名。每个角色使用新的临时 HOME 和工作目录，退出时清理。以 GitHub 的任务结论判断成功。异常断电后检查仓库 Runner 列表和临时目录。

公开仓库应遵循 [GitHub 安全指引](https://docs.github.com/en/actions/reference/security/secure-use#hardening-for-self-hosted-runners)。临时 HOME、钩子和标签无法隔离同一用户的文件或钥匙串。推荐本机一次性虚拟机或专用无个人数据账户，签名前恢复干净环境。保护 main 和发布标签，禁止从 PR 启动脚本或长期驻留 Runner。

## 验收和诊断

- 预检执行 actionlint、shellcheck .github/scripts/*.sh、python tests/ci_runner_policy_tests.py、python tests/release_pipeline_tests.py。用安装了 PyYAML 和 z3-solver 的 Python 执行 python tests/ci_sdk_model.py。
- 主 CI 与发布分别上传 ci-diagnostics 和 release-diagnostics。检查环境记录、CTest、HDR 和更新测试日志。GUI 测试使用原生 Cocoa，不更改 Dock。
- 两条路径分别使用 unsigned-evidence 和 release-artifact-evidence 记录安装结果。检查主程序 SDK 27.3、minOS 15.0、Info.plist、所有嵌入依赖的架构和最低版本。正式版再检查签名、票据、Gatekeeper、appcast 和历史版本升级。
