# P1-A 验证记录

日期：2026-11-06。Windows x64，Node24.14.1 / npm11.11.0，内置SQLite3.51.2。未安装新的依赖；MCP SDK1.32.2、Ajv8.20.0、TS5.9.3及@types/node24.10.1保持锁定。

## 最终结果

| 检查 | 结果 |
|---|---|
| `npm.cmd run build` | 严格TypeScript编译和Schema生成物一致性检查通过 |
| `node scripts/generate-verification-vectors.mjs --check` | 固定跨语言签名向量一致 |
| `node --test --test-concurrency=1 dist/tests/*.test.js` | **50 passed / 0 failed / 0 skipped**，约145.15秒；未使用force-exit |
| `npm.cmd ls --depth=0` | 固定依赖与P1-01一致 |
| v1 Schema与本轮前备份比对 | 逐字节一致，保留旧ledger契约 |

本轮在外层默认沙箱内先运行核心测试；junction创建被该环境拒绝。实际localhost和Windows ACL测试在获准的本地执行环境运行，不把环境限制跳过或替换成Mock。

集成中发现并修正：Windows PowerShell安全模块自动加载会失败，固定ACL helper改用.NET ACL API；递归JsonValue不能无限展开到MCP tools/list，改用标准局部`$defs`后官方SDK客户端通过。

## 20项安全验收映射

| 验收 | 实际测试 |
|---|---|
| 未注册不能获取授权 | authority.test、host.test：Pending/Rejected/Expired无Principal，普通认证EnrollmentPending |
| 不能伪造Principal | host.test、wire-auth.test：客户端参数拒绝，密钥/连接绑定 |
| Agent不能自批 | host.test、mcp.test：console/approve路由拒绝；客户端key不能认证为operator |
| Bootstrap不能签Grant | host.test、auth-recovery.test：显式限时health-only，默认关闭 |
| Operation私有性 | host.test、mcp.test：owner/批准Task/资源共同核对，不接受参数声明的owner |
| 无Grant写入拒绝 | host.test、mcp.test：无执行工具；authority.test的受控test_write必须先批准 |
| Tool越界 | authority.test：shell或scope外tool拒绝 |
| Project越界 | authority.test、vectors.test：项目/Workspace/资源绑定验证 |
| Grant过期 | authority.test：未来生效/过期均拒绝，状态持久化 |
| 撤销影响后续 | host.test：已有socket撤销后拒绝；authority.test：已执行receipt也不绕过撤销 |
| Permit参数变化 | authority.test、vectors.test：参数hash和签名拒绝 |
| 跨Editor使用 | authority.test、vectors.test：instance/generation/nonce不符拒绝，仅参考验证器 |
| 幂等无重复副作用 | authority.test：真实测试SQLite Handler与receipt同事务，只产生一次效果 |
| 重启保留撤销 | auth-recovery.test：真实Host杀死/重启后，正式身份可重连但Grant保持Revoked |
| 并发审批/撤销一致 | host.test：两审批只有一个成功；审批与Principal撤销竞争后无Active Grant |
| 敏感材料不进日志 | host.test、mcp.test：结构化白名单日志不含私钥、token或原请求内容 |
| Adapter退出不删记录 | mcp.test：退出Adapter/Host后重开真实SQLite记录保持一致 |
| 版本不兼容 | host.test、contracts.test、mcp.test：组件/Control/MCP明确拒绝，无降级 |
| 非法/超大/洪泛请求 | contracts.test、host.test、mcp.test：UTF-8、重复键、Unicode、大小、深度、Deadline、IPC与MCP速率预算 |
| scope/hash/resource冲突 | authority.test：精确审批摘要、revision、参数、资源和Operation/key冲突给结构化错误 |

额外覆盖：固定Host公钥错误、双向challenge/每帧proof、防跨连接重放、Root与Permit key分离及轮换、Principal禁用/撤销/过期、ACL/链接路径检查、v1→v2迁移和失败DDL回滚、未提交审批时进程死亡、未知存储版本拒绝、端口冲突。

## 真实CLI交互验收

使用临时专用状态和客户端目录，真实PTY运行：

1. `console init`创建operator/Host key并设置私有ACL。
2. `console enroll`创建Pending注册。
3. `console approve`显示请求并输入精确ID/摘要，注册Approved。
4. 同一客户端`request-grant`申请单Task、单Operation、ReadOnly scope。
5. 独立operator终端再次输入精确摘要，产生签名Grant。
6. `revoke-grant`输入ID/revision确认，Grant状态Revoked且revision增加。
7. 关闭测试Host并观察`host_stopped`，清理测试私钥目录。

未使用生产身份、模型/API凭据、Editor或Codex；这些交互操作的测试授权仅对临时Host生效。非TTY/piped批准的拒绝另有自动测试。

## SQLite同步路径实测

128次Operation创建/查询并验证Grant：总约205ms，单次组合路径P95约**2.209ms**。这是本机小规模元数据测试，不是高并发或大型项目基准。首版保留单连接同步SQLite，不更换数据库层；通过请求预算、显式容量和有界恢复批次限制工作量。

Windows私有ACL检查依赖固定OS helper，主要发生在启动/凭据加载，集成测试耗时明显高于单次SQLite查询，不发生在每次MCP工具调用中。

## 未覆盖和限制

- 没有真实Editor Bridge/C++验签；`EditorGrantVerifier`仅TS参考和规范向量。
- 没有OS强沙箱/Worker/VM；同OS用户恶意进程防御不在逻辑身份隔离承诺内。
- 没有TLS机密性；loopback消息有签名来源和完整性验证。
- macOS/Linux权限路径尚未在对应平台运行。
- 没有Build/Test执行、Supervisor、Harness、模型或资产管线。
- 离线撤销snapshot最多3秒lease，不能证明跨进程瞬时撤销；P1-02须在实际修改派发前做活跃通道复核。
- 幂等Handler测试只承诺同SQLite事务的有界同步效果，不外推至崩溃中的任意外部副作用。

文件清单见 [P1A-CHANGESET.md](P1A-CHANGESET.md)，使用方法见 [README](../README.md)，P1-02条件见 [SCOPE](SCOPE.md)。
