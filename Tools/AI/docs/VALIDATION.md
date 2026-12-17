# 验证记录

当前 P1-A 验证见 [VALIDATION-P1A.md](VALIDATION-P1A.md)。以下27项是上一批P1-01的历史快照；不能作为当前授权链或当前测试数量。

## 历史：Phase 0 / P1-01

日期：2026-11-06。平台：Windows x64，Node 24.14.1，npm 11.11.0，内置 SQLite 3.51.2。

## 最终执行结果

| 命令/检查 | 结果 |
|---|---|
| `npm.cmd install --ignore-scripts --no-audit`（固定版本依赖） | 成功；生成 package-lock，未运行依赖安装脚本 |
| `npm.cmd ls --depth=0` | MCP SDK 1.32.2、Ajv 8.20.0、TypeScript 5.9.3、@types/node 24.10.1 |
| `npm.cmd run build` | 通过；包含生成契约一致性检查和严格 TypeScript 编译 |
| `node --test --test-concurrency=1 dist/tests/*.test.js` | **27 passed / 0 failed / 0 skipped**，约 11.7 秒 |
| `node examples/record-only.mjs <本轮专用临时状态目录>` | 通过；离线创建 Queued 元数据记录并输出 Operation ID |
| `git diff --check --ignore-submodules=all` | 通过；新增文件另做末尾空白检查 |

最终测试未使用 `--test-force-exit`。全套需要允许 localhost 客户端连接及测试 junction 创建；最初受限执行环境分别拒绝了这些操作。获准在允许本地 IPC 的环境中运行后，使用真实 Host、Adapter、SDK 客户端和 SQLite 通过，不用 Mock 替代集成。

开发过程中还发现并修复了 Windows stdio 在超大输入关闭后继续引用 stdin 管道的问题；最终退出测试覆盖了它。最初失败测试遗留的自有 Host 已清理。

## 用户验收项映射

| 验收项 | 可执行证据 |
|---|---|
| Host 正常启动/关闭 | `host.test.ts`：实际监听、握手、close 两次、关闭后连接失败 |
| 无 Editor 仍正常响应 | `host.test.ts`、`mcp.test.ts`：实时 health，明确 editorConnected=false |
| MCP initialize / list / query | `mcp.test.ts`：真实 stdio 客户端及官方 SDK Client |
| stdout 纯协议 | `mcp.test.ts`：解析全部 stdout，每行必须 jsonrpc=2.0；日志在 stderr |
| Operation 提交/查询/持久化 | `store.test.ts`：可信内部 ledger API；`host.test.ts` / `mcp.test.ts` 查询已有记录 |
| 同 key 同参数返回原记录 | `store.test.ts`：包括键顺序不同，ID/Receipt不重复 |
| 同 key 不同参数冲突 | `store.test.ts`：IdempotencyConflict |
| 崩溃重开 SQLite | `recovery.test.ts`：SIGKILL 写入 fixture 和 Host，重开后记录/Receipt保留 |
| Adapter退出不删除记录 | `mcp.test.ts`：退出Adapter后另一个ControlClient仍能读取相同记录 |
| Schema/大小/deadline | `contracts.test.ts`、`host.test.ts`、`mcp.test.ts`：真实错误与限制 |
| 未授权不执行 | `host.test.ts` / `mcp.test.ts`：submit/cancel/build/test/shell/editor/publish/approve全部拒绝，canary不产生 |
| 组件版本不兼容 | `host.test.ts`：双向component/protocol检查；`mcp.test.ts`：拒绝不兼容MCP版本 |

额外覆盖：owner/task访问范围、伪造Principal/approval、恶意文本/原型键、日志令牌脱敏、部分帧、非法UTF-8、取消与终态区分、revision冲突、重复恢复、第二Host所有权、未知存储版本、链接路径逃逸。

## 证据范围

- 没有 Codex、Editor 或模型进程参与测试；子进程fixture仅传递测试令牌和必要系统环境变量，不提供云凭据。这不表示fixture处于OS强沙箱。
- 崩溃测试是真实SQLite提交和进程终止，不是Mock数据库。
- 唯一故意构造的不兼容协议peer用于验证握手拒绝，不模拟Editor功能。
- 本轮没有运行C++构建、真实Editor、Scene或AssetDB集成。
- macOS/Linux源码路径存在，但本轮没有在这些平台运行测试。
- 没有完成P1-A注册/Grant签名/OS强沙箱，不能将只读bootstrap测试当成这些能力的验收。
