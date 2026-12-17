# Sprite 排序

在已有对象上添加 `Rendering/Sorting Group`，即可把对象及其后代的 Sprite、透明 Mesh 和粒子作为一个组排序。组的 Sorting Layer 和 Order in Layer 决定组在外部的顺序，组内仍按各成员的排序配置排列。较大的 Order 后绘制。

组的 Transform 原点决定整个组的距离。嵌套组保留内部顺序；勾选 `Sort At Root` 可以让嵌套组直接参与外部排序。禁用 Sorting Group 后，其后代继续参与外层组或普通排序。

Camera 默认使用视图深度。俯视角场景可以把 `Transparency Sort Mode` 设为 `Custom Axis`，再把 `Transparency Sort Axis` 设为 `(0,1,0)`。此时较高的 Y 先绘制，较低的 Y 显示在前面。排序轴会归一化，零轴和非有限值会被拒绝。

Sprite Renderer 的 `Sort Point` 默认为 `Center`。设为 `Pivot` 后，排序使用 Sprite 的 Transform 原点；这适用于用脚底 Pivot 表示位置的角色。排序点不改变素材自身的 Pivot 或几何形状。

现有 TestProject 中的 `Assets/Scenes/SortingValidation.scene` 提供四个对照区域。在 Game View 或独立 Player 中，四个重叠中心从左到右应为绿、红、绿、红，分别展示组在外部对象后方、组在前方、Center 和 Pivot。场景内两个组来自 `Assets/Prefabs/SortingGroup.prefab`，使用 `sprite-sorting-validation` Build Profile 可生成独立运行包。

Play 中修改场景对象使用临时的运行时 Undo 历史；Stop 后恢复进入 Play 前的对象状态。已有 Windows 验证覆盖属性提交、保存重开、Play 修改和 Stop 恢复。新排序控件的实际桌面鼠标操作、其他平台与后端验收仍待完成。
