# P1-A 身份、审批与许可协议

## 授权流程

```mermaid
sequenceDiagram
    participant A as 客户端/Adapter
    participant H as Control Host
    participant O as 独立操作员Console
    participant D as SQLite
    A->>H: hello(component, clientNonce)
    H-->>A: 已固定Host公钥签名的challenge
    A->>H: Ed25519 key possession + EnrollmentSpec
    H->>D: Pending审批 + 请求摘要
    O->>H: 操作员密钥认证，review
    O->>O: 终端显示客户端/任务/范围/时间，精确确认摘要
    O->>H: signed approve(id, hash, revision)
    H->>D: 事务写Approved + Principal
    A->>H: 用自己的密钥重新认证
    A->>H: Capability申请（只是请求，不是权限证明）
    O->>H: review + signed approve
    H->>D: 事务写Approved + signed Grant
    A->>H: 精确Grant范围内的调用
    H->>H: 验证Principal/Grant/时间/资源/项目/幂等
    H-->>A: 结果或短期signed InvocationPermit
```

每个逻辑客户端拥有一个唯一Ed25519 keypair，断线重连复用该key对应的Principal；不为每次重连分配新的权限。连接上的Principal由公钥证明和Registry查找决定，MCP参数不能指定它。客户端名称永远是不可信展示信息。`securityBoundaryId=null`表示没有强OS隔离证明。

## 数据结构

权威Schema为`contracts/v2/control.schema.json`，生成TS不含SDK私有类型。

- `Principal`：ID、公钥、名称、状态、有效期、revision。状态Active/Disabled/Revoked/Expired，过期绝对时间持久保存，并在检查时落盘状态；禁用/撤销实时影响现有连接后续请求。
- `ApprovalRecord`：ID、归属公钥/Principal、Enrollment或Capability原请求、SHA-256请求摘要、Pending/Approved/Rejected/Expired、revision、结果ID。待审批最多15分钟，重复请求返回已有记录；修改scope/nonce产生另一次审批。
- `CapabilityGrant`：Principal、Task、准确Project/Workspace/Editor/generation、Tool IDs、Resource IDs、PermissionClass、effective/issued/expiry、policyRevision、revocationReference、approvalId、Host根签名。
- `InvocationPermit`：Grant、Principal、Task、scope、单个resource/tool、参数哈希、Operation ID、IdempotencyKey、connectionNonce、Host epoch、签发/到期、policyRevision、revocationSequence、keyId和Ed25519签名。

`null`表示该scope没有绑定该类项目/Editor对象，**不是通配符**。无`*`授权；scope必须列出启用的工具、资源类型和权限等级。Task ID仅是待审批范围中的请求值，审批前不提供身份或查询能力。Context中的Task ID也不能替换已批准的Task。

当前生产策略只允许ReadOnly的`operations_get`，资源类型Operation，且必须匹配账本的owner和task。授权不能创造Operation、授予跨owner读取能力或启用未知工具。

## IPC来源认证与重放

只接受127.0.0.1监听/连接。客户端从操作员安全配置的HostTrust固定issuerId和Ed25519 SPKI公钥，绝不接受网络peer自报公钥来建立信任。

Control 2.0会话：

1. `hello`不携带秘密，Host签名响应含双向nonce、session、Host epoch及5秒challenge有效期。
2. `authenticate`签名覆盖challenge、role、公钥和完整注册请求。Console必须证明持有初始化时生成的独立operator key。
3. 后续每个请求签名覆盖完整请求和challenge，session和请求ID不可替换，重复requestId拒绝。每个响应也由固定Host根密钥签名。
4. Principal状态和Grant状态在实际工具边界重新检查，不因socket已认证而缓存权限。

Bootstrap令牌仅在`--bootstrap-until`明确启用且未过期时提供health。采用标准HMAC-SHA256挑战proof而非发送令牌原文。它不能读Operation、注册/批准身份、申请Grant或签发Permit。0.1.0/Control1.0客户端明确拒绝，升级客户端也不会将旧令牌升级成正式Principal。旧bootstrap账本记录保留，但不自动转移给新身份。

请求上限64KiB、深度32；连接上限32；建连预算32突发/每秒8，单连接64突发/每秒32，Host全局256突发/每秒128。请求ID每连接最多1024，之后要求重连。超过限制返回RateLimited并结束连接；解析失败和输出backpressure同样有界。bootstrap和注册失败不启动任何程序。

## 签名、密钥和规范化

使用Node/OpenSSL标准Ed25519及SHA-256，不实现密码算法。签名输入为：

```text
UTF8("Nullus-AI/" + domain + "/v2\n" + RFC8785(payload))
```

domain分别为`authenticate`、`request`、`response`、`grant`、`permit`、`revocations`。RFC8785采用JS规范数值序列化、UTF-16键排序、UTF-8输出，拒绝非有限数及孤立surrogate；签名不包含`signature`字段。签名为64字节Ed25519，base64url无padding；公钥为44字节SPKI DER，私钥为48字节PKCS8 DER。Node只接受Ed25519和规范编码，不接受peer切换算法。

密钥存储：

- `authority.json`：Host根key和固定operator公钥。
- `operator-key.json`：仅操作员CLI读取的独立私钥；不交给Adapter。
- `host-trust.json`：可导出的公开信任pin，客户端配置仍须保证其完整性。
- `client-key.json`：每个客户端独立私钥，放在其自己的私有目录。
- SQLite `signing_keys`：Permit签名key，独立于根key，目录和文件权限受保护。

Windows目录为当前用户/SYSTEM受保护DACL；POSIX owner/0700和文件0600；Host启动先检查所有私有状态文件权限，拒绝链接。固定ACL helper只调用.NET ACL API，不是任意Shell执行工具。管理员/root和同用户恶意进程不在此逻辑隔离防御承诺内。

`rotate-key`事务生成新Permit key、使旧key失效并提高撤销sequence，Grant仍由根key签名，不需重新审批。旧key从活动路径移除不等于磁盘安全擦除，WAL/备份仍需保密。

根key或operator key丢失/泄漏时，本批次不提供静默重置：停止Host、保留证据，重新部署新的authority状态/信任pin并重新注册。不能保留旧数据库而替换根key绕过检查。

## SQLite与恢复

`ControlDatabase`在排他连接内用WAL/FULL同步提交。v1→v2新增authority_meta、principals、approvals、grants、signing_keys、invocations、permits和auth_audit；原operations/receipts及其v1JSON保持不变。

审批结果和身份/Grant签发是同一事务；撤销、状态revision和revocation sequence也是同一事务。未知DB版本拒绝；迁移失败整体rollback。不自动从备份回滚已提交授权状态。

Host重启：根/Permit key、Principal、Grant、拒绝/撤销及有效期保留；新Host epoch使旧连接和Permit失效，旧业务授权不因此复活。过期/撤销每次核对，未完成Operation不自动重放。

幂等范围为Principal/批准Task/key，参数、资源、项目、Grant及Operation身份冲突返回IdempotencyConflict。重复**已授权**测试调用只返回原receipt，不再执行Handler；撤销后即使已有receipt也先拒绝新调用。生产Operation查询不缓存结果冒充实时状态。

本版本限制：最多256 Principal、256 Grant、256有效Pending审批；每Principal最多4096 invocation记录、全局4096未过期Permit。超过容量默认拒绝，不做未经审查的授权历史清理。此规模下保持单SQLite连接；更大规模需要后续分页/回收设计。

## 未来EditorGrantVerifier

`EditorGrantVerifier.verifyInvocation()` / `applyRevocation()`是TS参考接口，尚未集成C++/Editor。规范向量在`contracts/v2/verification-vectors.json`，使用公开的RFC8032测试key，不能用于生产。

调用方固定Host信任和真实Gateway target，不能把模型提供的target当权威。Host提供的撤销状态必须签名、绑定当前Host epoch/连接nonce和Gateway生成的新challenge，状态lease最多3秒。Verifier验证signature、scope、参数、时间、policy/sequence、撤销及本会话重放集。

已收到撤销后立即拒绝；**离线snapshot不提供全球即时撤销保证**。P1-02必须在实际修改派发前通过活跃认证通道取得当前状态/在线复核，断线或过期拒绝新写入；已经进入提交边界的操作按其事务协议结束。Editor重启须更换instance/generation/nonce并重建Context，不能清空重放集后继续接受旧target。

当前snapshot仅为Authority内部/规范测试接口，不通过普通Agent工具暴露所有Principal/Grant撤销列表。
