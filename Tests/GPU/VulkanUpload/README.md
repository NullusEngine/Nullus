# Vulkan 上传与 UI 像素回归

这个独立测试链接已有的、一致构建的 `NLS_Render` 安装。它创建真实 Vulkan 设备，上传后等待实际 fence，再回读 GPU 字节；不需要 Editor、Node、模型或项目文件。没有 Vulkan 设备时明确失败，不以 Mock 或跳过计为通过。

在仓库根目录执行（C++20、CMake、Vulkan SDK/loader；DXC 可使用已验证的本地安装）：

```sh
cmake -S Tests/GPU/VulkanUpload -B tmp/vulkan-upload-tests \
  -DCMAKE_BUILD_TYPE=Release \
  -DNULLUS_VULKAN_INSTALL_DIR=/absolute/path/to/consistent/editor-install \
  -DNULLUS_DXC_EXECUTABLE=/absolute/path/to/dxc
cmake --build tmp/vulkan-upload-tests --parallel 2
ctest --test-dir tmp/vulkan-upload-tests --output-on-failure -V
```

`NULLUS_VULKAN_INSTALL_DIR` 必须来自已编译本次 RHI 修改的安装。Linux 需要将该目录及相应 C++ 运行库加入 `LD_LIBRARY_PATH`。可显式设置 `VK_ICD_FILENAMES` 选择软件 Vulkan；本次实测为 WSL2/Ubuntu 20.04 的 llvmpipe Vulkan 1.1，不能替代实体 GPU 或其他平台验收。

`VulkanUploadIntegration` 验证：

- 越界纹理、越界缓冲区在录制前拒绝。
- 真实拷贝、批次数和提交前 Pending/提交后 fence 完成。
- 带行填充的 RGBA8、调用方复用源内存后的 staging 生命周期。
- 缓冲区目标偏移和周围未覆盖字节。
- 设置 DXC 参数时，编译正式 `RHIUiOverlay.hlsl`，使用生产 UI 顶点布局绘制并回读已知 RGBA 像素。它能捕获颜色输入 location 不一致；未设置 DXC 时不执行此项。

Linux 还运行 `UploadContextUnit`，直接编译已有 UploadContextTests，包含新增的边界/整数溢出拒绝和合法末尾写入用例。本次为 **23/23**。CTest 共 **2/2**；不能将其与内部用例数相加计数，也不代表真实 Editor GUI 或完整 Vulkan 场景验证通过。
