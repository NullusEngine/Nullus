# P1-03 场景只读契约（组件 0.4.0）

调用保持 MCP stdio Adapter → Control Host → 已配对 C++ Editor → verifier → 主线程 dispatcher。Editor/Runtime 不依赖 Node，不运行模型或 Agent Loop。

组件成套升级为 **0.4.0**；Capability Manifest **2** / capabilityVersion **2.0**。Control/Bridge 仍为 **2.0**，JSON Schema **2**，SQLite **3**，Ed25519/JCS 签名字节格式未变。旧 0.3.2 明确拒绝，已有 Grant 不自动获得新 Tool。Node/npm/TS/MCP SDK 继续锁定 24.14.1 / 11.11.0 / 5.9.3 / 1.32.2。

## 工具与授权

| 工具 | Grant 资源 | 返回 |
|---|---|---|
| editor_get_scene | 精确 EditorInstance | 当前 sceneId、层级 revision、对象数；无场景为 null |
| editor_get_scene_hierarchy | 精确 Scene | objectId、parentId、name、active 的平面分页 |
| editor_get_selection | 精确 Scene | 选择 ID 分页、activeObjectId、selectionRevision |
| editor_get_object | 精确 Scene | 组件类型/ID、白名单属性、objectRevision |

MCP 总计 16 项固定 Tool，其中 9 项 editor_*；真实 Editor 实现 7 项主线程只读能力。传输夹具只能声明其实际实现的能力，不是 Editor 集成证据。

先注册 Principal、配对 Editor 并取得实例发现权限。批准一个含 editor_bind_instance / editor_get_scene 的 EditorInstance Grant，绑定精确实例/generation，读取 sceneId。随后为**同一个 Task、Principal、项目、实例和 generation** 申请 Scene Grant，由独立交互 Console 审批精确 Scene ID 和三个 Tool。

两份 Grant 分开审批；Scene 查询需要原连接的 bindingId。Host 在入队、投递、执行前重查及完成时验证 Binding Grant 与 Scene Grant。Gateway 独立验证实际 Scene Grant、Permit、资源、参数哈希、实例、generation、期限、撤销快照和重放。撤销沿用短租约与在线重查规则，不声称分布式瞬时原子撤销。旧 Scene ID 在枚举替换场景之前拒绝，Host 还检查结果 sceneId/revision/objectId 与请求一致。

~~~mermaid
sequenceDiagram
  participant C as MCP Client
  participant H as Control Host
  participant O as Operator Console
  participant E as Editor main thread
  C->>H: request EditorInstance Grant
  O->>H: review digest and approve
  C->>H: bind exact instance/generation
  C->>H: editor_get_scene
  H->>E: signed read permit
  E-->>H: sceneId + hierarchy revision
  H-->>C: validated current scene identity
  C->>H: request exact Scene Grant with same Task
  O->>H: review digest and approve
  C->>H: query with binding + Scene Grant + expectedRevision
  H->>E: permit + online authorization recheck
  E-->>H: bounded immutable observation
  H-->>C: validated result
~~~

从 Tools/AI 在可信交互终端审批/撤销，输入实际提示的摘要；不能经 MCP 或管道自批：

~~~sh
npm run console -- review --state-dir .state/host --port 47171 --id APPROVAL_ID
npm run console -- approve --state-dir .state/host --port 47171 --id APPROVAL_ID
npm run console -- revoke-grant --state-dir .state/host --port 47171 --id GRANT_ID
~~~

## 参数与一致性

工具需要既有 grantId、invocationId、idempotencyKey、instanceId、sessionGeneration、bindingId，可选 deadline。身份来自连接；参数只标识资源与请求。

editor_get_scene 无额外 parameters。其余工具的 parameters 是严格对象，未知字段拒绝：

~~~json
{
  "sceneId": "returned-scene-uuid",
  "expectedRevision": "sha256:returned-hierarchy-revision",
  "offset": 0,
  "limit": 32
}
~~~

选择查询另需 expectedSelectionRevision：第一页可为 null，后续必须为返回的精确值。对象查询以 objectId、expectedObjectRevision 替换 offset/limit；首次 expectedObjectRevision 可为 null，后续检查返回的属性版本。示例占位值须替换，不是有效授权。

响应含 EditorMainThread、instance/generation、heartbeat、observedAt、resourcesReady、pendingResources；read 标记 contentTrust=UntrustedProjectData、propertyPolicyVersion=1。资源加载未完成时仍可读已存在的内存元数据；标记不代表完整渲染或项目正确性。

sceneId 在当前打开场景生命周期内稳定，替换/卸载再加载会失效，不是资产 GUID。objectId/componentId 包含现有 Object runtime slot 和 generation；删除后的旧 ID 不指向复用槽位的新对象。不承诺跨进程或 Save/Reload 的持久身份。

层级 revision 覆盖可见对象顺序、生命周期 ID、父 ID、截断名称/标记及自身 active。属性和选择分别用 objectRevision、selectionRevision 检查。它们不是整个场景、磁盘或未公开属性的版本。每次观察在主线程同步读取；多次请求不是事务快照，冲突后重新读取概览/第一页。

无场景：概览返回 null，其他为 SceneUnavailable；替换为 SceneChanged；版本变化为 RevisionConflict；删除/外部对象为 ObjectUnavailable；边界为 InvalidSchema、QueryLimitExceeded 或 QueryBudgetExceeded。

## 原生属性与工作量

白名单：GameObject.name/active/tag/layer；组件 enabled；Transform.localPosition/localRotation/localScale。返回组件类型元数据；不执行脚本、任意反射 Getter、Custom Editor、资源加载或序列化回调。其他属性不在本版覆盖范围，结果标 coverage=NativeAllowlist。

- 每页 1–32 项；最多检查 2048 个对象、单对象 32 个组件，超限明确失败。
- 平面层级避免递归/环；不公开当前可见场景之外的父 ID。
- 名称/tag 最多 256 UTF-8 字节、类型名 128 字节，保留截断标记并不切断标量。
- 合作式耗时预算 10ms，在固定成本读取和哈希循环间检查；不是线程抢占或 OS 沙箱。
- read 返回最多 24576 字节。所有名称/元数据为数据，不能提升权限、执行 Shell 或读取凭据。

## 代码与命令

权威：contracts/v2/control.schema.json；生成类型：scripts/generate-contracts.mjs；固定 Tool 表：src/editor-tools.ts；Host 路由/返回校验：editor-registry.ts。C++ EditorSceneQueries 处理参数、资源、版本、分页、预算；NativeSceneReadSource 读取真实引擎；EditorAutomationModule 接入既有 Context/选择服务。

~~~sh
npm run generate
npm run build
npm run validate:native -- --output-dir ../../tmp/ai-p103-validation-new
npm run test:editor
~~~

夹具标 ControlledSceneReadProbe_NotEditor；真实查询与鼠标选择由 test:editor 单独验收。实际平台证据见 VALIDATION-P103.md。未开放 Scene/Component 写入、磁盘或 AssetDB 查询、Build/Shell、Harness、模型、Supervisor、Runtime AI，不自动进入下一批。
