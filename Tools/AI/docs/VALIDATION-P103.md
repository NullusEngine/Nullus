# P1-03 验证记录（组件 0.4.0）

本批已实现四项场景只读能力：当前场景、分页层级、选择状态、对象/组件白名单属性。调用、审批和工作量边界见 [SCENE-READS.md](SCENE-READS.md)。Windows 新版真 Editor 验收受现有缓存构建不一致阻塞，单独列明，不以原生夹具代替。

## 实际执行结果

| 检查 | 结果 | 证据 |
|---|---|---|
| 生成契约一致性、TypeScript | 通过 | 最终统一验证的 generated-contracts / typescript 阶段 |
| Windows 完整原生协议/授权/查询/MCP/恢复 | **137/137，0 skipped** | tmp/ai-p103-native-windows-final-v2/summary.json；108.613 秒 |
| Linux 完整原生协议/授权/查询/MCP/恢复 | **137/137，0 skipped** | tmp/ai-p103-native-linux-final/summary.json；47.620 秒 |
| 固定跨语言 Ed25519 向量 | **9/9** | 两平台 CTest 阶段通过；不与 137 相加 |
| Linux 私有 Xvfb UI 驱动 | **11/11** | tmp/ai-p103-linux-ui-driver-check.log；明确 ControlledUiProbe_NotEditor |
| Linux 真实 Editor A–E + P1-03 | **16/16** | tmp/ai-p103-real-editor-result-linux.json；2026-11-12T08:48:45.107Z |
| Windows 真场景源 MSVC 编译 | 通过 | /Zs 及独立验证包的 Automation/Main 源码编译通过 |
| Windows 0.4.0 真 Editor 运行 | **Blocked，未启动** | 独立链接缺少现有 OwnedObject 的 7 个符号，见下节 |
| macOS | 未执行 | 用户已确认没有执行环境 |

最终 Windows/Linux 测试前后源码摘要一致，且两平台相同：

~~~text
214711423a55a22ce255833531a9378724fa299bf61806f3e6f5cdd4ed6da59a
~~~

此摘要覆盖 AI 协议、授权、Bridge/helper 与测试驱动，不是整个当前脏仓库的提交号或发布 Build ID。两平台均使用锁定 Node 24.14.1、npm 11.11.0、TS 5.9.3、MCP SDK 1.32.2。没有 Codex、云端模型或付费 Provider 参与执行链路。

## 真实 Editor 证据

新增三组实测：

1. MCP → Host → C++ 主线程读取真实 sceneId、两页层级、对象组件元数据及 Transform 白名单值。
2. 自有窗口鼠标点击选择 Directional Light，选择 ID 与对象属性查询一致；截图显示 Inspector 的 Position=(0,10,0)、Scale=(1,1,1)，与主线程返回值对应。
3. 跨 Scene Scope、过时层级版本、不存在/失效对象和撤销后的 Grant 均返回结构化拒绝。

原 A–E 同轮保留：无 Editor 不虚构 Ready；双实例区分与独立关闭；主线程冻结时 IPC 心跳继续；Host 重启后重新认证/generation 增长/撤销持久化；先 Editor 后 Host；预定崩溃与正常退出区分；禁用 Bridge 后独立运行。三个正常关闭均经自有保存确认并退出码 0；SIGKILL 仅为预定崩溃用例或失败轮次清理。

最终 Linux 截图目录为 tmp/ai-p102-ui/nullus-ai-test-raQT5k/。p103-selection.png 及 enabled / host-absent / disabled 的六张 menu/after 均逐张目视复核。窗口、菜单和 Inspector 可见，菜单确实展开/收起。目录沿用旧驱动命名，不改变其真实 0.4.0 运行来源。

本次复用已有的可丢弃项目缓存，报告标 ReusedOwnedFixture；每次 Host 状态、身份、配对、Grant 和 Binding 重新创建，项目使用独占锁。这不是冷启动或正式发布性能基准。

真实 Editor SHA256：

~~~text
f4e7e59dcd8d2e5e37e23b855d02393714661af5a019df36b19ae88ceb53e960
~~~

tmp/ai-p103-linux-editor-provenance.json 记录 28 个安装二进制、14 个 Automation 源码、完整源副本 manifest、Object 生命周期依赖的 SHA256。Automation 与本轮仓库源码按行尾规范化后逐一一致。已检查 ELF/ldd，无缺失动态库，Editor 无直接 Node/Python 动态依赖。业务身份仍 buildId:null / buildVerification:Unverified。

## 原生安全与失败恢复

新增测试覆盖：精确 Scene/Project/Editor/generation/Task/Principal Scope；已排队请求撤销；原 Binding Grant 撤销后的投递/重查/完成拒绝；参数篡改；重放、取消、断线、停止和密钥轮换；旧 Scene 在枚举替换场景之前拒绝；对象 generation 复用/删除/外部对象；层级、选择和属性各自的版本冲突；严格属性类型；未知字段、自批/身份伪造；页数、数量、时间预算及返回字节上限；恶意名称只作为数据。

Host 另有明确标 NotEditor 的路由单元测试：即使返回 JSON 满足 Schema，错误 sceneId / revision / objectId 也不能成为成功结果。原授权、SQLite 恢复、stdout 纯净、端口冲突、请求洪泛和日志不泄密回归均保留。

受控 C++ 场景源为 ControlledSceneReadProbe_NotEditor，CLI stdin 的变更控制不进入生产 MCP 或 Editor。上述夹具不作为真实 Scene/GUI 验收证据。

## 失败轮次与修正

首次完整 Windows 为 131/133；两项失败是 MCP 测试仍期待旧 12 Tool，更新到 16 后通过。最初查询夹具编译失败时一次测试使用了旧探针，其失败结果没有计为通过。最终统一报告才作为通过依据。

真实 P1-03 查询专项先通过，但合并菜单比较曾失败：Hierarchy 焦点/悬停变化可被误认为菜单打开。驱动已改用私有 Xvfb XTEST、稳定的点击前基线、至少 15% 的菜单区域采样变化及收起后的精确区域恢复。短 GTK 对话框采样越界也已修复并通过 11 项驱动自测。所有失败轮次未冒充最终完整通过。

## Windows 真 Editor 阻塞

已在 tmp/ai-p103-editor-windows/ 保存独立头文件、源码、静态库和运行库副本，编译全部 Automation 与 Main 入口。原 App/build 仅作为只读输入，没有覆盖或终止用户 Editor。

重链接的现有 EditorProject.lib 在 AssetTargetAdapter / ImporterConfigCodec / AssetImporterRegistry 中引用 OwnedObject 的析构、移动、Create、View、IsValid 等 7 个符号；当前工作区对应 OwnedObject.cpp 已不存在。该缓存库与当前源/运行库集合不一致，链接 LNK1120。日志：tmp/ai-p103-editor-windows/link.log；明确状态：VALIDATION-BLOCKED.json。没有重建桩实现、宣称 GUI 通过或把这个问题归因于场景只读功能。

Windows 新版 GUI 验收的前置条件是先得到同一组源码/运行库的一致引擎与 Editor 构建，再运行本批 test:editor。P1-02 旧镜像 13/13 不作为 0.4.0 的运行通过证据。

## 源码与架构差异

新增：

- Project/Editor/Automation/EditorSceneQueries.{h,cpp}：参数、资源绑定、场景身份、版本、分页、预算。
- Project/Editor/Automation/NativeSceneReadSource.{h,cpp}：真实引擎对象/generation 句柄及原生属性白名单。
- Tools/AI/src/editor-tools.ts：固定工具及输入/输出/资源策略表。
- Tools/AI/tests/scene-{queries,authorization,results,transport}.test.ts、Tests/Integration/EditorAutomation/SceneReadFixture.h。

修改：AutomationProtocol.h、EditorAiBridge.{h,cpp}、EditorRequestDispatcher.{h,cpp}、EditorAutomationModule.cpp；Tools/AI 的 v2 Schema/generated types、adapter、authority、Host、registry、version、package/lock；contracts/editor-bridge/mcp 测试、真实 Editor/UI helper；Tests/Integration/EditorAutomation 的 CMake、AuthorizationProbe、TransportProbe、linux-editor-ui.py。完整实施前后列表为 tmp/ai-p103-change-summary.json。

保持原架构。版本为 0.4.0 + Manifest/capability 2，但 Control/Bridge 2.0、Schema 2、SQLite 3、签名字节和授权权威未变。当前 sceneId 与 objectId 是生命周期内身份，不宣称跨进程 Save/Reload 持久 GUID。属性是明确的 NativeAllowlist，不是任意反射/脚本遍历。

Linux 复用独立已知源/构建树；旧安装先备份至任务缓存 p103-baseline-install。当前已有 Object.h/cpp 生命周期 API 只复制进隔离副本并触发 365 个目标的一致性重建，仓库 Object 源码未被本批编辑。它不是整个当前脏仓库的 clean 发布构建。其他任务的场景、选择、反射、渲染源码没有被本批重构。

## 使用与复验

从 Tools/AI 执行：

~~~sh
npm run build
npm run validate:native -- --output-dir ../../tmp/ai-p103-validation-new
npm run host -- --state-dir .state/host --port 47171
npm run adapter -- --port 47171 --trust .state/host/host-trust.json --credential .state/client/client-key.json
~~~

状态/客户端密钥首次建立、Editor 配对继续按 README / EDITOR-BRIDGE.md 的可信终端流程操作；Scene 双 Grant 审批见 SCENE-READS.md。统一验证目录必须新建，不能覆盖旧报告。

真实验收需指定已包含本批代码且依赖一致的独立 Editor：设置 NULLUS_REAL_EDITOR、NULLUS_REAL_EDITOR_REPORT 后 npm run test:editor。Linux 在自有 Xvfb / D-Bus 会话运行，设置正确的运行库、DXC 路径和 LP_NUM_THREADS=4。详细 UI 驱动条件见 VALIDATION-RUNNER.md。所有这些是可信开发验收命令，不是开放给 Agent 的 Shell/Build Tool。

## 未完成的能力

Windows 0.4.0 真 Editor GUI 受上述构建一致性阻塞；macOS 无执行环境。既有 Vulkan LightGrid 描述符验证层错误仍是独立渲染限制，16 项功能检查不等于完整 Vulkan 验证层或性能基准通过。没有 OS 强沙箱、P3 不可变安装/分发升级、Scene/Component 写入、Asset Pipeline、Harness、模型、Supervisor 或 Runtime AI。本批完成后停止，不自动进入下一阶段。
