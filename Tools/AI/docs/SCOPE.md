# P1-A 历史范围和 P1-02 前置条件

下文保留 P1-A 交付边界。当前 P1-02 增量见 [EDITOR-BRIDGE.md](EDITOR-BRIDGE.md)，真实验收与平台边界见 [VALIDATION-P102.md](VALIDATION-P102.md)，不得用历史文本替代本轮验收记录。

本批次只修改`Tools/AI`：保留P1-01独立Host/SQLite/MCP基础，补充正式身份、可信CLI审批、签名授权、撤销、状态权限和恢复。没有CMake、Editor或Runtime改动。

实现包括：

- 独立客户端key、Pending enrollment、Principal状态/期限和连接绑定。
- Host固定信任、双向来源证明、每帧proof、重放/大小/速率限制。
- 独立operator key、交互CLI、请求摘要/revision审批。
- Grant、InvocationPermit、轮换、撤销、幂等和SQLite共事务。
- v1→v2迁移和规范验证向量。

`CapabilityAuthority`合并Registry/Approval/Authority存储事务，避免空模块。测试通过受控`test_write`策略验证写授权，生产工具目录里没有此Handler。

P1-02开始前必须完成/核对：

1. 选择已验证、具有稳定Build ID的Editor基线；无Bridge版本只标ProcessOnly。
2. C++使用`contracts/v2/verification-vectors.json`实现相同Ed25519/RFC8785/UTF-8规范和错误语义。
3. 固定Host信任通过可信安装/启动配置传入，不能由Agent或peer自行注册公钥。
4. Gateway真实identity、Project、Editor instance/generation、nonce、Task、Operation和resource由权威状态建立。
5. 每次修改派发前通过活跃认证通道复核当前授权/撤销；本批次参考snapshot最多3秒，不能宣称离线即时撤销。
6. 主线程dispatch、Command/Undo、expected revision和资源生命期仍须在Gateway中检查；签名不替代这些检查。
7. Gateway重启不得清空重放集后复用旧identity/nonce；新世代重新绑定和Context。
8. P1-A的逻辑身份不代表Worker/OS隔离。执行类工具仍需后续Trusted/Sandboxed Profile和真实后端，不能因有Grant就自动启用。

本批次不实现：Editor Bridge、Scene/Component/Asset写入、Build/Test执行、Development Supervisor、Harness、模型、付费生成、Runtime AI、远程服务和自动升级。
