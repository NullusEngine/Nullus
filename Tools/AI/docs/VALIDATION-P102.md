# P1-02 平台实施与验收记录（0.3.2）

2026-11-06，Windows x64 / MSVC 19.44 / Windows SDK 10.0.26100 / Node 24.14.1。配套组件版本冻结为 **0.3.2**，Control/Bridge 2.0、授权 Schema 2、Capability Manifest 1、SQLite 3。

**Windows 与 Linux 的 P1-02 真实 Editor A–E 已通过。真实 MCP → Host → C++ Editor 已运行，不以 native 夹具替代真实 Editor。macOS 无执行环境，仍未验收。没有开始 P1-03。**

## 实际测试结果

| 检查 | 结果 | 范围与证据 |
|---|---|---|
| 契约生成一致性、TypeScript build | 通过 | npm run build / check:generated |
| 完整单元、安全、传输非回归 | **102/102，0 skipped** | `tmp/ai-p102-native-evidence-windows-gui-final/summary.json`，测试 75.690 秒；前后源码摘要一致 |
| P1-01/P1-A 及签名租约回归 | **51/51** | 注册、审批、Grant、Permit、轮换、撤销、SQLite/Operation 恢复、MCP、ACL、洪泛 |
| 动态 TS→C++ / dispatcher / 私有配置 | **33/33** | TypeScript 实际签发，非 C++ 自签自验 |
| 新增 native 传输夹具 | **15/15** | OS peer 核验、五个 SDK Tool、主线程证据、隔离和恢复；明确不是 Editor |
| 独立 OS peer 证据 | **1/1** | 真实 socket 所有者、原生开始时间/标识、PID、映像伪造拒绝；不是 Editor |
| 验收报告安全 | **1/1** | 真正失败子进程保留退出码/计数，stdout/stderr、异常体与敏感标记不进入归档 |
| Ready 图形资源误判 | **1/1** | 空场景资源队列且 UI 图集未上传时为 Degraded，resourcesReady=false |
| CTest | **1/1** | 内含 v2 固定向量 **9/9**，单独执行，不重复累加为新的总测试数 |
| 真实 Windows Editor 验收 | **13/13 检查通过** | `tmp/ai-p102-real-editor-result.json`，2026-11-06T14:14:14.638Z；包含 UI 字体 Ready 判定修正 |
| 真实 GUI 交互 | 通过 | 自有 HWND 鼠标消息打开菜单，PrintWindow 截图；菜单展开/收起已目视复核 |
| Linux 原生协议/授权/传输 | **102/102，0 skipped** | `tmp/ai-p102-native-evidence-linux-gui-final/summary.json`，测试 24.317 秒；前后源码摘要与 Windows 相同 |
| Linux UI 验收驱动 | **11/11** | 自有 Xvfb、窗口/ping、截图边界、菜单区域、单主线程暂停/后台推进、正常关闭；拒绝不存在/同标题非自有对话框；真实 GTK No 返回及主窗口隐藏后关闭；ControlledUiProbe_NotEditor |
| Vulkan 上传与 UI 像素 | **CTest 2/2** | 真实上传/fence/纹理及缓冲区回读、正式 UI Shader 绘制像素；另含 UploadContext 单元 **23/23**，不重复累加 |
| Linux 真实 Editor | **13/13 检查通过** | `tmp/ai-p102-real-editor-result-linux.json`，2026-11-06T15:50:50.062Z；实际窗口、菜单、双实例、重连、正常关闭及崩溃区分 |
| macOS | 未运行 | 原生后端和 macos-14 CI 已实现；无当前执行环境，不能计为通过 |

没有 Codex、模型服务或云端凭据参与运行链路。Node 用于独立 Host/Adapter/测试驱动，Editor 不链接或调用 Node。测试只使用独立安装包及可丢弃项目，不覆盖原 App/build 二进制，不接管用户 Editor。

## 真实 A–E 矩阵

| 场景 | 已验证行为 |
|---|---|
| A 无 Editor | MCP 初始化、发现五个 Editor Tool；实例列表为空；具备正确 Scope 的查询返回 EditorUnavailable，没有虚构 Ready |
| B 一个真实 Editor | Windows TCP owner / Linux procfs 核验 PID、OS 开始标识、映像 SHA256 与独立 key 配对；显式绑定；C++ 验证 Host 实签 Grant/Permit；主线程返回真实 Ready/Manifest |
| C 两个真实 Editor | 不同 PID/instance/project 可区分，独立绑定；正常关闭一个，Host 标 Exited，旧 Binding 拒绝，另一个仍可查询 |
| D Host 重启 | Editor UI 保持运行，重新挑战/认证，原 instance 不变而 generation 增长；旧 Binding/已撤销 Grant 失效，撤销状态持久化 |
| E Bridge 禁用 | 无 Host 时启动、窗口消息响应、菜单交互、正常关闭；随后启动 Host 仍无伪造实例 |

还验证：Editor 先于 Host 启动并保持交互，Host 后启动可登记；新 Editor 进程产生新 instance；SIGKILL 崩溃与正常注销分别标 Crashed/Exited；真实会话不存在 test_write、Scene 写、Shell、Build 工具。

暂停真实 Editor 主线程约 4.2 秒时，Host 观测 main heartbeat 冻结而 transportHeartbeat 继续推进，查询返回 EditorUnresponsive；恢复后重新响应。IPC Connected 与主线程推进分别有证据，不用窗口存在或后台线程存活代替 Ready。

实际 Ready 示例来自 `EditorMainThread`，包括 projectLoaded/servicesReady/sceneLoaded/windowShown/rendererAvailable/resourcesReady=true、pendingResources=0。对应实际验收 Editor.exe SHA256：

```text
f52bacf34cea1495a57857a4a4aaad956aaaa43e338ad15e67f40947ac67d106
```

业务身份仍为 **buildId:null / buildVerification:Unverified**。本机功能通过不等于可靠的发布 Build ID、所有引擎功能验证或 P3 不可变 Installation Slot。

## 安全与隔离验证

TS→C++ 验证覆盖 Ed25519/SPKI/PKCS8/base64url、RFC8785 数值与 astral Unicode 排序、非法签名/keyId、参数 hash、Project/Editor/generation/tool/resource/operation/idempotency 错配、Grant/Permit 过期、撤销、key 轮换、重放、失联、重复/非法字段、深度与消息大小。

受控测试 handler 只在独立 native 测试构建中递增计数器。离线、排队后撤销 Principal/Grant、轮换、取消、关闭和过期均不产生副作用；队列第 9 项 QueueFull，非 owner 线程 Tick 拒绝，停止后队列清空。生产 Editor 不注册该 handler，也没有通过普通 MCP 调用任意 C++ 函数的入口。

真实 native TCP 测试拒绝未配对 key、摘要冲突、Agent key 复用和持有 key 却伪造另一个进程 PID/映像；覆盖多项目、任务权限、断线 Binding、撤销、崩溃及配对撤销的持久化。夹具固定报告 `ControlledTransportProbe_NotEditor`。原 50 项测试继续覆盖 bootstrap 不升权、私有 Operation ownership、自我审批拒绝、版本/Schema/请求洪泛与日志不泄密。

新增 transportHeartbeat/transportObservedAt 改变了严格输出契约，因此 0.3.2 明确拒绝旧 0.3.0 组件，不默许双方在握手后才因未知字段失败。Grant/Permit 的 v2 签名字节没有改变，未放宽期限、撤销或 Scope 验证。

当前只是同用户下的逻辑身份隔离与进程来源核验，**没有实现 OS 强沙箱**，不承诺抵御同账户恶意注入/调试/密钥窃取；签名 loopback 不提供 TLS 机密性。Linux procfs 后端已原生验证；macOS libproc 后端与 CI 已实现但尚无原生验收证据，不宣称 macOS 通过。

## 启动阻塞的根因与修复

上一轮“Shader 导入停留”的判断不完整。重新读取完整日志发现 StandardPBR 导入已在约 29 秒后成功，随后在 SetupUI 完成后的快捷键注册阶段崩溃。

CDB 确认第一处访问冲突位于 `Editor::RegisterPanelCommands → PanelsManager::GetPanelAs`，进一步补编译后暴露出旧 `EditorShortcutService/Registry` 构造布局的不一致。缓存 `EditorProject.lib` 与当前 Header（包括已扩展的 SceneBakingService/快捷键类型）不是同一构建集合；少量新对象与旧对象混用，导致成员偏移/未初始化容器错误。

处理方式为在独立验证目录中重编译所有直接依赖 Editor 布局的入口/Context/Editor/InputCommands/Baking 及完整 Shortcuts 对象，再链接；没有编辑用户正在修改的烘焙、输入或插件源码。CDB 随后观察到场景恢复和首帧正常推进，最终真实 MCP A–E 全部通过。`tmp/ai-p102-cdb-startup.log` 留有诊断栈。

根 CMake 会向源码 App/Gen/Library 部署，因此本轮不直接构建会覆盖原 App 的完整目标。验证包位于 `tmp/ai-p102-editor-build/install`：冻结缓存库/DLL/资源并对必要源码副本构建，保留编译响应文件及源/二进制 SHA256。它是可信的本地增量测试包，**不是 clean 全仓重建**；使用它只证明 P1-02 已执行的功能，不证明其他正在开发的引擎功能。

来源记录：`baseline.json`、`abi-sources.json`、`final-provenance.json`；任务起始 HEAD `80d4ed0e7f7cdfe3a087893e21433bf0647226af`，实际仍有其他任务脏修改，不能把 HEAD 当成完整测试源码版本。共记录 19 个源码副本、响应文件和 27 个 EXE/DLL。

## GUI 证据与测试驱动边界

最终 Windows 截图保留于 `tmp/ai-p102-ui/nullus-ai-test-LwLiJu/`，分别为 enabled、host-absent、disabled 的 before/menu/after。三种状态的菜单展开与收起截图均已逐一目视复核，来自运行中的 DX12 Editor。

本轮截图复核发现早期驱动的整图比较可能被 FPS/渲染变化误满足，且 Escape 后的抓图不保证菜单已收起。已改为只比较固定菜单区域（x=8、y=36、290×120）：点击 File 后等待该区域变化，点击自有菜单栏空白处后等待该区域精确恢复到 before；report 保存三份区域 SHA256。不会因其他区域动画或帧率文字变化通过。最终 A–E 已按该断言重新运行；早期宽松断言的结果不再作为本次 GUI 通过依据。

验收驱动不捕获其他前台应用：固定 PID/映像校验后，只向该 Editor HWND 发送鼠标/键盘消息，用 PrintWindow 读取其客户区。主线程暂停也仅对自有测试进程执行，并在 finally 恢复。正常关闭使用 WM_CLOSE，仅对可丢弃场景选择 No/Discard。所有测试进程已清理。

此驱动不在 MCP/Host 工具中暴露，也不等价于完整硬件输入设备、所有 Editor 面板或用户项目交互回归。此前前台激活受限时脚本明确失败，没有截图/点击其他应用后冒充验收。

另已对独立 helper 安装执行真实 CMake configure 失败测试，旧可执行文件仍可执行且 SHA256 不变（`tmp/ai-p102-linux-helper-failure.log`）；这是单文件安装失败保障，不是完整平台升级回滚。独立测试包的 27 个 PE 模块导入检查无缺失符号或未解析 DLL，记录在 `tmp/ai-p102-editor-build/import-check-final.json`。

## 历史初验性能样本（0.3.1）

本节保留早期单次样本，不作为 0.3.2 的精确性能结果。续交付已完成同项目 Off/On/On/Off Tracy 对照，trace/CSV 与解释见 PORTABILITY-P102.md。

最终同步 SQLite 小规模测试 128 次 ledger 写入/查询 + Grant 校验：**110ms，P95 1.108ms**，SQLite 3.51.2，未更换数据库层。

真实空场景样本：冷启动到 MCP Ready **31.349s**（包含内置 Shader 首次导入）；另两次热启动的窗口可响应时间：启用 Bridge、Host 尚未启动 **4.400s**，禁用 Bridge **3.432s**。

| 进程采样 | 启用 Bridge | 禁用 Bridge |
|---|---:|---:|
| 采样墙钟时间 | 3.611s | 3.876s |
| Editor CPU 时间增量 | 2.516s | 2.109s |
| 平均逻辑核当量 | 0.697 | 0.544 |
| Private Bytes | 2,948,448,256 | 1,793,568,768 |

这是一轮不同可丢弃项目的观测，并受后台 C# 准备、渲染吞吐、缓存和验证包部分 `/Od` 编译对象影响，**不能将差值直接归因于 Bridge，也不能宣称性能影响为零**。尚无严格控制的多轮帧耗时/GPU/内存开销基准。禁用时不创建 Bridge 线程或帧回调；启用时主线程遍历预算 500µs、最多 4 项，但单个短 handler/密码验证不可被硬抢占。

## 交付文件与调用关系

```text
MCP Client → stdio Adapter → signed Control Host
  → Principal/Approval/Grant/Permit/Operation Store
  → explicit project/instance/generation Registry + Binding
  ← authenticated outbound C++ Editor poll
  → C++ verifier → bounded inbox → existing Editor PreUpdate
```

新增 C++：`Project/Editor/Automation/AutomationProtocol.{h,cpp}`、`EditorRequestDispatcher.{h,cpp}`、`EditorAiBridge.{h,cpp}`、`EditorAutomationModule.{h,cpp}`、`CoreHash.cpp`；成熟密码依赖为 `ThirdParty/monocypher/*`。现有 C++ 仅改 Editor.{h,cpp} 生命周期及叶级 Editor/CMakeLists，保留所有其他脏源码。

本轮续交付新增 `EditorReadiness.h`、开发验收脚本 `scripts/{validate-native,validation-reporter}.mjs`、`tests/{readiness,validation-reporter}.test.ts` 及受控 reporter fixture。Linux UI 驱动为 `tests/linux-editor-process.ts`、`tests/linux-editor-ui-check.ts`、`Tests/Integration/EditorAutomation/linux-editor-ui.py`、`X11UiProbe.c`，通过原独立 CMake 的显式可选 target 构建。原真实 Editor 驱动新增 Linux 分支、路径大小写规则和黑屏失败诊断，未增加正式 MCP 工具。

新增 Node：`editor-registry.ts`、`peer-attestation.ts`、固定 `attest-editor.ps1`。修改 Host/Authority/Connection/Console/Adapter/Database/Version/private-files 与 generated contracts，补齐配对、v3 migration、双心跳和 0.3.2 兼容拒绝。Windows 目录 ACL 合并为一次固定 helper 调用，仍逐项校验 owner/ACL/link/目录，不改变授权规则。

新增测试：`cpp-authorization.test.ts`、`editor-bridge.test.ts`、`real-editor-e2e.ts`、`editor-ui-helper.ts`；原 contracts/MCP/migration 断言随版本/工具数更新。C++ 独立测试及 Windows 自有窗口驱动位于 Tests/Integration/EditorAutomation。完整 Schema/接口、启动、配对/撤销和测试命令见 [EDITOR-BRIDGE.md](EDITOR-BRIDGE.md) 与 README。

平台续交付还新增 `Tools/AI/contracts/native/NativeProcessEvidence.h`、`native/{editor-peer.cpp,CMakeLists.txt}`、`scripts/build-native-peer.mjs`、`tests/native-configuration.test.ts`、`tests/peer-attestation.test.ts` 和 `.github/workflows/ai_platform.yml`；调整原生 CMake、peer-attestation、Unix 私有状态目录、数据库恢复文件权限和签名租约。新增真实 OS socket 检查在 Windows 使用固定 PowerShell helper，Linux/macOS 使用固定原生 helper，不用无测试的平台文件计数。

## 冻结与后续边界

本批基础接口已以 0.3.2 配套版本冻结，Windows A–E 不再阻塞本批验收。未来 P1-03 应保留 102 项回归、固定向量和真实 A–E，再为具体 read tool 增加资源 ID/expected revision/主线程与 Ready 条件，不能直接开放写入。

sceneLoaded 当前表示 SceneManager 已有当前场景，resourcesReady 表示当前快照无 pending/blocking；终态资源失败不在该快照中。未来 Scene/截图工具仍需补齐目标场景及资源失败/版本诊断，本批没有此类 capability。

尚未完成 macOS 原生及 GUI 验收。Linux 的 P1-02 A–E 已通过，完整场景渲染的 Vulkan 验证层错误仍单独保留。尚未实现 OS 沙箱、不变安装封存、根信任自动轮换、完整分发升级、Scene/Component/Asset 写入、Harness/模型/Build Runner/Supervisor/Runtime AI。没有自动进入 P1-03。

## Linux 真实基线与图形修复

在原有 Ubuntu 20.04 WSL2 内完整构建了包含 Bridge 的独立 Linux Editor。源码副本、App/Gen/Library 和 GCC 14.3 SDK 都在 `.cache/nullus-ai-p102`；未覆盖原仓库 App/Linux 的旧镜像。已检查 ELF 依赖，未发现缺失动态库，Editor 无 Node/Python 动态依赖。来源记录为 `tmp/ai-p102-linux-editor-provenance.json`，覆盖 28 个安装二进制和完整源码副本 manifest。

真实 SDK → Adapter → Host → Linux C++ Editor 已完成发现、显式绑定、Readiness/Capability 查询及主线程 Grant/Permit 验证。图形测试使用私有 Xvfb、llvmpipe Vulkan 1.1 和实际 DXC 1.7；不是 TransportProbe 或 UI 夹具。

严格 UI 验收曾捕获全黑窗口。首先，`CreateUploadContextForRhiDevice` 的 Vulkan 路径落入只校验请求的 DefaultUploadContext，导致字体图集未上传。本轮用 CPUToGPU staging buffer 接入现有 BackendUploadContext，复用其拷贝、屏障及 frame retirement，没有新增上传框架。GPU 负向测试还发现通用缓冲区上传遗漏目标范围检查，现使用减法检查越界和整数溢出，并在录制前拒绝。

字体图集成功上传后窗口仍黑，继续定位到正式 UI HLSL 的颜色输入 location=3，而生产顶点布局 location=2。仅将 SPIR-V 颜色输入对齐为 2，DX12 分支未改。实际 Linux Editor 已恢复菜单、面板和 Scene View；独立 GPU 测试编译正式 HLSL，使用同一顶点布局绘制并回读已知 RGBA 像素，验证此修复。测试与命令位于 `Tests/GPU/VulkanUpload`，日志为 `tmp/ai-p102-linux-upload-test.log`。

`EditorReadiness.h` 的主线程 UI 图集检查继续保留；图集未上传仍为 `Degraded / UiFontAtlasUnavailable`。该 Ready 状态不代表所有 Vulkan 场景正确：独立开启验证层的场景诊断仍报告 LightGrid 描述符布局不匹配/未绑定 set，原始日志路径、SHA256 和失败行已单独保存在 `tmp/ai-p102-vulkan-scene-validation-failure.json`。本轮没有扩大为完整场景渲染修复，也没有把 GUI 功能检查称为 Vulkan 验证层全通过。

真实 A–E 的冷启动阶段改为每秒轮询，避免长时间导入耗尽 Host 的连接 replay budget；服务端限流未放宽。软件 Vulkan 的本次复验设置 `LP_NUM_THREADS=4`。保存确认仅匹配测试 Editor 的直接 zenity 子进程、精确 argv、UID、开始标识和指定窗口标题，再在可丢弃场景的固定三按钮布局选择 No，并留存点击前截图。驱动强制 GDK_BACKEND=x11，防止 GTK 因 WSLg 默认 Wayland socket 离开私有 Xvfb；GTK No 按钮使用受限 XTEST，Editor 菜单仍使用自有窗口消息。正向夹具隐藏主窗口后验证实际 No 输出及退出码 0，不能将此当作真实 Editor 验收。没有通用桌面输入或 MCP 审批入口。用户确认没有 macOS 执行环境，该平台保持未验收。

## 0.3.2 续交付

Linux 最终真实报告为 `tmp/ai-p102-real-editor-result-linux.json`，**13/13**，记录时间 2026-11-06T15:50:50.062Z。本轮复用了本任务既有可丢弃项目的缓存，报告明确标记 ReusedOwnedFixture；Host 状态、Principal、配对、Grant 与 Binding 每次重新创建，项目有独占锁，非冷启动性能测试。启用、Host 尚未启动、禁用 Bridge 的菜单展开/收起截图在 `tmp/ai-p102-ui/nullus-ai-test-NQ67Po/`，六张 menu/after 已逐一目视复核。三个真实关闭流程均核验了自有 GTK 保存确认并以退出码 0 结束；另一个 SIGKILL 是预定的崩溃用例。

最终 Windows/Linux 原生报告均为 102/102、0 skipped，固定向量 9/9；前后源码摘要同为 `354a8db5c35afb46da29f7343c4d1b990fec08520e175eb33f6dd62964424dee`。这份摘要覆盖协议、授权、原生 Bridge/helper 与验收驱动源码；RHI 安装来源另由 Linux Editor provenance 记录。新增 RHI/GPU 修复实际在 Linux 验证；Windows 102 项为本轮原生协议回归，Windows GUI 13/13 保留先前独立镜像的结果，不作为本轮 Windows RHI 重建证据。

本轮另修改四处引擎/单测源码：`App/Assets/Engine/Shaders/RHIUiOverlay.hlsl`、`Runtime/Rendering/RHI/Backends/RHIDeviceFactory.cpp`、`Runtime/Rendering/RHI/Utils/UploadContext/UploadContext.cpp`、`Tests/Unit/Rendering/RHI/UploadContextTests.cpp`；新增独立 `Tests/GPU/VulkanUpload/{CMakeLists.txt,UploadIntegration.cpp,README.md}`。验证驱动调整 `linux-editor-process.ts`、`linux-editor-ui-check.ts`、`real-editor-e2e.ts`、`Tests/Integration/EditorAutomation/{linux-editor-ui.py,X11UiProbe.c}`。未修改其他任务的已有脏文件、原安装包或用户 Editor 进程。公共协议版本和 MCP 工具范围保持 0.3.2 / Control-Bridge 2.0。

共享纯 C++ OS 证据头位于 `Tools/AI/contracts/native`；Unix 固定原生 helper 在 `Tools/AI/native`，可脱离 Editor 源码目录构建。补齐配置权限、SIGPIPE/CLOEXEC、Unix poll、私有目录一致性、单时钟签名租约和 SQLite WAL 权限前置，并恢复被误改的传递依赖锁记录。连续复验还发现 Linux 校时会改变 btime 换算的 UTC 开始时间，已增加精确 OS 开始标识和独立真实 socket 回归，未采用时间容差绕过。新测试和实际平台边界见 [PORTABILITY-P102.md](PORTABILITY-P102.md)，CI 文件已添加但尚未触发。没有进入 P1-03。
