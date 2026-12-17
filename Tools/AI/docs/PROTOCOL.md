# 当前协议：Control 2.0 / MCP 2025-11-25

P1-A将P1-01的Control1.0升级为2.0；当前 P1-02 配套组件为 **0.3.2**，Bridge 2.0、Schema 2、SQLite 3。Host/Adapter/Editor 必须使用配套版本，不静默降级。v1原Schema和27项历史验证记录保留，但旧共享bootstrap查询不再开放。

权威契约：`contracts/v2/control.schema.json`，Schema生成TypeScript；Operation/Receipt继续使用v1JSON。未知字段、类型转换、无效Unicode/时间、超大请求、过期Deadline和不兼容组件明确拒绝。

传输仍为127.0.0.1 TCP和每行UTF-8 JSON。`hello`取得固定Host根签名challenge，`authenticate`证明客户端/操作员密钥；之后每个请求proof和每个response签名。模型不能在参数中选择Principal或批准权限。

Agent方法：

- `control_health`：无路径/私有记录信息，只披露最小连接状态，executionEnabled 始终为 false。
- `principal_get_self`：连接绑定身份及其连接数量。
- `authorization_request`：创建Pending能力审批，不授予权限。
- `authorization_get_request`、`authorization_get_grant`：只读自己的记录。
- `authorization_prepare_invocation`：精确scope检查和短期签名许可，不执行。
- `operations_get`：Grant、批准Task、resource和ledger owner共同检查。
- `editor_get_instances`、`editor_bind_instance`、`editor_get_status`、`editor_get_capabilities`、`editor_get_readiness`：只读实例发现、显式绑定和主线程查询；项目/实例/代次 Scope 与输入/输出契约见 [EDITOR-BRIDGE.md](EDITOR-BRIDGE.md)。

Console方法使用独立operator key，不通过MCP暴露。超大/洪泛请求和签名/版本错误记录结构化错误码，不记录参数、key、token或签名材料。

详细授权字段、算法、状态与迁移见 [AUTHORIZATION.md](AUTHORIZATION.md)；已实现的 C++ Gateway 验证、原生进程证据、双心跳和恢复协议见 [EDITOR-BRIDGE.md](EDITOR-BRIDGE.md)。Unix 登记必须携带 OS 可核验的 processStartToken；该字段在跨平台 Schema 中可选，Windows 继续使用原生创建时间。Grant/Permit v2 签名字节未改变。平台验收以 [VALIDATION-P102.md](VALIDATION-P102.md) 为准。
