#include "UIFontAtlasUploader.h"

#include "Rendering/Context/DriverAccess.h"
#include "Rendering/RHI/Core/RHIResource.h"
#include "UI/Text/UIFontAtlas.h"
#include "UI/Text/UIFontTextShaper.h"

#include <Debug/Logger.h>

#include <algorithm>
#include <mutex>
#include <string_view>
#include <utility>

namespace NLS::Render
{
    // The atlas and its texture-id slot moved to the shared UI core. This
    // uploader stays in Render because it owns GPU resources, so it reaches
    // the core names explicitly rather than relying on the old namespace.
    using NLS::UI::ClearUiFontAtlasTextureId;
    using NLS::UI::SetUiFontAtlasTextureId;
    using NLS::UI::UIFontAtlas;
    using NLS::UI::UIFontAtlasPage;
    using NLS::UI::UiTextureId;
    using NLS::UI::UiTextureSynchronizationScope;
namespace
{
uint32_t PageStackOffset(const std::vector<UIFontAtlasPage>& pages, const uint32_t pageIndex)
{
    uint32_t offset = 0u;
    for (const auto& page : pages)
    {
        if (page.index == pageIndex)
            return offset;
        offset += page.height;
    }
    return offset;
}

uint32_t PageStackHeight(const std::vector<UIFontAtlasPage>& pages)
{
    uint32_t height = 0u;
    for (const auto& page : pages)
        height += page.height;
    return height;
}
}

UIFontAtlasImage BuildUIFontAtlasImage(const UIFontAtlas& atlas)
{
    UIFontAtlasImage image;
    const auto& pages = atlas.GetPages();
    if (pages.empty())
        return image;

    for (const auto& page : pages)
        image.width = (std::max)(image.width, page.width);
    image.height = PageStackHeight(pages);
    image.pageCount = static_cast<uint32_t>(pages.size());
    if (image.width == 0u || image.height == 0u)
        return image;

    image.rgba.assign(static_cast<size_t>(image.width) * image.height * 4u, 0u);
    for (const auto& page : pages)
    {
        const size_t expected = static_cast<size_t>(page.width) * page.height * 4u;
        if (page.pixels.size() != expected)
            continue;

        const uint32_t pageOffset = PageStackOffset(pages, page.index);
        for (uint32_t row = 0u; row < page.height; ++row)
        {
            const size_t sourceOffset = static_cast<size_t>(row) * page.width * 4u;
            const size_t destinationOffset =
                (static_cast<size_t>(pageOffset + row) * image.width) * 4u;
            std::copy(
                page.pixels.begin() + static_cast<std::ptrdiff_t>(sourceOffset),
                page.pixels.begin() + static_cast<std::ptrdiff_t>(sourceOffset + page.width * 4u),
                image.rgba.begin() + static_cast<std::ptrdiff_t>(destinationOffset));
        }
    }
    return image;
}


namespace
{
// Printable ASCII plus the space, pre-warmed so the very first upload already
// carries usable glyphs instead of an empty page.
constexpr std::string_view kDefaultUiFontPrewarmText =
    " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ"
    "[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~";
constexpr uint64_t kDefaultUiFontAssetId = 1u;
constexpr uint16_t kDefaultUiFontPixelSize = 16u;
}

namespace
{
std::vector<uint8_t> CopyAtlasRegion(const UIFontAtlasPage& page, const uint32_t x, const uint32_t y,
    const uint32_t width, const uint32_t height)
{
    std::vector<uint8_t> region(static_cast<size_t>(width) * height * 4u, 0u);
    for (uint32_t row = 0u; row < height; ++row)
    {
        const size_t sourceOffset = (static_cast<size_t>(y + row) * page.width + x) * 4u;
        const size_t destinationOffset = static_cast<size_t>(row) * width * 4u;
        std::copy(page.pixels.begin() + static_cast<std::ptrdiff_t>(sourceOffset),
            page.pixels.begin() + static_cast<std::ptrdiff_t>(sourceOffset + width * 4u),
            region.begin() + static_cast<std::ptrdiff_t>(destinationOffset));
    }
    return region;
}
}

namespace
{
// Hosts create one EditorUiOverlayPresenter (and therefore one uploader) per
// window, all pumping the same shared atlas and publishing through the single
// global texture-id slot. This process-wide record of the last completed (or
// in-flight) upload lets sibling instances adopt the published texture instead
// of each paying its own first full upload, and lets region updates land on
// the one texture every instance samples from.
struct SharedUploadedFontAtlas
{
    const UIFontAtlas* atlas = nullptr;
    const Driver* driver = nullptr;
    std::shared_ptr<RHITexture> texture;
    std::shared_ptr<RHITextureView> view;
    UiTextureId textureId {};
    uint64_t readyGeneration = 0u;
    uint64_t inFlightGeneration = 0u;
    uint32_t width = 0u;
    uint32_t height = 0u;
    std::shared_ptr<const std::vector<uint8_t>> coverage;
    uint32_t coverageWidth = 0u;
    uint32_t coverageHeight = 0u;
};

std::mutex& SharedUploadedMutex()
{
    static std::mutex mutex;
    return mutex;
}

SharedUploadedFontAtlas& SharedUploadedState()
{
    static SharedUploadedFontAtlas state;
    return state;
}

void MarkSharedUploadInFlight(const UIFontAtlas* atlas, const Driver* driver, const uint64_t generation)
{
    std::lock_guard lock(SharedUploadedMutex());
    auto& state = SharedUploadedState();
    state.atlas = atlas;
    state.driver = driver;
    state.inFlightGeneration = generation;
}

void ClearSharedUploadInFlight(const uint64_t generation)
{
    if (generation == 0u)
        return;
    std::lock_guard lock(SharedUploadedMutex());
    auto& state = SharedUploadedState();
    if (state.inFlightGeneration == generation)
        state.inFlightGeneration = 0u;
}

bool IsSharedUploadInFlight(const UIFontAtlas* atlas, const Driver* driver, const uint64_t generation)
{
    if (generation == 0u)
        return false;
    std::lock_guard lock(SharedUploadedMutex());
    const auto& state = SharedUploadedState();
    return state.atlas == atlas && state.driver == driver && state.inFlightGeneration == generation;
}
} // namespace

bool UIFontAtlasUploader::AdoptSharedUploadedAtlas(NLS::Render::Driver& driver, UIFontAtlas& atlas)
{
    SharedUploadedFontAtlas snapshot;
    {
        std::lock_guard lock(SharedUploadedMutex());
        snapshot = SharedUploadedState();
    }
    if (snapshot.atlas != &atlas || snapshot.driver != &driver || snapshot.texture == nullptr ||
        snapshot.view == nullptr || !snapshot.textureId.IsValid() || snapshot.readyGeneration == 0u)
        return false;

    const uint64_t generation = atlas.GetContentGeneration();
    // A published generation ahead of this atlas means the record belongs to a
    // previous atlas that occupied this address; behind ours means we are the
    // newer publisher. Neither may overwrite this instance.
    if (snapshot.readyGeneration > generation || snapshot.readyGeneration < m_readyGeneration)
        return false;

    const auto& pages = atlas.GetPages();
    if (pages.empty())
        return false;
    uint32_t stackWidth = 0u;
    uint32_t stackHeight = 0u;
    for (const auto& page : pages)
    {
        stackWidth = (std::max)(stackWidth, page.width);
        stackHeight += page.height;
    }
    if (snapshot.width != stackWidth || snapshot.height != stackHeight)
        return false;

    if (snapshot.texture == m_texture && snapshot.view == m_textureView)
    {
        if (snapshot.readyGeneration == m_readyGeneration)
            return false;
        m_readyGeneration = snapshot.readyGeneration;
        return true;
    }

    const auto textureId = NLS::Render::DriverUIAccess::RegisterUiTextureView(
        driver,
        snapshot.view,
        UiTextureSynchronizationScope::PreviousFrameOrStatic);
    if (!textureId.IsValid())
        return false;
    if (m_textureView != nullptr && m_textureView != snapshot.view)
    {
        NLS::Render::DriverUIAccess::ReleaseUiTextureView(driver, m_textureView);
    }
    m_texture = snapshot.texture;
    m_textureView = snapshot.view;
    m_textureId = textureId;
    m_width = snapshot.width;
    m_height = snapshot.height;
    m_readyGeneration = snapshot.readyGeneration;
    m_uploadedCoverage = snapshot.coverage != nullptr ? *snapshot.coverage : std::vector<uint8_t> {};
    m_uploadedCoverageWidth = snapshot.coverageWidth;
    m_uploadedCoverageHeight = snapshot.coverageHeight;
    m_usesAtlasPage = true;
    SetUiFontAtlasTextureId(textureId.value, textureId.generation);
    return true;
}

void UIFontAtlasUploader::PublishSharedUploadedAtlas(
    const NLS::Render::Driver& driver,
    const UIFontAtlas& atlas,
    const bool uploadedFullCoverage)
{
    std::lock_guard lock(SharedUploadedMutex());
    auto& state = SharedUploadedState();
    state.atlas = &atlas;
    state.driver = &driver;
    state.texture = m_texture;
    state.view = m_textureView;
    state.textureId = m_textureId;
    state.readyGeneration = m_readyGeneration;
    state.width = m_width;
    state.height = m_height;
    const bool coverageStale = state.coverage == nullptr ||
        state.coverageWidth != m_uploadedCoverageWidth ||
        state.coverageHeight != m_uploadedCoverageHeight;
    if (uploadedFullCoverage || coverageStale)
    {
        state.coverage = std::make_shared<const std::vector<uint8_t>>(m_uploadedCoverage);
        state.coverageWidth = m_uploadedCoverageWidth;
        state.coverageHeight = m_uploadedCoverageHeight;
    }
}

bool UIFontAtlasUploader::Pump(NLS::Render::Driver& driver, UIFontAtlas& atlas)
{
    if (!m_prewarmed && atlas.HasFontData())
    {
        (void)atlas.EnsureText(
            kDefaultUiFontAssetId,
            kDefaultUiFontPrewarmText,
            kDefaultUiFontPixelSize,
            1u,
            true);
        m_prewarmed = true;
    }

    if (m_requestId == 0u)
        (void)AdoptSharedUploadedAtlas(driver, atlas);

    if (m_requestId != 0u)
    {
        auto result = NLS::Render::DriverUIAccess::ConsumeUiRgba8TextureUploadResult(
            driver,
            m_requestId);
        if (result.ready)
        {
            const bool completedWasRegion = m_requestIsRegion;
            ClearSharedUploadInFlight(m_requestedGeneration);
            m_requestId = 0u;
            m_requestAgeFrames = 0u;
            const bool resultUsable =
                result.success && result.texture != nullptr && result.textureView != nullptr;
            if (resultUsable && completedWasRegion)
            {
                // A region upload targets the texture already registered here.
                // Re-registering the same view and then releasing it would
                // invalidate the very identity the region was meant to keep,
                // so the region only confirms the generation.
                m_texture = std::move(result.texture);
                m_textureView = std::move(result.textureView);
                m_pendingCoverage.clear();
                m_pendingCoverageWidth = 0u;
                m_pendingCoverageHeight = 0u;
                m_requestIsRegion = false;
                m_requestAtlasPageSize = 0u;
                m_readyGeneration = m_requestedGeneration;
                PublishSharedUploadedAtlas(driver, atlas, false);
            }
            else if (resultUsable)
            {
                const auto textureId = NLS::Render::DriverUIAccess::RegisterUiTextureView(
                    driver,
                    result.textureView,
                    UiTextureSynchronizationScope::PreviousFrameOrStatic);
                if (textureId.IsValid())
                {
                    if (m_textureView != nullptr)
                    {
                        NLS::Render::DriverUIAccess::ReleaseUiTextureView(
                            driver,
                            m_textureView);
                    }
                    m_texture = std::move(result.texture);
                    m_textureView = std::move(result.textureView);
                    m_textureId = textureId;
                    m_width = result.width;
                    m_height = result.height;
                    m_uploadedCoverage = std::move(m_pendingCoverage);
                    m_uploadedCoverageWidth = m_pendingCoverageWidth;
                    m_uploadedCoverageHeight = m_pendingCoverageHeight;
                    m_pendingCoverage.clear();
                    m_pendingCoverageWidth = 0u;
                    m_pendingCoverageHeight = 0u;
                    if (m_requestAtlasPageSize != 0u)
                        m_usesAtlasPage = true;
                    m_requestIsRegion = false;
                    m_requestAtlasPageSize = 0u;
                    m_readyGeneration = m_requestedGeneration;
                    SetUiFontAtlasTextureId(textureId.value, textureId.generation);
                    PublishSharedUploadedAtlas(driver, atlas, true);
                    NLS_LOG_INFO(
                        "[UIFontAtlas] uploaded glyph atlas: textureId=" +
                        std::to_string(textureId.value) + " size=" + std::to_string(m_width) +
                        "x" + std::to_string(m_height) + " contentGeneration=" +
                        std::to_string(m_readyGeneration));
                }
            }
            else
            {
                NLS_LOG_WARNING(
                    "[UIFontAtlas] glyph atlas upload failed for contentGeneration=" +
                    std::to_string(m_requestedGeneration) + ": " +
                    (result.diagnostic.empty() ? std::string("no diagnostic") : result.diagnostic));
                m_retryCooldownFrames = 60u;
            }
        }
        else
        {
            ++m_requestAgeFrames;
            // A dropped result must not pin the atlas forever.
            if (m_requestAgeFrames >= 120u)
            {
                NLS_LOG_WARNING(
                    "[UIFontAtlas] glyph atlas upload never completed; cancelling request " +
                    std::to_string(m_requestId) + " for contentGeneration=" +
                    std::to_string(m_requestedGeneration) + " and retrying");
                NLS::Render::DriverUIAccess::CancelUiRgba8TextureUpload(driver, m_requestId);
                ClearSharedUploadInFlight(m_requestedGeneration);
                m_requestId = 0u;
                m_requestAgeFrames = 0u;
            }
        }
    }

    if (m_retryCooldownFrames > 0u)
    {
        --m_retryCooldownFrames;
    }
    else if (m_requestId == 0u)
    {
        const uint64_t generation = atlas.GetContentGeneration();
        const bool needsUpload = generation != m_readyGeneration || atlas.HasDirtyRects();
        // Sibling uploader instances share one atlas, so never start a second
        // upload for a generation one of them is already uploading.
        if (!needsUpload)
            m_uploadCoalescer.Reset(generation);
        else if (!IsSharedUploadInFlight(&atlas, &driver, generation))
        {
            const auto& pages = atlas.GetPages();
            const bool atlasPageEligible = m_regionUploadsEnabled && m_texture != nullptr &&
                NLS::Render::DriverUIAccess::SupportsUiRgba8TextureAtlasRegionUploads(driver) &&
                m_height == PageStackHeight(pages);
            NLS::Render::DriverUIAccess::Rgba8TextureUploadRequest request;
            request.debugName = "UiFontAtlas";
            bool requestRegion = false;
            std::vector<NLS::UI::UIFontAtlasDirtyRect> dirtyRects;
            if (atlasPageEligible)
                dirtyRects = atlas.TakeDirtyRects();

            // A single dirty page is cheapest as a sub-rect update. If several pages
            // changed together, upload their stacked atlas once instead of serializing
            // one asynchronous request per page (which made a newly opened page reveal
            // its text over several frames).
            if (atlasPageEligible && dirtyRects.size() == 1u)
            {
                const auto& rect = dirtyRects.front();
                const auto pageIt = std::find_if(pages.begin(), pages.end(),
                    [&rect](const NLS::UI::UIFontAtlasPage& page)
                    { return page.index == rect.pageIndex; });
                if (pageIt != pages.end())
                {
                    request.width = rect.width;
                    request.height = rect.height;
                    request.rowPitch = rect.width * 4u;
                    request.slicePitch = rect.width * rect.height * 4u;
                    request.rgbaPixels = CopyAtlasRegion(*pageIt, rect.x, rect.y,
                        rect.width, rect.height);
                    request.targetTexture = m_texture;
                    request.targetTextureView = m_textureView;
                    request.targetX = rect.x;
                    request.targetY = PageStackOffset(pages, rect.pageIndex) + rect.y;
                    requestRegion = true;
                    m_requestIsRegion = true;
                    m_requestAtlasPageSize = 0u;
                }
            }

            // Region copies keep the texture identity and are recorded before
            // this frame's draw, so a new surface's glyphs appear in it. A full
            // upload replaces that identity (first upload or a new stack
            // height), so it already spans frames: defer it while glyphs keep
            // arriving, and one settled upload replaces the burst.
            if (requestRegion)
                m_uploadCoalescer.Reset(generation);
            const bool deferFullUpload =
                !requestRegion && m_uploadCoalescer.ShouldDeferUpload(generation);

            if (!requestRegion && !deferFullUpload)
            {
                auto image = BuildUIFontAtlasImage(atlas);
                if (image.width != 0u && image.height != 0u && !image.rgba.empty())
                {
                    m_requestIsRegion = false;
                    m_requestAtlasPageSize = 0u;
                    request.width = image.width;
                    request.height = image.height;
                    request.rgbaPixels = std::move(image.rgba);
                    (void)atlas.TakeDirtyRects();
                    m_pendingCoverageWidth = image.width;
                    m_pendingCoverageHeight = image.height;
                    m_pendingCoverage.resize(
                        static_cast<size_t>(image.width) * image.height);
                    for (size_t pixel = 0u; pixel < m_pendingCoverage.size(); ++pixel)
                        m_pendingCoverage[pixel] = request.rgbaPixels[pixel * 4u + 3u];
                }
            }

            if (request.width != 0u && request.height != 0u && !request.rgbaPixels.empty())
            {
                if (requestRegion)
                {
                    m_pendingCoverage.clear();
                    m_pendingCoverageWidth = 0u;
                    m_pendingCoverageHeight = 0u;
                }
                const uint32_t requestWidth = request.width;
                const uint32_t requestHeight = request.height;
                const size_t requestByteCount = request.rgbaPixels.size();
                m_requestedGeneration = generation;
                m_requestId = NLS::Render::DriverUIAccess::RequestUiRgba8TextureUpload(
                    driver,
                    std::move(request));
                if (m_requestId == 0u)
                {
                    NLS_LOG_WARNING(
                        "[UIFontAtlas] glyph atlas upload request was rejected for "
                        "contentGeneration=" + std::to_string(generation) + " size=" +
                        std::to_string(requestWidth) + "x" + std::to_string(requestHeight));
                    m_retryCooldownFrames = 60u;
                }
                else
                {
                    MarkSharedUploadInFlight(&atlas, &driver, m_requestedGeneration);
                    if (requestRegion)
                        ++m_regionUploadCount;
                    else
                        ++m_fullUploadCount;
                    m_uploadedByteCount += static_cast<uint64_t>(requestByteCount);
                }
            }
        }
    }

    return m_textureId.IsValid();
}

bool UIFontAtlasUploader::Flush(NLS::Render::Driver& driver, UIFontAtlas& atlas)
{
    // First Pump absorbs the prewarm (which advances the generation) and any
    // completed sibling upload; anchoring the coalescer at the generation
    // observed afterwards makes the second Pump issue immediately instead of
    // deferring a burst the caller wants recorded in this frame's commands.
    (void)Pump(driver, atlas);
    m_uploadCoalescer.Reset(atlas.GetContentGeneration());
    (void)Pump(driver, atlas);
    return m_textureId.IsValid();
}

void UIFontAtlasUploader::Release(NLS::Render::Driver& driver)
{
    if (m_requestId != 0u)
    {
        NLS::Render::DriverUIAccess::CancelUiRgba8TextureUpload(driver, m_requestId);
        ClearSharedUploadInFlight(m_requestedGeneration);
        m_requestId = 0u;
    }
    {
        std::lock_guard lock(SharedUploadedMutex());
        auto& shared = SharedUploadedState();
        if (m_textureView != nullptr && shared.view == m_textureView)
            shared = SharedUploadedFontAtlas {};
    }
    m_uploadCoalescer = UIFontAtlasUploadCoalescer {};
    if (m_textureView != nullptr)
    {
        NLS::Render::DriverUIAccess::ReleaseUiTextureView(driver, m_textureView);
        m_textureView.reset();
    }
    m_texture.reset();
    m_textureId = {};
    m_readyGeneration = 0u;
    m_width = 0u;
    m_height = 0u;
    m_uploadedCoverage.clear();
    m_uploadedCoverageWidth = 0u;
    m_uploadedCoverageHeight = 0u;
    m_pendingCoverage.clear();
    m_pendingCoverageWidth = 0u;
    m_pendingCoverageHeight = 0u;
    ClearUiFontAtlasTextureId();
}

uint8_t UIFontAtlasUploader::SampleUploadedCoverage(const uint32_t x, const uint32_t y) const
{
    if (x >= m_uploadedCoverageWidth || y >= m_uploadedCoverageHeight)
        return 0u;
    const auto index = static_cast<size_t>(y) * m_uploadedCoverageWidth + x;
    return index < m_uploadedCoverage.size() ? m_uploadedCoverage[index] : 0u;
}
}
