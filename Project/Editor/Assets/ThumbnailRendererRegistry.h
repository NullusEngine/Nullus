#pragma once

#include "Assets/EditorThumbnailPreviewRenderer.h"

#include <memory>
#include <unordered_map>

namespace NLS::Editor
{
class ThumbnailRendererRegistry final : public IEditorThumbnailPreviewRenderer
{
public:
    void Register(
        AssetThumbnailKind kind,
        std::shared_ptr<IEditorThumbnailPreviewRenderer> renderer);
    void Unregister(AssetThumbnailKind kind);
    void Clear();

    [[nodiscard]] bool Supports(const AssetThumbnailRequest& request) const override;
    /// @brief Forwards a visible asset to the renderer's background preparation queue.
    /// @param request Asset whose immutable preview inputs may be prepared early.
    void PrefetchPreviewResources(const AssetThumbnailRequest& request) override;
    EditorThumbnailPreviewResourcePumpResult PumpResources(
        const AssetThumbnailRequest& request) override;
    EditorThumbnailPreviewResult Render(const AssetThumbnailRequest& request) override;
    EditorThumbnailPreviewSubmitResult SubmitPreview(
        const AssetThumbnailRequest& request) override;
    EditorThumbnailPreviewSubmitResult SubmitPreparedPreview(
        const AssetThumbnailRequest& request) override;
    std::vector<EditorThumbnailPreviewCompletedReadback> PollCompletedReadbacks(
        size_t maxCount) override;
    /// @brief Releases one-shot inputs through their registered renderer.
    /// @param request Preview whose pixels have been consumed.
    void ReleaseCompletedPreviewResources(const AssetThumbnailRequest& request) override;
    /// @brief Reports whether any registered kind has an independent completion path.
    /// @return True if at least one renderer can retire readbacks through polling.
    bool SupportsAsynchronousReadbackPolling() const override;
    /// @brief Checks how to retire a particular kind of preview.
    /// @param kind Asset kind used to dispatch the submission.
    /// @return True if its renderer can retire a readback without another submission.
    bool SupportsAsynchronousReadbackPollingFor(AssetThumbnailKind kind) const override;
    bool OrphanReadback(
        const EditorThumbnailPreviewReadbackTicket& ticket) override;

private:
    [[nodiscard]] std::shared_ptr<IEditorThumbnailPreviewRenderer> Find(
        AssetThumbnailKind kind) const;

    std::unordered_map<AssetThumbnailKind, std::shared_ptr<IEditorThumbnailPreviewRenderer>> m_renderers;
};
} // namespace NLS::Editor
