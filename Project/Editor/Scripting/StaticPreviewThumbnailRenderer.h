#pragma once

#include "Assets/EditorThumbnailPreviewRenderer.h"

namespace NLS::Editor
{
// Renders static previews through managed StaticPreviewProvider scripts.
// The managed entry point runs on the calling (editor main) thread only.
class StaticPreviewThumbnailRenderer final : public IEditorThumbnailPreviewRenderer
{
public:
    /// @brief Checks whether a managed provider exists for this request.
    /// @param request Thumbnail request to test.
    /// @return True for GenericPreview requests with a registered provider.
    [[nodiscard]] bool Supports(const AssetThumbnailRequest& request) const override;

    /// @brief Renders the preview through the managed provider.
    /// @param request Thumbnail request to render.
    /// @return Completed preview result with RGBA pixels, or a failure diagnostic.
    EditorThumbnailPreviewResult Render(const AssetThumbnailRequest& request) override;
};
}
