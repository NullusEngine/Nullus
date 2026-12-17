# P1-02 Editor Bridge 协议与使用

本批次提供真实 C++ 接线、可信本地传输、实例登记、主线程只读查询和 C++ 授权验证。完成情况及真实 Editor 验收必须以 [VALIDATION-P102.md](VALIDATION-P102.md) 为准。原生 TransportProbe 是测试进程，不是 Editor，也不能证明真实 Editor 集成通过。

## 边界与源码审计

Editor/Runtime 不链接 Node、MCP SDK、模型 SDK 或 Codex。Node 只用于独立 Host、Console、Adapter 和测试。没有 Scene、Selection、Reflection、AssetDB 工具、游戏资源写入、源码构建、Supervisor、Harness、模型调用或 Runtime AI。

现有 Application、Main 以及其他任务的脏源码不由本次修改。接线使用 `Editor` 构造末尾、现有 `PreUpdate` 帧泵、析构开始三个位置；Context 内部服务销毁前先停止 Bridge。没有另建 TaskGraph/JobSystem。构建仅增加叶级 Editor 的静态 Ed25519 库和 Windows 系统库依赖。

项目身份复用 `Debug::ComputeProjectId` 的现有规范路径哈希，不新建项目数据库。Context 的项目路径为 const，切换项目需要重建对应 Editor/Context；旧连接会失效，新的项目还必须满足配对及 Grant Scope。

启动窗口出现不表示 Ready。现有资源门限可能 degraded-open；本模块读取主线程资源快照，保留 Loading、Degraded 与资源就绪的区别。

```mermaid
flowchart TD
  A[MCP Client] --> B[stdio Adapter]
  B --> C[Control Host: Principal + Grant + Permit]
  O[独立操作员 Console] --> C
  C --> R[Editor Registry / 显式 Binding]
  E[C++ Bridge: 预配 Host 公钥 + 独立客户端密钥] -->|主动连接 / 签名 JSONL| R
  E --> Q[有界 Inbox / 撤销复核]
  Q --> P[现有 Editor PreUpdate 主线程]
```

## 固定版本与兼容

组件 **0.3.2**；Control/Bridge 协议 **2.0**；授权 Schema **2**；Capability Manifest **1**；SQLite **3**。Node **24.14.1**、npm **11.11.0**、TS **5.9.3**、MCP SDK **1.32.2**、MCP **2025-11-25**、Ajv **8.20.0** 保持锁定。C++ 使用未修改的 **Monocypher 4.0.2 optional Ed25519/SHA512**，不是基础库的 BLAKE2b EdDSA；许可证及源文件校验值位于 `ThirdParty/monocypher/README.md`。

现有 v1 Operation 及 v2 Grant/Permit 签名字节不变。新增 `EditorIdentityV2`，旧 v1 EditorIdentity 不作为真实 Bridge 注册请求接受。定义来自 `contracts/v2/control.schema.json`，TS 自动生成；未知字段、错误类型、不兼容版本明确拒绝。0.3.2 的 HostObservation 新增 transportHeartbeat/transportObservedAt，0.3.1 及更旧组件必须与配套 Host/Adapter/Editor 一起升级，不静默降级。本轮以 0.3.2 冻结该基础契约。

## 启用、配对与禁用

先按 README 建立 Host、操作员和 Agent Principal。操作员使用可信本地终端，为 Editor 创建独立凭据；不得使用 Agent 私钥、Host 私钥或 bootstrap token。以下从 `Tools/AI` 执行，示例目录须替换为实际私有目录。

```powershell
$expires = [DateTime]::UtcNow.AddHours(8).ToString('yyyy-MM-ddTHH:mm:ss.fffZ')
node dist/src/console-main.js prepare-editor --port 47171 --trust host-public.json --output .state-editor --image D:\TrustedEditor\Editor.exe --project-id <ComputeProjectId> --expires $expires
node dist/src/console-main.js pair-editor --state-dir .state --port 47171 --request .state-editor/pair-spec.json
```

`prepare-editor` 只生成私有 config、客户端 key 与审核 spec，不批准任何权限。Project ID 应来自现有 Debug workspace 的项目身份；不要用 PID、项目名称或路径字符串替代它。pair spec 显示实际 key、项目、workspace、映像 SHA256 和期限，Console 要求输入绑定整个摘要的精确确认。摘要变化必须重新审查。普通 Agent/MCP 通道不能配对、撤销配对或签发权限。

```powershell
$env:NULLUS_EDITOR_BRIDGE_CONFIG = (Resolve-Path .state-editor/bridge-config.json).Path
& D:\TrustedEditor\Editor.exe D:\ScratchProject\ScratchProject.nullus
# 完全禁用：启动 Editor 前移除该变量。
Remove-Item Env:NULLUS_EDITOR_BRIDGE_CONFIG
```

配置包含 schemaVersion、固定 loopback port、HostTrust、Editor 自己的 ClientCredential。Editor 在 Windows 检查配置所有者和受保护 DACL；仅当前用户、SYSTEM、Administrators 可有访问规则。Unix 通过同一 fd 检查 UID/私有模式，拒绝符号链接。配置不能放进项目、插件或公开仓库。默认不生成 config；变量缺失时不创建模块、线程、IPC 或帧回调。

```powershell
node dist/src/console-main.js revoke-editor --state-dir .state --port 47171 --request .state-editor/pair-spec.json
```

撤销配对立即停止该 key 的后续注册/轮询/调用，并持久化。升级了 Editor.exe 后映像哈希变化，需要新的明确配对。无需 Editor 存在即可使用 Console。

## 传输、身份与实例

沿用 **127.0.0.1 IPv4 TCP + UTF-8 JSONL**，不监听 `0.0.0.0`，不接受远程地址。Editor 主动连接 Host；不开放可由 Agent 任意指定的 Editor 监听端口。

`hello -> Host 根签名 challenge -> editor role 私钥 proof -> 每帧 request proof -> Host 根签名 response`。随机 clientNonce、Host epoch、connectionNonce、session/request ID 和 deadline 防止复用旧连接。签名字节为 `UTF8("Nullus-AI/" + domain + "/v2\n" + RFC8785(payload))`；公钥 SPKI DER、私钥 PKCS8 DER、签名均按 v2 base64url 规范。

生产 Windows 注册会通过固定 OS helper 查询 TCP 四元组的真实 owning PID、进程开始时间和磁盘映像 SHA256，然后与预配 spec 及注册身份比对。持有 key 不足以把自己的 Node 连接声明为另一个 Editor PID。名称、路径、自述 Build ID 或 loopback 连接本身均不授予信任。Helper 不接收 shell/脚本/路径参数。

这提供本地来源核验和逻辑角色隔离，**不是 OS 沙箱**，也不保证抵御同账户恶意进程、注入、调试器或可被篡改的整个 DLL/资源安装包。签名 TCP 不提供 TLS 机密性。Linux/macOS 使用固定原生 helper（procfs/libproc + 系统 SHA256）；缺失、不安全或核验失败均拒绝。Linux 已执行原生协议/传输验证；macOS 尚无原生验收证据，详见 PORTABILITY-P102.md。

真实 identity 包括 instanceId、sessionGeneration、projectId、workspaceId、buildId、buildVerification、processId、processStartedAt、imageHash、capabilityVersion、bridgeProtocolVersion、launchNonce；另有可选 processStartToken，Unix 注册必须提供 OS 可核验的值。Linux 为 `linux:<boot UUID>:<start ticks>`，macOS 为 `darwin:<native start microseconds>`。Linux 的 UTC 开始时间为观测信息，校时后仍以精确原生标识认证；Windows 保留精确原生创建时间核验，不需要该字段。每个新进程使用随机实例 UUID/nonce，PID 不是唯一身份。同进程重建和每次重连提升 generation。workspaceId 当前为 null（不等于任意 workspace）；**buildId=null / buildVerification=Unverified**。映像核验不等于可靠 Build ID 或 P3 不可变安装封存。

内部方法：`editor_register`、`editor_poll`、`editor_recheck`、`editor_complete`、`editor_unregister`。该角色不能调用 Agent/Console 方法。消息上限 64 KiB、深度 32、重复 JSON key 拒绝、速率预算、发送预算和 deadline 均受限。每次 poll 最多 4 个命令、命令合计最多 24 KiB。网络等待可取消，重试间隔 500ms；正常轮询约 100ms。Editor 签名帧有效期最多 10 秒，过期 request ID 可安全逐出，避免连续心跳在 1024 帧后强制换代；旧帧仍被 deadline 拒绝。

## Grant、Binding 与执行复核

发现需要 `ReadOnly` Grant：显式 projectId，resource=`{kind:EditorProject,resourceId:projectId}`，Editor instance/generation 为 null。仅返回该项目/workspace 的最小 HostObservation，不含项目路径或窗口名称。绑定及三个查询需要另一个精确 Grant：resource=`EditorInstance`，明确 instanceId、generation、projectId、workspaceId、toolIds。不能自动选择最近的 Editor。

Binding 是 Host 临时 ID，绑定已认证 Agent connectionNonce + Grant + 实例/代次。断线、Host 重启、Editor 重连、项目不符或配对撤销使旧 Binding 无效。Task/Principal 来自认证连接和持久化 Grant，不从客户端声明获取。

Host 签发实际 Permit，命令携带完整 Grant/Permit、权威 VerificationTarget、规范化参数和 deadline。C++ 验证根签名、轮换许可 key、Grant/Permit scope 一致、Task/Operation/Idempotency、项目/实例/代次、参数 hash、期限、policy、撤销 sequence 及重放。

网络线程只操作不可变 JSON/ID，不访问 Editor 或 Scene。预检后的命令进入最多 **8** 项的 inbox。现有 `PreUpdate` 主线程先复核并发起异步在线 recheck；网络线程取得新的、随机 challenge 绑定的根签名撤销快照后，主线程在实际执行点再次验证。每次 Tick 最多 4 项，遍历预算 500 微秒；单个短 handler/密码验证不可被强行抢占，这不是硬实时上限。主线程不等待 IPC。关闭/断线清空队列，错误、过期或资源身份变化不得执行。

快照最多 **3秒**、Permit 最多 **10秒**。Host 在排队、送达、recheck、完成时都检查权限。在线 recheck 与执行间仍有短租约竞态，不能宣称全局即时撤销。未来写工具保持关闭；不得凭旧 Grant 离线执行。受控 `test_write` 仅在独立 native 测试构建的 `NULLUS_AUTOMATION_TESTING` 下可安装，生产 Editor 没有注册入口。

同一在途 Permit 的重复查询合并；执行后重复许可由 C++ replay ledger 拒绝，不重复副作用。新的实时读应使用新的 invocationId/idempotencyKey。查询尚不是新的业务 Operation kind；P1-A Operation Store 的持久化和 ownership 保持原状。Host 崩溃会中断临时只读 delivery，不擅自恢复执行。

Permit key 轮换通过固定根签名状态发布，旧 key/sequence 被拒绝；Host 重启产生新 epoch，并保留配对及 Grant 撤销。根信任轮换须由操作员重新配置，不能从网络自动信任新根；本次不提供静默根轮换。

## Ready 与生命周期

主线程实际递增 heartbeat；IPC 线程只能复制，不能制造推进。登记后尚无首个 heartbeat 的前 2 秒标 Connected；超过 2 秒仍无推进标 Unresponsive，即便 IPC 仍连通。transportHeartbeat 由 Host 在接受合法、已认证的 editor_poll 时独立递增，transportObservedAt 是其接收时间，两者不代表主线程执行。实机测试暂停真实主线程约 4.2 秒，验证 main heartbeat 冻结而 transport heartbeat 继续增长。查询超时清除 delivery；重连必须重新绑定。

`Starting/Connected/Loading/Ready/Degraded/Stopping/Exited/Crashed/Unresponsive/Disconnected` 为协议状态集合。实际就绪报告分开列出 projectLoaded、servicesReady、sceneLoaded、rendererAvailable、resourcesReady、windowShown、pendingResources 和 reasons。只有项目/基础服务/场景/窗口与资源均满足时报告 Ready；渲染不可用或资源 degraded-open 报告 Degraded。状态/能力查询本身只要求主线程可用，不要求 Scene/渲染 Ready；本次没有 screenshot 或写能力。

优雅退出先 Stop/拒绝队列，尽力发送 unregister，再关闭 socket/join transport，最后才销毁 Editor 服务。崩溃通过登记进程消失确定；单纯 socket 断开标 Disconnected，不伪造 Crashed。HostObservation 表示 Host 的时效观测，三个真实只读 Handler 的成功结果必须标记 EditorMainThread。

## MCP 与输出契约

保留原 7 个工具，新增且仅新增以下 5 个。输入/输出 JSON Schema 在 `tools/list` 提供；所有输入拒绝 Principal、approved、command、原生函数或 Scene 路径等额外字段。

| Tool | 输入定义 | 成功输出定义 |
|---|---|---|
| editor_get_instances | EditorDiscoveryInput | EditorDiscoveryReply |
| editor_bind_instance | EditorBindInput | EditorBindingReply |
| editor_get_status | EditorQueryInput | EditorStatusReply |
| editor_get_capabilities | EditorQueryInput | EditorCapabilitiesReply |
| editor_get_readiness | EditorQueryInput | EditorStatusReply |

共同参数为 grantId、invocationId、idempotencyKey，可选 deadline。发现额外带 projectId；绑定带 instanceId/sessionGeneration；查询还须带 bindingId。成功包装 `{ok:true,result:{schemaVersion:2,kind:EditorReply,data:...}}`；失败为 `{ok:false,error:{code,message,retryable,correlationId}}`。无 Editor、主线程不推进、代次失效、队列满分别返回 EditorUnavailable、EditorUnresponsive、EditorBindingInvalid、QueueFull。stdout 仍只输出 MCP 帧，日志写 stderr。

## SQLite 与恢复

保留原同步 node:sqlite、单连接事务和 WAL/FULL。v0/v1/v2 顺序迁移至 v3，新增：

```sql
CREATE TABLE editor_pairings (
  public_key TEXT PRIMARY KEY,
  document TEXT NOT NULL,
  revoked INTEGER NOT NULL CHECK(revoked IN (0,1))
);
PRAGMA user_version=3;
```

迁移与结构验证在同一事务中；原 Principal、Approval、Grant、Permit、Operation/Receipt 不删除。Registry、Binding、inbox 是有界临时连接状态，Host 重启后由 Editor 重新认证登记。没有添加业务 DAG、远程服务或自动部署/重启。

## 构建、测试与下一步

```powershell
cd D:\Code\Nullus
cmake -S Tests/Integration/EditorAutomation -B tmp/ai-p102-cpp-tests -G "Visual Studio 17 2022" -A x64
cmake --build tmp/ai-p102-cpp-tests --config Release --parallel 2
ctest --test-dir tmp/ai-p102-cpp-tests -C Release --output-on-failure
cd Tools/AI
npm.cmd test
# 需要独立、可信且兼容 Bridge 的真实 Editor：
$env:NULLUS_REAL_EDITOR = 'D:\TrustedEditor\Editor.exe'
node dist/tests/real-editor-e2e.js
```

默认 `npm test` 包括原 P1-01/P1-A 非回归、真实 TS→C++ 授权以及原生传输夹具，必须先构建 native 测试程序。夹具从不冒充 Editor。真实 E2E 独立执行，不用 Mock 填补失败。跨平台 verifier 可指定 NULLUS_CPP_AUTH_PROBE；生产 OS peer 后端和真实 GUI 测试另列验收。

当前 Windows 已完成真实 A–E，结果、截图和基线来源见 VALIDATION-P102.md；测试 UI helper 只操作本 runner 启动且映像路径匹配的 Editor，使用其 HWND 输入和 PrintWindow，不通过 MCP 暴露。它不是通用 UI/脚本执行能力。

P1-03 前置条件：维持冻结的 0.3.2 配套版本、102 项回归、C++ 固定向量及真实 A–E；后续具体 read tool 另行明确资源版本/主线程/就绪条件；写入仍需独立 Gate、文档/Undo/expected revision 和执行前授权设计，不能因本批次已有 Permit 就直接开放。本轮停止于 P1-02。

平台构建、独立 helper 安装、0.3.2 修复及 CI 覆盖见 [PORTABILITY-P102.md](PORTABILITY-P102.md)。共享 OS 证据头位于 contracts/native，是纯 C++ 代码，不形成 Editor 对 Node.js/SDK 的依赖。

Ready 的资源条件同时检查主线程 UI 图集上传状态。场景 pending 队列为空但图集不可用时，状态为 Degraded，reasons 包含 UiFontAtlasUnavailable。状态/能力查询仍仅要求实际主线程推进，不因该降级开放截图或写工具。Linux 真实 GUI 目前受 Vulkan 上传后端缺失阻塞，见 VALIDATION-P102.md。
