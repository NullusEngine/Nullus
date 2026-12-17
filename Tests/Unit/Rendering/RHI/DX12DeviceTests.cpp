#if defined(_WIN32)
    #include "Rendering/RHI/Backends/DX12/DX12Device.h"

    #include <gtest/gtest.h>

TEST(DX12DeviceTests, UsesThePreferredHighPerformanceAdapterEvenWithoutDisplayOutputs)
{
    const auto resources = NLS::Render::CreateDX12DeviceResources(false);
    if (!resources.factory)
        GTEST_SKIP() << "DXGI factory unavailable";

    Microsoft::WRL::ComPtr<IDXGIAdapter1> preferred;
    if (FAILED(resources.factory->EnumAdapterByGpuPreference(
            0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&preferred))))
        GTEST_SKIP() << "DXGI does not expose a high-performance adapter";

    DXGI_ADAPTER_DESC1 expected{};
    ASSERT_TRUE(SUCCEEDED(preferred->GetDesc1(&expected)));
    if ((expected.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
        GTEST_SKIP() << "The preferred adapter is software";

    Microsoft::WRL::ComPtr<ID3D12Device> device;
    if (FAILED(D3D12CreateDevice(preferred.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))))
        GTEST_SKIP() << "The preferred adapter does not support DX12";
    D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_0};
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) || model.HighestShaderModel < D3D_SHADER_MODEL_6_0)
        GTEST_SKIP() << "The preferred adapter does not support Shader Model 6";

    ASSERT_TRUE(resources.IsValid()) << resources.creationDiagnostics;
    const auto actual = resources.device->GetAdapterLuid();
    EXPECT_EQ(actual.LowPart, expected.AdapterLuid.LowPart);
    EXPECT_EQ(actual.HighPart, expected.AdapterLuid.HighPart);
}
#endif
