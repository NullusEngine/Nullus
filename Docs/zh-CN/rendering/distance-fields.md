# 距离场

距离场首期支持 Windows DX12 上的静态三角网格、刚体变换、Mesh Distance Field、Global Distance Field 和 Scene View 调试显示。粒子碰撞、距离场阴影、AO、骨骼变形、Morph、材质顶点位移和地形尚未接入。

## 启用与导入

项目默认关闭距离场生成。要为继承项目设置的模型启用生成，在项目的 `.nullus` 文件中设置以下选项。

```ini
generate_mesh_distance_fields=true
```

模型导入设置保存在源文件旁的 `.meta` 中：

| 设置 | 默认值 | 含义 |
| --- | --- | --- |
| `DISTANCE_FIELD_GENERATION` | `inherit` | `inherit` 继承项目，`enabled` 强制启用，`disabled` 关闭 |
| `DISTANCE_FIELD_RESOLUTION_SCALE` | `1` | 分辨率倍率，范围 `0.125` 到 `4` |
| `DISTANCE_FIELD_TWO_SIDED` | `false` | 为开放薄片生成无负值内部的表面距离 |

对已导入的模型，在 Scene View 工具栏打开 **Options**（…），选择 **Build Fields**。该命令为当前场景中启用了距离场生成的模型补建数据。切换显示模式不会触发构建。可在 **Background Tasks** 中查看进度或取消任务。

**Build Fields** 读取已发布的 LOD0 几何，无需重新导入材质、贴图、渲染 LOD 或 Prefab。旧资产缺少构建描述时只迁移一次所需元数据。尚未应用的普通导入设置不会被标记为已导入。

Editor 与命令行 Cook 共用 CPU 构建服务，输入为应用导入缩放后的 LOD0，距离场不跟随渲染 LOD 切换。Opaque 与 Masked 三角形完整参与，Transparent 排除。开放或非流形网格会产生质量诊断；构建失败保留已发布的有效产物，过期或取消的任务无法覆盖新版本。

MeshRenderer 的 **Affect Distance Field** 控制实例是否参与。**Mostly Static Distance Field** 选择静态缓存；移动、修改网格或关闭参与仍会更新旧边界覆盖的页面。

## 存储与运行时

模型场使用软件间接寻址、物理 `8³` Brick 和每轴 7 个有效间隔。三个 mip 分别构建，使用 R8 UNORM 编码及每 mip 解码范围；全正和全负饱和区域拥有不同常量标记。主 Artifact 带元数据和最低 mip，两个高 mip 独立加载。模型 manifest 一次提交网格与全部距离场产物，运行时资源包依赖包含这些独立 payload。

同一逻辑网格的材质分段共同生成距离场。完整且变换相同的分段实例共享联合场；单独移动、禁用或删除某个分段时，剩余实例使用各自的场，避免保留已删除几何。

导入时记录 `MeshDistanceFieldSource` 构建描述，包括几何摘要、逻辑分组和材质参与规则。独立构建先完成全部逻辑网格的最低 mip，再补充备用分段和精细数据；单分段联合场复用同一份计算结果。交互导入按同一几何版本提交网格和最低 mip，精细 mip 在发布后继续生成。Player 只加载产物。

`Library/DistanceFieldCache` 按构建器版本、几何、有效设置、查询后端和 mip 保存结果；进程内复用 BVH。重复生成不执行距离查询，分辨率变化复用几何加速结构，取消后可以续建。三个 mip 仍独立计算。源模型几何变化时只重建受影响的输入，实例移动不执行 CPU 烘焙。

离线查询优先使用配置的 Embree 4 SDK；未配置时使用内置 SAH BVH。Windows SDK 的 `include`、`lib`、`bin` 可通过 `NLS_EMBREE_ROOT` 指定；默认 oneTBB 版本需包含 `tbb12.dll` 和 `tbb12.lib`。构建工具的运行库清单会部署依赖及许可文件。自带内部任务调度的 SDK 可设置 `NLS_EMBREE_NEEDS_TBB=OFF`。后台线程池、距离带裁剪、符号射线提前结束和相邻 Brick 共享样本均保留现有质量标准。

每台设备共享模型 Atlas 与全局物理页面池，各自预算 128 MiB；模型上传每帧最多 8 MiB，按 DX12 对齐后的上传字节计费。最低 mip 优先于高 mip，预算不足时降级或标记分配失败。视图分别持有页表与 clipmap，Scene、Game 和预览视图互不共用视图状态。

全局场包含四级 clipmap，半径为 16、64、256、1024 场景单位，每级 20³ 个页面、140³ 个有效间隔。优先使用支持所需 UAV 操作的 R16F，否则使用 R32F 并减少页面容量。分页、对象分桶、分配回收和合成由 graphics queue 执行；相机按页滚动，静止且没有资源变化的视图不合成脏页。无效页面可回退到有效粗级。

非均匀缩放和镜像使用最小奇异值给出保守距离界；奇异或非有限变换排除。Vulkan 和 Metal 当前报告距离场功能不受支持。

## 调试与采样

在 Windows DX12 下，打开 Scene View 的 **Draw Modes** 下拉菜单，在 **Distance Fields** 分组中选择预览。

- **Mesh Distance Field** 显示各个模型的距离场表面。
- **Global Distance Field** 显示合成后的全局距离场表面。

预览用带明暗的表面替换场景材质，未命中区域呈深色。若提示没有距离场数据，请检查生成设置和实例的 **Affect Distance Field**，再执行 **Build Fields**。

选择 **Shaded** 恢复材质显示。距离场模式只在当前会话的 Scene View 中生效。相机、场景、调试设置和距离场资源均无变化时，视图可复用已绘制的图像。

公共 GPU 资源由 `DistanceFieldGpuResources` 提供。`DistanceFieldSampling.hlsli` 暴露世界单位距离、梯度、体素尺度和有效性，调用者必须检查有效性后使用结果。

## 验证

相同 112 个 Sponza 距离场对象、1280×720、RTX 5070 Laptop GPU、DX12 debug layer 下，20 个稳定帧的模型场可视化平均 GPU 时间从 33.3 ms 降至 2.56 ms。该数据只计距离场 GPU pass，不代表完整 Editor 帧时间；静止图像复用另行减少重复绘制。优化前后的表面轮廓覆盖重合度为 99.94%。

在现有构建目录中构建 `NullusUnitTests`，用 `--gtest_filter="DistanceField*.*"` 运行距离场用例。
覆盖构建精度、稀疏数据、体纹理上传、反射、场景更新及实际 DX12 合成，以及 Editor/Cook 一致性、项目设置缓存失效、失败发布保留及移走松散 Artifact 后的 `.npak` 独立读取。

实际 Editor 验收还应覆盖模型设置和重导入、调试模式切换、对象移动和删除、相机滚动、视图关闭重开，以及鼠标点击是否被正确的窗口接收。
