#include "Core/LauncherUiPresenter.h"

#include <Rendering/Context/DriverAccess.h>
#include <Rendering/UI/RHIUiOverlayRenderer.h>
#include <UI/Rendering/UIDrawSnapshotAdapter.h>
#include <UI/Rendering/UIRenderCommandAdapter.h>
#include <UI/Rendering/UIRenderTreeManager.h>
#include <UI/Text/UIFontAtlas.h>
#include <UI/Text/UIFontTextShaper.h>

namespace NLS
{
std::shared_ptr<UI::UiDrawDataSnapshot> LauncherUiPresenter::BuildFrame(UI::GUIView& view,
    Maths::Vector2 windowSize, Maths::Vector2 framebufferSize, uint64_t frameId,
    UI::UIDrawSnapshot* commandSource)
{
    view.SetRect({ 0.0f, 0.0f, windowSize.x, windowSize.y });
    UI::UIDrawSnapshot frame;
    frame.frameId = frameId;
    if (windowSize.x <= 0 || windowSize.y <= 0 || framebufferSize.x <= 0 || framebufferSize.y <= 0)
    {
        view.CancelInput();
        return {};
    }

    view.BuildFrame(frame, frameId);
    if (commandSource != nullptr)
        *commandSource = frame;
    UI::UIDrawSnapshotUvOptions uv;
    if (UI::HasUiFontAtlasTextureId())
    {
        uv.whitePixelUv = UI::GetSharedUIFontAtlas().GetWhitePixelUv();
        uv.untexturedTextureId = UI::GetUiFontAtlasTextureId();
        uv.untexturedTextureGeneration = UI::GetUiFontAtlasTextureGeneration();
    }
    auto snapshot = UI::AdaptUIDrawSnapshot(frame, uv);
    snapshot->framebufferScale[0] = framebufferSize.x / windowSize.x;
    snapshot->framebufferScale[1] = framebufferSize.y / windowSize.y;
    snapshot->contentSignature = UI::ComputeUiDrawDataContentSignature(*snapshot);
    return snapshot;
}


LauncherUiRenderResult LauncherUiPresenter::Render(Render::Driver& driver, UI::GUIView& view,
    Maths::Vector2 windowSize, Maths::Vector2 framebufferSize, uint64_t frameId,
    const bool rebuildUi, const bool redrawUi, const float pixelsPerPoint)
{
    auto& atlas = UI::GetSharedUIFontAtlas();
    const float viewScale = pixelsPerPoint > 0.0f ? pixelsPerPoint : 1.0f;
    // The overlay uploads each atlas page itself, so "ready" only means the
    // atlas has a page whose white texel untextured quads can sample.
    const auto fontsAreReady = [&]
    {
        return !atlas.GetPages().empty();
    };
    if (windowSize.x <= 0.0f || windowSize.y <= 0.0f || framebufferSize.x <= 0.0f || framebufferSize.y <= 0.0f)
        return LauncherUiRenderResult::NoChange;

    UI::UIDrawSnapshot commandSource;
    commandSource.frameId = frameId;
    bool frameBuilt = false;
    const auto buildFrame = [&](const bool rebuildContent)
    {
        view.SetRect({ 0.0f, 0.0f, windowSize.x, windowSize.y });
        return view.BuildFrame(commandSource, frameId, rebuildContent);
    };

    const uint64_t atlasGenerationBeforeBuild = atlas.GetContentGeneration();
    const bool wasWaitingForFontSync = m_fontAtlasSyncPending;
    if (redrawUi)
    {
        frameBuilt = buildFrame(rebuildUi);
        if (!frameBuilt)
            return LauncherUiRenderResult::NoChange;
    }

    // Building the frame rasterizes this page's glyphs; a generation change is
    // what makes the new glyphs worth publishing.
    const bool readyGenerationChanged =
        atlas.GetContentGeneration() != atlasGenerationBeforeBuild;

    const auto publishFrame = [&](const UI::UiTextureId fontTexture)
    {
        auto& renderTree = view.GetBackend().GetRenderTree();
        auto frame = UI::BuildUIRenderCommandMetadata(
            renderTree.GetCommands(), windowSize, framebufferSize, frameId, fontTexture);
        if (frame == nullptr)
            return false;

        auto commands = std::make_shared<Render::RHIUiCommandStreamSnapshot>();
        commands->commands = renderTree.GetCommands();
        commands->device = renderTree.GetDevice();
        commands->shaderInfos = renderTree.GetShaderInfos();
        commands->clipTexture = renderTree.GetClipTexture();
        commands->textRuns = renderTree.GetTextRuns();
        commands->maskLayers = renderTree.GetMaskLayers();
        commands->maskStacks = renderTree.GetMaskStacks();
        commands->params.frameId = frameId;
        commands->params.viewportWidth = static_cast<uint32_t>(windowSize.x);
        commands->params.viewportHeight = static_cast<uint32_t>(windowSize.y);
        // Layout is in logical points, so the overlay magnifies by the resolved pixel scale rather
        // than by framebuffer/client (which is 1 on a per-monitor-DPI-aware Win32 window).
        commands->params.dpiScale = viewScale;
        commands->params.framebufferScaleY = viewScale;
        commands->params.adaptOptions.whitePixelUv = atlas.GetWhitePixelUv();
        commands->params.adaptOptions.untexturedTextureId = UI::MakeUiFontAtlasTextureId(0u);
        commands->params.adaptOptions.untexturedTextureGeneration = 1u;
        commands->contentSignature = frame->contentSignature;
        frame->commandStream = commands;
        m_lastPublishedCommands = commands;
        m_lastPublishedSnapshot = frame;
        Render::DriverUIAccess::PublishUiRenderCommands(driver, std::move(commands));
        Render::DriverUIAccess::PublishUiDrawDataSnapshot(driver, std::move(frame));
        return true;
    };
    const auto republishLastFrame = [&]
    {
        if (m_lastPublishedSnapshot == nullptr || m_lastPublishedCommands == nullptr)
            return false;

        // UI-only frames consume their snapshot after queue admission. While the
        // atlas upload is in flight, publish the same immutable content with
        // this frame's id so the next overlay pass can poll completion.
        auto frame = std::make_shared<UI::UiDrawDataSnapshot>(*m_lastPublishedSnapshot);
        auto commands = std::make_shared<Render::RHIUiCommandStreamSnapshot>(*m_lastPublishedCommands);
        frame->frameId = frameId;
        commands->params.frameId = frameId;
        frame->commandStream = commands;
        m_lastPublishedCommands = commands;
        m_lastPublishedSnapshot = frame;
        Render::DriverUIAccess::PublishUiRenderCommands(driver, std::move(commands));
        Render::DriverUIAccess::PublishUiDrawDataSnapshot(driver, std::move(frame));
        return true;
    };

    if (!frameBuilt && wasWaitingForFontSync && !fontsAreReady())
    {
        if (republishLastFrame())
            return LauncherUiRenderResult::PendingFontUpload;

        // Recover if the first staging snapshot could not be published.
        frameBuilt = buildFrame(false);
        if (!frameBuilt)
            return LauncherUiRenderResult::PendingFontUpload;
    }

    const bool shouldBuildFrame = !frameBuilt &&
        (wasWaitingForFontSync || readyGenerationChanged);
    if (shouldBuildFrame)
    {
        frameBuilt = buildFrame(false);
        if (!frameBuilt)
            return LauncherUiRenderResult::NoChange;
    }
    else if (!frameBuilt && !fontsAreReady())
    {
        // The atlas can also be dirtied by a text producer outside this presenter.
        // Continue pumping it and keep the currently published frame intact.
        m_fontAtlasSyncPending = true;
        return LauncherUiRenderResult::PendingFontUpload;
    }
    else if (!frameBuilt)
    {
        return LauncherUiRenderResult::NoChange;
    }

    if (!fontsAreReady())
    {
        m_fontAtlasSyncPending = true;
        // No page exists yet, so there is nothing for untextured quads to sample.
        // Publish one staging frame while the native window is still hidden and
        // retry next frame; page uploads then happen on the render thread.
        if (m_lastPublishedSnapshot != nullptr)
            (void)republishLastFrame();
        else if (publishFrame(UI::UiTextureId{}))
            m_hasPublishedUiFrame = true;
        return LauncherUiRenderResult::PendingFontUpload;
    }
    m_fontAtlasSyncPending = false;
    if (!publishFrame(UI::UiTextureId{}))
        return LauncherUiRenderResult::NoChange;
    m_hasPublishedUiFrame = true;
    return LauncherUiRenderResult::Published;
}

void LauncherUiPresenter::Release(Render::Driver& driver)
{
    Render::DriverUIAccess::PublishUiDrawDataSnapshot(driver, nullptr);
    m_lastPublishedCommands.reset();
    m_lastPublishedSnapshot.reset();
    m_fontAtlasSyncPending = false;
    m_hasPublishedUiFrame = false;
}
}
