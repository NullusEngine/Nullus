# P1-02 平台与交付补齐（0.3.2）

本轮仍然只处理 P1-02。公共 Control/Bridge 2.0、Schema 2、SQLite 3、MCP 工具范围不变；配套组件升为 **0.3.2**。没有增加 Scene/Asset/Build/Harness/模型能力。

## 实现与验收分开统计

| 平台 | 平台实现 | 本次实际执行 |
|---|---|---|
| Windows x64 | 固定 Windows OS helper + ACL + C++ Bridge | 原有真实 Editor A–E 保留；新增配置/授权时间回归纳入完整测试 |
| Linux x64 | 原生 procfs socket/PID/start-time/image 核验、UID/mode、C++ TCP、私有 Xvfb 驱动 | 原生回归 102/102，真实 GUI Editor A–E 13/13；上传与 UI 颜色修复已实测，见 VALIDATION-P102.md |
| macOS x64/arm64 | libproc socket/PID/start-time/image、CommonCrypto、UID/mode、C++ TCP 与构建路径 | 已按 Apple 官方 proc_info.h 核对结构/API，并添加 macos-14 CI；**当前没有 macOS 执行机器，未运行原生构建或 Editor 实机验收** |

Linux 的原生传输夹具仍明确标 `ControlledTransportProbe_NotEditor`，不作为 Linux GUI Editor E2E 通过的证据。Windows、Linux 各有独立真实 Editor A–E 13/13 记录。macOS CI 文件已落地，尚未推送/触发，不能计为通过。

## OS 核验与安全边界

`NativeProcessEvidence.h` 共享 Editor 自身身份和原生 helper 的 OS 取值方式。Linux 从 procfs 取进程 UID、boot ID、start ticks、实际运行 inode，匹配 ESTABLISHED IPv4 loopback 四元组，并要求目标进程确实持有对应 socket inode 的 fd。`processStartToken=linux:<boot UUID>:<start ticks>` 必须与 OS 查询精确一致。btime 换算的 `processStartedAt` 仅为 Linux UTC 观测值，校时会改变它，不用于放宽后的时间容差认证。macOS 使用 proc_pidinfo/proc_pidfdinfo/proc_pidpath，精确匹配原生开始标识、UTC 开始时间和 socket。

固定 `nullus-editor-peer` 只接受 PID/clientPort/hostPort 三个数字，内部输出 Schema 2 的 PID、UTC 开始时间、OS 开始标识及 SHA256；不接受 shell、项目路径、Token 或模型参数。不根据 argv[0]、名称或 Agent 自述授权。核验前后复查进程开始标识与 socket，避免 PID 复用/中途退出。Windows helper 也补充了开始时间复查。Unix 缺少开始标识或仍为旧版 helper 时默认拒绝，升级后须重新执行 build:peer。

Host 只运行安装目录内的固定 helper，拒绝 symlink、group/world writable、setuid/setgid 或异常 owner。子进程环境仅保留必要 OS/语言变量，不转发模型凭据、NODE_OPTIONS、LD_PRELOAD、DYLD_INSERT_LIBRARIES 等无关环境。helper 不存在或执行失败返回 PeerUnverified；Host 不会自动编译、下载或代替操作员批准。

Unix 配置使用 O_NOFOLLOW 打开同一 fd 后检查 regular file、UID、0600 类模式和长度，再读内容，避免检查后另开文件的链接替换。TCP 设置 CLOEXEC；Linux 用 MSG_NOSIGNAL、macOS 用 SO_NOSIGPIPE，Host 关闭不会因 SIGPIPE 终止整个 Editor；Unix poll 不受 select 的 FD_SETSIZE 限制。

以上是进程来源核验，**不是 OS 执行沙箱**。WSL 仅作为测试环境使用，没有实现或宣称任何不可信 Build/Test Worker 的强隔离。

## 原生 helper 构建与安装

Unix 需要 C++17、CMake 以及 Linux 的 OpenSSL 开发头/库。C++ Bridge 测试另外需要完整 C++20 工具链。Node/npm 仍固定 24.14.1 / 11.11.0。

```sh
cd Tools/AI
npm ci --ignore-scripts
npm run build:peer
npm run build
```

helper 安装到 `native/bin/<platform>-<arch>/nullus-editor-peer`，不进入 Git。macOS 明确按 Node 的 x64/arm64 选择构建架构。生成器可使用单配置或多配置。

构建失败保留旧 helper。新文件先复制到同目录临时文件、设置 0755，再通过 rename 原子替换，避免运行中的 Host 看到半份程序。该行为只保证单个 helper 文件替换，不代表完整平台安装、升级或项目文件事务已经实现。Control Host 不调用这个构建脚本。

配置、配对与授权继续使用 EDITOR-BRIDGE.md 中的独立 Console。缺少 helper 的平台可以运行 Host 和 MCP 健康/Operation 服务，但拒绝 Editor 登记。

## 跨平台测试命令

```sh
cmake -S Tests/Integration/EditorAutomation -B tmp/ai-p102-cpp-tests -DCMAKE_BUILD_TYPE=Release
cmake --build tmp/ai-p102-cpp-tests --parallel 2
ctest --test-dir tmp/ai-p102-cpp-tests --output-on-failure
cd Tools/AI
npm run build:peer
npm test
```

非标准二进制目录可设置 `NULLUS_CPP_AUTH_PROBE` 和 `NULLUS_CPP_BRIDGE_PROBE`，只供测试驱动使用，不是 Host 的 Agent 参数。

CI 定义为手动或本地执行的验证入口：AI 平台契约、原生 verifier/helper、真实本地 TCP、MCP 与恢复测试通过 `npm run validate:native` 在 Windows/Ubuntu/macOS 分别执行，不把 native 夹具当作 GUI Editor。该流程仅使用 `contents:read` 权限，不使用生产密钥，也不自动触发外部发布。原先的 `.github/workflows/ai_platform.yml` 已随 CI 精简移除。

## 本次发现并修复的问题

1. **签名租约跨毫秒误拒绝**：issuedAt/expiresAt 原来分别读时钟，可能产生 3001ms 快照或 10001ms Permit。改为每份租约只采一次时钟，仍严格维持 3s/10s 上限；增加每次读钟都会递增的确定性测试，没有放宽 C++ 验证。
2. **Unix WAL 崩溃恢复权限**：在 umask 022 下，原先数据库开 WAL 后才 chmod，会留下 0644 WAL。将主文件保护前移到 PRAGMA/DDL 之前，让恢复文件从开始就是私有模式；崩溃测试强制使用 022，并在杀进程前检查模式。
3. **状态目录策略不一致**：Unix Check 路径补齐“仅允许普通文件”的规则，和 Windows 一致拒绝嵌套目录/链接。测试不再假定当前 umask 一定生成 0755 目录。
4. **锁文件误改**：此前字符串替换项目版本时连带改了 forwarded 及依赖范围；已从原始锁记录恢复真实传递依赖和校验信息，项目版本单独更新。
5. **本地配置错误资源泄漏**：端口在建 socket 前校验；原生配置测试覆盖零/超范围/浮点/字符串端口、额外字段、版本、key mismatch、非私有文件及 Unix symlink，且不输出凭据。
6. **Linux 校时后无法重连**：连续复验确认同一 PID/映像的 btime 换算结果相差 1 秒，原有 UTC 等值检查误拒绝。增加可选契约字段 processStartToken（Unix 注册必须提供），以 OS boot ID/start ticks 精确核验；不增加时间容差，不放宽签名有效期。独立真实 socket 测试覆盖 UTC 变化以及开始标识/PID/映像伪造、缺失标识的拒绝。Windows 继续使用原生创建时间。
7. **GUI 验收整图假阳性**：FPS/动画变化不能证明菜单响应。改为等待菜单局部区域展开、再恢复原像素 hash，并人工核对三种运行状态的截图；严格驱动的真实 A–E 重新通过 13/13，见 VALIDATION-P102.md。

## 执行环境与来源

WSL 原有全局 Node 22、CMake 3.16、GCC 9 没有替换。固定 Node 24.14.1、CMake 3.31.6、GCC 11.5 和依赖只放在用户专用 `.cache/nullus-ai-p102`。Node tarball 对官方 SHASUMS256 校验；编译器包来自 Ubuntu toolchain 的 Focal 包并按 Packages 元数据 SHA256 校验。

Linux 测试包为仓库副本。早期网络安装不稳定时曾使用锁定的纯 JavaScript 依赖副本；最终已另建空目录运行真实 `npm ci --ignore-scripts`，安装 98 个包、审计 99 个包，0 vulnerabilities，并使用该依赖树、CLI 构建安装的 helper 和当前源码完整通过 **100/100，0 skipped**。实际 `node:sqlite`、OS 查询、TCP、C++ 和信号都在 Linux 原生执行，没有把 Windows 可执行文件当成 Linux 验证器。新增 OS peer 检查在各平台实际使用对应 OS helper，不用空测试文件计数；不将重复复验累加为独立测试数。

最终 Linux 日志为 `tmp/ai-p102-linux-delivery-final.log`（26.797 秒），来源记录为 `tmp/ai-p102-linux-provenance.json`；Windows 完整套件为 `tmp/ai-p102-windows-delivery-final.log`（78.172 秒）。真实 Editor 报告见 VALIDATION-P102.md。保留首次安装回归及修复前复验的失败日志，未通过的轮次没有计为成功；仅测试副本中的公开进程证据诊断没有进入正式日志实现。

修复后另连续执行四轮原生生命周期复验，每轮 **15/15，0 skipped**，记录在 `tmp/ai-p102-linux-reconnect-stability-fixed.log`。这属于同一测试集的重复稳定性检查，不再加到 100 项总数。授权时间回退或未来 issuedAt 仍按严格规则拒绝，不因平台校时放宽 Grant/Permit 期限。

独立副本还触发真实 CMake configure 失败，验证 CLI 安装保留旧 helper 的执行权限和完整 SHA256（`tmp/ai-p102-linux-helper-failure.log`）。未将此单文件验证扩展宣称为平台安装器或 P3 Installation Slot。

## 性能证据

使用 [nullus-tracy-performance](../../../.agents/skills/nullus-tracy-performance/SKILL.md) 的取证方式，Tracy 客户端/工具均为 0.13.3；同一 DX12 二进制、同一可丢弃项目、Static Cache 关闭、15s 暖机、15s 采集，按 Off/On/On/Off 顺序执行。没有停止其他用户 Editor。

| 采集 | 平均帧 ms | P95 帧 ms | Editor CPU 核当量 | Private Bytes |
|---|---:|---:|---:|---:|
| 0 Off | 19.713 | 33.093 | 0.599 | 2,500,612,096 |
| 1 On | 17.911 | 30.653 | 0.611 | 1,606,742,016 |
| 2 On | 22.953 | 36.894 | 0.612 | 1,605,828,608 |
| 3 Off | 19.373 | 32.961 | 0.536 | 1,593,290,752 |

此前单样本的大内存差没有稳定复现；CPU/帧差也不足以从渲染波动中可靠归因于 Bridge。主要 CPU self 热点仍为 Grid、DX12 binding keep-alive 和渲染提交。保留了 GPU 事件以及原始 CPU self/total、帧事件 CSV，不声称已证明零开销或修复了性能问题。

产物在 `tmp/ai-p102-tracy-ab/`。该取证使用原有 profiling-enabled 验证镜像（含 Release 与部分 /Od 对象），不是新的干净 RelWithDebInfo 发布基准；不会把分析脚本默认的构建标签当成实测配置。

## 尚未验收

macOS 原生构建及 GUI Editor A–E、严格发布构建 GPU/帧开销基准仍需要相应机器/构建环境。本轮没有 macOS 执行环境，CI 尚未触发，不能虚构平台通过。Linux A–E 已通过；独立发现的场景 LightGrid 描述符验证层错误仍未修复。OS 沙箱、P3 安装封存、完整分发升级和 P1-03 仍不在本次实现内。

## 可重复验收续交付

新增统一 `npm run validate:native`、脱敏结果 reporter 和固定 CI artifact 留存。最终 Windows、Linux 均实际通过 **102/102，0 skipped**，固定向量 **9/9**；报告在 `tmp/ai-p102-native-evidence-{windows,linux}-gui-final/`。两平台测试前后源码摘要相同，均为 `354a8db5c35afb46da29f7343c4d1b990fec08520e175eb33f6dd62964424dee`。Windows/Linux 耗时分别 75.690s / 24.317s。通过数不包含单独执行的 Editor 或未执行的 macOS 测试。

跨语言签名与 Scope 测试改用同一个显式逻辑时钟签发并验证，过期/未来时间用例仍单独选择时间；生产及真实传输仍使用严格实时时钟，没有放宽有效期检查。新增 reporter 负向用例通过真实失败子进程验证敏感输出过滤和失败退出码保留。复用已有报告目录明确失败，保留原报告。

Linux UI 驱动通过可选 CMake target 和自有 Xvfb 实测 **11 项检查**：启动前拒绝共享桌面、自有窗口及 X11 ping、截图路径逃逸拒绝、无保存对话框拒绝、同标题非自有对话框拒绝、菜单区域变化/恢复、parent ptrace 单独暂停主线程、后台线程继续、正常关闭，以及主窗口隐藏后的自有 GTK No 确认。程序标记 ControlledUiProbe_NotEditor。GTK 被强制留在私有 X11 显示；仅受限保存确认使用 XTEST。窗口输入、截图、ptrace 均未作为正式 MCP 能力开放。命令与安全边界见 [VALIDATION-RUNNER.md](VALIDATION-RUNNER.md)。

为真实 Linux Editor 准备了完整独立源码副本；原 App/Linux 的旧镜像早于 Bridge，没有作为 Ready 基线。任务内增加 GCC 14.3 SDK 并验证 std::format，保持系统 GCC 原样；标准头通过 CPATH 传给 libclang，避免反射阶段错误使用系统 GCC 9。源码副本按 Linux checkout 规范化文本行尾/模式，逐文件保留原始与副本 SHA256；所有 App/Gen/Library 输出都在副本中。没有修改其他任务的 MetaParser 或引擎实现。

用户已确认当前没有 macOS 执行环境；该平台仍保留未验收状态，CI 配置没有计为实际通过。

严格截图先后定位并修复 Vulkan 字体上传缺失及 UI HLSL 颜色 location 与顶点布局不一致。新增 staging 接入复用通用上传实现；上传范围校验同时拒绝缓冲区越界/溢出。独立真实 Vulkan GPU 上传、正式 UI Shader 像素回读及 23 项上传单测已通过。保留 UI 图集未就绪时的 Degraded 判定。Linux 完整 A–E 以最新真实报告为准，macOS 仍无执行环境；场景 LightGrid 描述符的验证层诊断属于尚未解决的独立渲染限制。
