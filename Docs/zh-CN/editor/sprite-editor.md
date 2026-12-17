# Sprite Editor

在现有项目的 Asset Browser 中右键图片，选择 **Open Sprite Editor**。也可以通过 **Window > Sprite Editor** 打开窗口，再输入 `Assets/Textures/图片.png` 并点击 **Open**。图片必须位于当前项目的 Assets 目录且已导入。

左侧列表选择逻辑 Sprite，右侧显示源图和切片边框。**Select / Move** 可以移动选中矩形；拖动右下角方块调整尺寸。**Create** 可以在源图上拖出矩形。坐标和尺寸以源图像素为单位，原点位于左上角；Pivot 使用从左下角计算的归一化坐标。属性区支持名称、矩形、Pivot 和 Pixels Per Unit。普通素材默认 PPU 为 100。

**Grid Slice** 按 Cell Width/Height、Offset 和 Padding 切分，可选择保留不完整边缘格。**Auto Slice** 为每个四连通不透明区域生成矩形，可以设置 Alpha 阈值与最少不透明像素数。重新生成时，矩形完全一致的切片保留原 UUID、名称和属性。Single 转为多切片时，第一个新切片继承原 Single 引用；删除切片会移除其逻辑引用目标。

拖动过程中只显示预览，释放后记录一次全局 Undo。零距离点击不会修改数据。Escape 取消尚未提交的拖动。**Undo / Redo** 与 Inspector 共用历史记录，关闭并重新打开面板不会建立另一份草稿。

点击 **Apply & Reimport** 保存草稿并重新导入。导入期间暂停编辑，完成后使用新的资源修订。Apply 本身也能撤销或重做，操作会再次执行导入。**Revert** 放弃当前草稿，恢复磁盘上的导入设置。源图片发生变化时，先处理草稿，再点击 **Reload Source**；外部元数据冲突会阻止 Apply，避免覆盖其他修改。

Border 属性区使用 Left、Bottom、Right、Top 四个像素宽度，预览中显示绿色参考线。SpriteRenderer 的 Sliced 模式使用 Size 指定世界尺寸，保持边角的 PPU 尺寸并拉伸中间区域；目标太小时按比例压缩边框。Tiled 模式按原始 PPU 尺寸重复中间区域与边条，末尾不足一个格的部分裁剪 UV，每个 Sprite 最多生成 65,536 个四边形。Simple 继续使用源图尺寸。

C++ 使用 `GetDrawMode / SetDrawMode` 和 `ESpriteDrawMode`；C#、Lua 使用 `GetDrawModeValue / SetDrawModeValue`（0 Simple、1 Sliced、2 Tiled），以及 `GetSize / SetSize`。非法模式或尺寸会被拒绝。Windows/DX12 支持资源、序列化、GPU 与独立 Player 运行；所有控件的真实鼠标操作和其他平台需单独验证。

**Trim Transparent** 去除绘制几何外侧的透明空白，保留 Sprite 的原始尺寸、Pivot、PPU 和引用。属性区显示 Original Size、Content Size 和从左下角计算的 Trim Offset，粉色边框表示有效内容区。完全透明的 Sprite 保留引用，绘制与拾取几何为空。修改源图后重新导入会重新计算裁剪范围。

**Tight Mesh** 按 Alpha Threshold 将不透明区域划分为四边形，合并连续行的相同区间，保留孔洞与分离部分。**Show Mesh** 控制青色网格预览。Simple 模式使用该网格；Sliced/Tiled 保留各自的拉伸/重复规则并裁掉透明边缘。阈值范围为 0–255；Trim 按 Alpha 大于阈值的像素计算外边界，Tight 按此条件生成网格。每个 Sprite 最多 65,536 个网格四边形，超限时导入会报告错误。这些设置与 Inspector、Apply、Undo/Redo 共用草稿。

Trim/Tight Mesh 支持 Windows 原生构建、DX12 绘制和独立 Player 运行。物理轮廓工具见下文；Atlas 等能力尚未提供。

Physics Outline 提供 **None / From Alpha / Custom** 模式。From Alpha 按独立的 Physics Alpha Threshold 生成外边界、孔洞和分离区域；Custom 保存手工轮廓。轮廓以原始 Sprite 左上角为原点，保持原始像素坐标，不随 Trim 改变。橙色表示外边界，紫色表示孔洞。

选择 **Physics Points** 或点击 **Edit Points** 后，可拖动顶点，释放时记录一次 Undo；Shift 按整像素吸附。属性区可编辑点坐标、在当前边中点插点、删除点或路径。**Create Outer / Create Hole** 在预览中逐点创建路径，Enter、双击或 Finish Path 提交，Backspace 删除未完成路径的最后一点，Escape 取消。此模式下 Delete 删除物理点，不删除 Sprite。

修改会校验自相交、重叠、越界及孔洞归属；无效操作保留原草稿并显示原因。孔洞必须严格位于外边界内，嵌套区域应交替为外边界和孔洞。源图/草稿修订或选中 Sprite 变化会取消未提交的拖动。轮廓和其他导入设置共用 Apply、Revert、Undo/Redo。

物理轮廓支持原生、帧输入、真实查询、Editor 异步工作流和独立 Player 运行。数据可转换为 Pivot/PPU 对应的本地米制坐标；Collider 自动资源绑定和多路径/孔洞复合处理尚未提供。逐控件真实鼠标操作、平台和性能需单独验证。
