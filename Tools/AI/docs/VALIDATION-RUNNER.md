# P1-02 可重复验收与结果留存

配套组件仍为 0.3.2，Control/Bridge 2.0、Schema 2、SQLite 3。新增入口供操作员在可信开发终端运行；Control Host、MCP 工具和正式 Editor Capability 没有增加构建或脚本执行入口。

## 原生协议、安全与恢复验证

在 Tools/AI 安装固定依赖后运行：

```sh
npm ci --ignore-scripts
npm run validate:native -- --output-dir ../../tmp/ai-platform-validation
```

该命令构建 Tests/Integration/EditorAutomation 的独立 verifier/transport probe 和固定 peer helper，检查生成契约、编译 TypeScript，运行完整测试。不会构建引擎。Node/npm、TypeScript、MCP SDK 必须符合 package.json 的固定版本。

报告目录必须为空；省略参数时在 tmp/ai-platform-validation 下建立新的 UUID 目录。重复使用已有报告目录会失败，旧报告不被覆盖。可选参数只有 `--repo-root`、`--native-build-dir`、`--output-dir`，均为操作员测试路径，不是 Agent 工具参数。

产物包括：

- summary.json：实际平台/架构/版本、每阶段退出状态、测试汇总、固定向量数、原生程序 SHA256、源码摘要。
- test-results.jsonl：实际 Node test runner 事件的结果、稳定测试 ID、测试 JS 文件/行号和耗时，可结合 dist 的 source map 定位 TypeScript。

验收前后源码摘要必须一致；没有测试、失败、取消、跳过或 TODO 都不能得到 Passed。CTest 使用 `--no-tests=error`。报告中的 Editor acceptance 始终为 NotRun：这些原生传输程序没有 Editor 服务。

结果文件不记录测试名称中的数据、assertion 的实际值/预期值、异常体、诊断信息或原始测试 stdout/stderr。敏感材料过滤测试使用真正的失败子进程，验证失败退出码和计数仍保留。定位失败可按源文件行号在可信终端运行 npm test 查看详细原因。

构建阶段只接收所需 OS/工具链环境，不转发模型凭据、NODE_OPTIONS 或普通 NULLUS 授权变量。该开发验证脚本运行可信仓库代码，仍使用当前 OS 用户权限。

## CI

`npm run validate:native` 在 Windows、Ubuntu、macOS 执行相同入口。无论成功或失败，仅归档上述两个指定文件，保留 14 天。upload-artifact 固定为官方 v4.6.2 的 commit `ea165f8d65b6e75b540449e92b4886f43607fa02`。不会归档 .state、客户端配置、私钥或整个工作目录。原先承载该入口的 `.github/workflows/ai_platform.yml` 已随 CI 精简移除，验证改为本地或手动执行。

CI 配置不代表已经运行；平台通过须有该平台实际执行的报告。

## Linux UI 驱动自测

使用独立 Xvfb 会话，先构建可选的受控 UI 程序：

```sh
cmake -S Tests/Integration/EditorAutomation -B tmp/ai-p102-cpp-tests \
  -DCMAKE_BUILD_TYPE=Release -DNLS_AI_BUILD_X11_UI_PROBE=ON
cmake --build tmp/ai-p102-cpp-tests --target NullusX11UiProbe --parallel 2
cd Tools/AI
npm run build
xvfb-run -a -s '-screen 0 1920x1080x24 -nolisten tcp' npm run test:linux-ui
```

需要 Python 3、X11 开发库、Xvfb/xauth。非标准目录可由操作员设置 NULLUS_X11_UI_PROBE 和 NULLUS_AI_TEST_REPO_ROOT。程序明确显示 ControlledUiProbe_NotEditor，不连接 Host、不注册 Editor、不参与真实 Editor 通过数。

linux-editor-ui.py 启动并拥有唯一子进程，逐次检查 PID/映像，只操作该子进程的 X11 窗口。它通过 X11 ping 验证事件处理，按固定菜单区域比较截图，用 parent ptrace 只暂停拥有的主线程，并在 finally 恢复；不修改 ptrace 系统策略。测试子进程具有 parent-death guard。

驱动验证 Xvfb 的实际进程、父会话及祖先关系，在启动 Editor 前拒绝共享桌面或其他会话的 display；截图仅能写入指定验收 tmp 根。该边界限制验收 UI 操作范围，不是构建执行沙箱。

## 真实 Editor

准备已包含 0.3.2 Bridge 的可信独立 Editor。设置 NULLUS_REAL_EDITOR，Linux 再设置正确的运行时库/DXC 路径，通过同一 A–E 驱动执行：

```sh
cd Tools/AI
npm run build
# Linux：在私有 Xvfb 会话执行。
xvfb-run -a -s '-screen 0 1920x1080x24 -nolisten tcp' npm run test:editor
```

Windows 直接运行 npm run test:editor。报告、截图和可丢弃项目保存在仓库 tmp。NULLUS_REAL_EDITOR_REPORT 可选择独立结果文件，NULLUS_AI_TEST_REPO_ROOT 用于包副本定位验收脚本及 tmp 根。

项目路径规范化遵循现有 ComputeProjectId：Windows 忽略大小写，Linux 保留大小写。Linux 使用实际 X11 窗口、正常关闭协议与主线程单独暂停；RSS 和 Windows Private Bytes 分别记录。生产 Editor 不链接或启动本测试用 Python/Node 驱动。

macOS 当前没有 UI 驱动或实际执行环境，仍需原生及 GUI 验收。真实平台结果以 VALIDATION-P102.md 为准。

本机已修复真实 Linux Editor 的 Vulkan 字体上传及 UI Shader 顶点颜色输入，图像和菜单交互已恢复。完整 A–E 结果见 VALIDATION-P102.md；驱动仍对全黑画面明确失败，Bridge 在 UI 图集不可用时报告 Degraded / UiFontAtlasUnavailable。冷启动长等待每秒轮询一次，遵守既有 Host 限流。软件 Vulkan 可以显式设置 `LP_NUM_THREADS=4` 约束测试机线程数，不改变引擎协议。

Linux 的 Discard 只接受测试 Editor 直接派生的 `/usr/bin/zenity`、精确的 Unsaved Scene Changes / Cancel-No-Yes 参数、相同 UID 和未变化的进程开始标识，留存对话框截图后选择 No。主窗口已隐藏时仍单独核验子对话框；其他对话框明确拒绝。驱动强制 GTK 使用私有 X11，保存确认使用 XTEST。运行 GTK 检查需要 zenity、libXtst 及独立 D-Bus 会话，可在 `xvfb-run` 内用 `dbus-run-session -- npm run test:linux-ui` 启动。自测为 11 项，仍标记 NotEditor。该受限驱动不作为正式工具开放。

可信验收 CLI 可通过 `NULLUS_AI_E2E_REUSE_ROOT` 复用先前创建的 `tmp/ai-p102-e2e-projects/nullus-ai-test-*` 项目缓存；拒绝范围外路径、项目路径符号链接及已有独占锁，报告记录 ReusedOwnedFixture。每次仍重建独立 Host、身份和授权，截图单独保存；这种结果不能称为冷启动性能基准。默认仍新建可丢弃项目。

独立上传、fence、实际回读和正式 HLSL 像素测试见 `Tests/GPU/VulkanUpload/README.md`；它们不能替代 Editor A–E 或完整 Vulkan 场景验证。
