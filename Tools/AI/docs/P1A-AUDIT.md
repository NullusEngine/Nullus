# P1-01 审计与 P1-A 变更边界

开始本批次时 HEAD：`80d4ed0e7f7cdfe3a087893e21433bf0647226af`。`Tools/AI/` 是上一批留下的未跟踪目录，已先保留本地基线副本再修改；其他工作区文件不属于本批次。

## 审计确认保留的能力

- P1-01 没有引擎、Shell、构建或付费执行器，MCP stdout/stderr 分离。
- Operation/Receipt 共事务提交，幂等按 owner/task/key 划分，SQLite WAL/FULL 及独占连接继续保留。
- Schema 大小/深度/Deadline、版本拒绝和崩溃标记不自动重放均保留。

## 必要修复

| P1-01 实际情况 | P1-A 处理 |
|---|---|
| 多客户端共享 bootstrap owner，能查该 owner 的 Operation | bootstrap 默认关闭；显式限时启用时只能 health。正式查询需要 Principal + Task/资源 Grant + ledger owner 匹配 |
| TCP 成功和组件字符串不能证明 Host 身份 | 操作员预置 HostTrust；Ed25519 签名 challenge 和每个 response，校验 issuer/epoch/client nonce/session |
| 握手会向端口发送只读 token 原文 | 改为标准 HMAC-SHA256 proof，绑定完整随机挑战；令牌不在网络中传送 |
| 已认证后普通帧没有完整性/重放保护 | 正式客户端每帧 Ed25519 proof，绑定挑战、method、params、context；请求ID去重和连接/全局速率预算 |
| Windows 没有真正验证状态 ACL，POSIX 仅最终文件 chmod | 显式本地初始化目录；Windows 当前用户/SYSTEM DACL和owner检查；POSIX owner/0700/0600检查；链接拒绝 |
| canonical JSON 接受孤立 UTF-16 surrogate | 按 RFC 8785/I-JSON 约束拒绝无效Unicode，增加标准数值/排序和 RFC 8032 向量 |
| 只有 SQLite v1 初始化，无迁移 | 单个 ControlDatabase 连接承载 v1→v2 事务迁移、授权和ledger；失败DDL回滚；未知版本拒绝 |

## 收敛的实现

Principal Registry、Approval、Grant Store和Capability Authority在一个 `CapabilityAuthority` 服务内共享事务，没有拆成互相调用的空服务。不同信任入口由 ControlHost 的认证连接分派；即使Agent指定`console_decide`，没有操作员密钥也不会进入该分支。

`issueGrant(approvalId)`只返回已经在SQLite中通过可信审批、原子签发的Grant，不接受客户端提供的`approved=true`或自制ApprovedRequest。`decide()`事务同时写入审批结果、Principal/Grant和安全审计事件。

生产Host只注册`operations_get`的ReadOnly工具策略。写许可只在测试里通过显式传入的`test_write`策略和测试Handler验证；生产CLI/MCP没有测试Handler、Scene、Build或任意执行路由。

## 兼容和未完成边界

- Control协议升级为2.0，组件0.2.0，新增`contracts/v2`。v1原文件保留用于追踪；Operation/Receipt仍保持Schema 1。
- Node 24.14.1、npm11.11.0及SDK依赖不变。本轮不安装新依赖、不更换SQLite层。
- 主机/客户端密钥是本工具自己生成的专用凭据，不读取用户API/Git/模型凭据。
- 本批次提供TS参考`EditorGrantVerifier`及规范向量，没有C++ Bridge或真实Editor验签集成。
- 同OS用户的不同客户端只有逻辑身份隔离。TTY、客户端名称、程序路径、ACL helper、loopback均不能抵御同用户完全恶意进程。强隔离Worker/VM尚未实现。
- IPC为签名完整性/来源认证，不是TLS，不承诺对本机有权抓包的攻击者隐藏普通参数内容。
- 对已经接受的外部副作用不承诺exactly-once。当前受控测试Handler只验证同SQLite事务的有界同步副作用与receipt。
