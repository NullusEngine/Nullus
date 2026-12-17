#include "Scripting/StaticPreviewThumbnailRenderer.h"

#include "Scripting/EditorScriptHost.h"

#include <algorithm>
#include <array>
#include <limits>

namespace NLS::Editor
{
bool StaticPreviewThumbnailRenderer::Supports(const AssetThumbnailRequest& request) const
{
    return request.kind == AssetThumbnailKind::GenericPreview && EditorScriptHost::Get().FindStaticPreviewProvider(request.sourceAssetPath, request.artifactType) != nullptr;
}

EditorThumbnailPreviewResult StaticPreviewThumbnailRenderer::Render(const AssetThumbnailRequest& request)
{
    EditorThumbnailPreviewResult result;
    result.status = ThumbnailRenderStatus::Failed;

    const auto* provider = EditorScriptHost::Get().FindStaticPreviewProvider(request.sourceAssetPath, request.artifactType);
    if (provider == nullptr)
    {
        result.status = ThumbnailRenderStatus::Unsupported;
        result.diagnostic = "script-static-preview-unavailable";
        return result;
    }

    const auto* managed = EditorScriptHost::Get().GetManagedApi();
    if (managed == nullptr || managed->renderStaticPreview == nullptr)
    {
        result.diagnostic = "script-static-preview-unavailable";
        return result;
    }

    const uint32_t requestedSize = (std::clamp)(request.requestedSize, 1u, 4096u);
    const size_t capacity = static_cast<size_t>(requestedSize) * requestedSize * 4u;
    if (capacity > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
    {
        result.diagnostic = "script-static-preview-size-overflow";
        return result;
    }

    std::vector<uint8_t> buffer(capacity);
    std::array<char, 512u> diagnosticBuffer {};
    int32_t width = 0;
    int32_t height = 0;
    const int32_t written = managed->renderStaticPreview(
        provider->providerTypeName.c_str(),
        request.sourceAssetPath.c_str(),
        request.subAssetKey.c_str(),
        request.artifactPath.c_str(),
        static_cast<int32_t>(requestedSize),
        buffer.data(),
        static_cast<int32_t>(capacity),
        &width,
        &height,
        diagnosticBuffer.data(),
        static_cast<int32_t>(diagnosticBuffer.size()));
    if (written < 0 || width <= 0 || height <= 0)
    {
        const std::string diagnostic(diagnosticBuffer.data());
        result.diagnostic = diagnostic.empty() ? "script-static-preview-failed" : diagnostic;
        return result;
    }

    const size_t required = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    const size_t count = (std::min)(static_cast<size_t>(written), required);
    if (count < required)
    {
        result.diagnostic = "script-static-preview-truncated";
        return result;
    }
    result.rgbaPixels.assign(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(required));
    result.width = static_cast<uint32_t>(width);
    result.height = static_cast<uint32_t>(height);
    result.status = ThumbnailRenderStatus::Ready;
    return result;
}
}
