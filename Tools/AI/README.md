# Nullus AI Control — P1-02

独立 TypeScript/Node Host、可信 CLI、MCP stdio Adapter，以及可选 C++ Editor Bridge。提供正式身份、Ed25519 授权、实例绑定和七项主线程只读查询（含四项 P1-03 场景查询）；没有 Codex、模型、Shell、Build 或游戏资源写入能力。Editor 接线、配对、协议、测试及真实验收边界见 [EDITOR-BRIDGE.md](docs/EDITOR-BRIDGE.md) 和 [VALIDATION-P102.md](docs/VALIDATION-P102.md)。

固定版本：Node **24.14.1**、npm **11.11.0**、TypeScript **5.9.3**、MCP SDK **1.32.2**、Ajv **8.20.0**、MCP **2025-11-25**。Control 协议 **2.0**、组件 **0.3.2**、授权 Schema **2**、SQLite **3**。0.3.2 补齐 Unix 原生身份/私有配置与恢复路径，旧组件在握手时明确拒绝；Host、Adapter、Editor Bridge 必须使用配套版本。内置 `node:sqlite` 仍会在 stderr 提示 ExperimentalWarning，升级 Node 前须重验。

```powershell
cd D:\Code\Nullus\Tools\AI
npm.cmd ci --ignore-scripts
# 先按 EDITOR-BRIDGE.md 构建 Tests/Integration/EditorAutomation 原生测试程序。
npm.cmd test
```

测试需要允许localhost客户端连接和测试私有目录ACL/junction。受限环境若拒绝这些能力应明确失败，不以Mock替代。

## 1. 操作员初始化与启动

在可信的交互终端中操作；不要把Host状态目录授予Agent Worker：

```powershell
node dist/src/console-main.js init --state-dir .state
node dist/src/console-main.js export-trust --state-dir .state --output host-public.json
node dist/src/host-main.js --state-dir .state --port 47171
```

初始化为状态目录和文件设置当前用户私有权限，生成Host根key、独立操作员key和公开信任pin。它不会重置已有key。固定Windows ACL helper使用.NET API；不是一般命令执行工具。`.state`已被本目录Git排除，其他客户端私有目录请放在仓库之外，或明确加入本地排除。

Host前台运行，Ctrl+C正常关闭。stdout为空，JSON日志写stderr；启动者负责日志留存和轮转。Host不会下载/升级程序，也不会静默创建新信任根。

公开的`host-public.json`应由操作员安全交给客户端，保证其完整性；不能从待认证端口自动下载并信任。它不是密钥，私钥文件不得复制给其他角色。

## 2. 客户端申请注册

在客户端自己的目录创建独立凭据；下面的`C:\NullusAIClients\agent-A`只是示例路径，实际请选择本任务获准的私有目录。

```powershell
$expires = [DateTime]::UtcNow.AddHours(8).ToString('yyyy-MM-ddTHH:mm:ss.fffZ')
node dist/src/console-main.js enroll --port 47171 --trust host-public.json --credential-dir C:\NullusAIClients\agent-A --name agent-A --expires $expires
```

该命令证明持有客户端私钥，创建Pending请求，打印Approval ID和摘要，不获得任何Grant。名称不是安全身份。每个逻辑客户端使用不同目录/key；重连同一key对应同一个Principal。

操作员在另一个可信终端审批：

```powershell
node dist/src/console-main.js list --state-dir .state --port 47171
node dist/src/console-main.js review --state-dir .state --port 47171 --id <approval-id>
node dist/src/console-main.js approve --state-dir .state --port 47171 --id <approval-id>
# 拒绝使用 reject，格式相同。
```

CLI显示实际请求并要求输入精确的`APPROVE <id> <requestHash>`。只有操作员key可以调用该专用通道；`approved=true`、Agent公钥或bootstrap token均不行。CLI拒绝pipe/非TTY决定，不提供`--yes`。TTY是交互确认，真正的权限来源是独立密钥及OS保护，不是TTY本身。

批准后：

```powershell
node dist/src/console-main.js whoami --port 47171 --trust host-public.json --credential C:\NullusAIClients\agent-A\client-key.json
```

## 3. 申请精确Capability

保存请求JSON，例如`grant-request.json`：

```json
{
  "schemaVersion": 2,
  "taskId": "00000000-0000-4000-8000-000000000101",
  "scope": {
    "projectId": null,
    "workspaceId": null,
    "editorInstanceId": null,
    "sessionGeneration": null,
    "toolIds": ["operations_get"],
    "resources": [{"kind":"Operation","resourceId":"00000000-0000-4000-8000-000000000102"}],
    "permissionClass": "ReadOnly"
  },
  "effectiveAt": "2026-11-06T00:00:00.000Z",
  "expiresAt": "2026-11-06T01:00:00.000Z",
  "requestNonce": "00000000-0000-4000-8000-000000000103"
}
```

示例时间/ID必须改为实际有效时间、已有私有Operation及其Task。`null`为没有该类对象绑定，**不是任意项目通配授权**。本批次没有网络Operation提交工具，已有记录由可信内部服务写入；申请Grant不会创造资源或转移owner。

```powershell
node dist/src/console-main.js request-grant --port 47171 --trust host-public.json --credential C:\NullusAIClients\agent-A\client-key.json --request grant-request.json
# 操作员重新 review / approve 该Capability请求。
node dist/src/console-main.js get-request --port 47171 --trust host-public.json --credential C:\NullusAIClients\agent-A\client-key.json --id <approval-id>
node dist/src/console-main.js get-grant --port 47171 --trust host-public.json --credential C:\NullusAIClients\agent-A\client-key.json --id <grant-id>
```

## 4. 撤销、禁用和Permit key轮换

```powershell
node dist/src/console-main.js revoke-grant --state-dir .state --port 47171 --id <grant-id>
node dist/src/console-main.js revoke-principal --state-dir .state --port 47171 --id <principal-id>
node dist/src/console-main.js disable-principal --state-dir .state --port 47171 --id <principal-id>
node dist/src/console-main.js rotate-key --state-dir .state --port 47171
```

均需可信交互确认。撤销持久化并影响已认证连接的后续请求。Root key保持固定；轮换的是短期Permit key，旧Permit立即在Host失效。Host重启保留Principal/Grant/撤销，新epoch使旧连接/Permit失效。没有自动恢复被撤销权限的路径。

## 5. MCP stdio配置

直接启动Node，不能用`npm run adapter`污染stdout：

```json
{
  "command": "C:/Program Files/nodejs/node.exe",
  "args": [
    "D:/Code/Nullus/Tools/AI/dist/src/adapter-main.js",
    "--port", "47171",
    "--trust", "C:/NullusAIClients/host-public.json",
    "--credential", "C:/NullusAIClients/agent-A/client-key.json"
  ]
}
```

保留 7 个工具：`control_health`、`principal_get_self`、`authorization_request`、`authorization_get_request`、`authorization_get_grant`、`authorization_prepare_invocation`、`operations_get`。另增加 `editor_get_instances`、`editor_bind_instance`、`editor_get_status`、`editor_get_capabilities`、`editor_get_readiness`。没有审批、任意 scope 签发、Scene 或执行工具。

Operation查询参数：

```json
{
  "operationId": "<被查询的资源ID>",
  "grantId": "<已批准Grant ID>",
  "invocationId": "<本次调用的UUID；重试保留>",
  "idempotencyKey": "<稳定重试key>"
}
```

可选`deadline`必须为未来UTC时间。Principal和Task不从Tool参数获取；Host使用已认证连接与已批准Grant。Adapter退出不会关闭Host或删除记录。

## 旧Bootstrap迁移

默认忽略/移除`NULLUS_AI_READ_TOKEN`。如操作员需要短期迁移：Host显式指定`--bootstrap-until <UTC>`，Adapter指定`--mode bootstrap --trust <pin> --port N`并通过环境提供旧token。它**只允许health**，不能查询旧Operation、注册自己、批准或获取Grant。0.1.0客户端和Control1.0被明确拒绝，不静默降级。

## 依赖与交付边界

```text
v2 JSON Schema -> generated TS / Ajv
ControlHost -> signed connection auth -> CapabilityAuthority -> shared ControlDatabase
                                                     -> OperationStore
Console -> operator key -> dedicated methods
MCP Adapter -> client key + Host pin -> same authenticated Host
Editor Registry -> paired native process -> bounded C++ main-thread dispatcher
C++ EditorGrantVerifier -> pinned public trust + fresh signed status + TS-issued permits
```

身份授权流程见 [AUTHORIZATION.md](docs/AUTHORIZATION.md)，历史审计见 [P1A-AUDIT.md](docs/P1A-AUDIT.md)，历史验证见 [VALIDATION.md](docs/VALIDATION.md)。C++ 同样消费 `contracts/v2/verification-vectors.json`；本批验证见 [VALIDATION-P102.md](docs/VALIDATION-P102.md)。

本批次没有 Supervisor/Build Worker、Harness、模型或 Asset Pipeline。没有 OS 强沙箱；同用户恶意进程防御不在逻辑身份隔离承诺内；loopback 签名提供来源和完整性，**不提供 TLS 机密性**。Node 和其依赖只存在于 Tools/AI，Editor/Runtime 不依赖 Node。

平台补齐与交付见 [PORTABILITY-P102.md](docs/PORTABILITY-P102.md)。Unix 在可信终端执行 `npm run build:peer` 安装固定原生 helper；缺失时默认拒绝，Host 不自动构建。Linux 已执行原生协议/传输测试；macOS 代码和 CI 已落地但尚无原生执行证据。

可重复验收、CI 结果归档和 Linux UI 驱动说明见 [VALIDATION-RUNNER.md](docs/VALIDATION-RUNNER.md)。`npm run validate:native` 生成独立的阶段/测试/源码摘要报告；真实 Editor 通过 `npm run test:editor` 单独验收，Linux 使用自有 Xvfb 会话。

P1-03 组件 0.4.0 的授权、分页、生命周期 ID 与属性白名单见 [SCENE-READS.md](docs/SCENE-READS.md)，本批实际验证见 [VALIDATION-P103.md](docs/VALIDATION-P103.md)。P1-02 记录保留为历史证据。
