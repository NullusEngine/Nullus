#include "UI/EditorUiOverlayPresenter.h"

#include "UI/EditorFloatingWindowChrome.h"

#include <Profiling/Profiler.h>
#include <Rendering/Context/DriverAccess.h>
#include <Rendering/UI/RHIUiOverlayRenderer.h>
#include <UI/Rendering/UIDrawSnapshotAdapter.h>
#include <UI/Panels/Panel.h>
#include <UI/Text/UIFontAtlas.h>
#include <UI/Text/UIFontTextShaper.h>
#include "UI/EditorViewHost.h"

namespace NLS::Editor
{
std::shared_ptr<UI::UiDrawDataSnapshot> EditorUiOverlayPresenter::BuildFrame(EditorViewHost& host,
    Maths::Vector2 windowSize, Maths::Vector2 framebufferSize, uint64_t frameId,
    UI::UIDrawSnapshot* commandSource)
{
    UI::UIDrawSnapshot frame;
    frame.frameId = frameId;
    if (windowSize.x <= 0 || windowSize.y <= 0 || framebufferSize.x <= 0 || framebufferSize.y <= 0)
    {
        // A zero-size surface is transient (startup before the window is shown, minimize):
        // reset pane input state but do not kill an in-progress dock drag, which the next
        // sized frame resumes.
        host.CancelInput(false);
        return {};
    }
    host.BuildFrame(frame, frameId);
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

void EditorUiOverlayPresenter::Render(Render::Driver& driver, EditorViewHost& host,
    Maths::Vector2 windowSize, Maths::Vector2 framebufferSize, uint64_t frameId)
{
    UI::UIDrawSnapshot commandSource;
    commandSource.frameId = frameId;
    if (windowSize.x > 0.0f && windowSize.y > 0.0f && framebufferSize.x > 0.0f && framebufferSize.y > 0.0f)
        host.BuildFrame(commandSource, frameId);
    PublishFrame(driver, std::move(commandSource), windowSize, framebufferSize, frameId);
}

void EditorUiOverlayPresenter::RenderPanelWithChrome(Render::Driver& driver, UI::Panel& panel,
    const std::string& title, Maths::Vector2 windowSize, Maths::Vector2 framebufferSize,
    uint64_t frameId, const float chromeHeight, const bool menuOpen,
    const Maths::Vector2 menuPosition, const int menuHighlighted, const bool windowMaximized)
{
    UI::UIDrawSnapshot frame;
    frame.frameId = frameId;
    const float contentHeight = (std::max)(1.0f, windowSize.y - chromeHeight);
    if (windowSize.x > 0.0f && contentHeight > 0.0f)
        (void)panel.RepaintAt(windowSize.x, contentHeight, frameId, frame);
    // Shift the panel's retained geometry below the tab strip. Vertices, clips and text runs all live
    // in the same top-left space, so they move together.
    for (auto& vertex : frame.vertices)
        vertex.position[1] += chromeHeight;
    for (auto& clip : frame.clips)
    {
        clip.top += chromeHeight;
        clip.bottom += chromeHeight;
    }
    for (auto& run : frame.textRuns)
        run.y += chromeHeight;

    // Dock chrome: full strip background, then the single active tab for this panel.
    frame.AddQuad(0.0f, 0.0f, windowSize.x, chromeHeight, { 0.145f, 0.15f, 0.17f, 1.0f },
        UI::UIClipIndexNone, 0u, 0u);
    frame.AddQuad(0.0f, chromeHeight - 1.0f, windowSize.x, chromeHeight,
        { 0.06f, 0.06f, 0.07f, 1.0f }, UI::UIClipIndexNone, 0u, 1u);
    const float tabWidth = (std::min)((std::max)(90.0f, 10.0f + static_cast<float>(title.size()) * 7.0f),
        (std::max)(90.0f, windowSize.x - 8.0f - kFloatingWindowButtonsWidth));
    frame.AddQuad(2.0f, 1.0f, 2.0f + tabWidth, chromeHeight - 1.0f,
        { 0.20f, 0.205f, 0.235f, 1.0f }, UI::UIClipIndexNone, 0u, 2u);
    frame.AddQuad(2.0f, chromeHeight - 2.0f, 2.0f + tabWidth, chromeHeight - 1.0f,
        { 0.36f, 0.62f, 0.96f, 1.0f }, UI::UIClipIndexNone, 0u, 3u);

    UI::UIDrawTextRun run;
    run.text = title;
    run.x = 10.0f;
    run.y = 3.0f;
    run.width = (std::max)(1.0f, tabWidth - 16.0f);
    run.height = (std::min)(18.0f, chromeHeight);
    run.fontSize = 12.0f;
    run.fontPixelSize = 12u;
    run.color = { 0.93f, 0.93f, 0.95f, 1.0f };
    run.clipIndex = UI::UIClipIndexNone;
    run.sortKey = 4u;
    run.batchAnchor = static_cast<uint32_t>(frame.batches.size());
    frame.AddTextRun(std::move(run));

    // Self-drawn caption buttons: minimize, maximize/restore, close. The native window is borderless,
    // so these are the only window controls a floating panel has.
    {
        const std::array<float, 4> icon{ 0.80f, 0.81f, 0.83f, 1.0f };
        for (int index = 0; index < 3; ++index)
        {
            const auto rect = FloatingWindowButtonRect(windowSize.x,
                static_cast<FloatingWindowButton>(index));
            if (rect.x < 0.0f || rect.x + rect.width > windowSize.x + 0.5f)
                continue;
            const float centreX = rect.x + rect.width * 0.5f;
            const float centreY = rect.y + rect.height * 0.5f;
            if (index == static_cast<int>(FloatingWindowButton::Minimize))
            {
                frame.AddQuad(centreX - 4.0f, centreY, centreX + 4.0f, centreY + 1.0f,
                    icon, UI::UIClipIndexNone, 0u, 5u);
            }
            else if (index == static_cast<int>(FloatingWindowButton::Maximize))
            {
                frame.AddQuad(centreX - 4.0f, centreY - 4.0f, centreX + 4.0f, centreY - 3.0f,
                    icon, UI::UIClipIndexNone, 0u, 5u);
                frame.AddQuad(centreX - 4.0f, centreY + 3.0f, centreX + 4.0f, centreY + 4.0f,
                    icon, UI::UIClipIndexNone, 0u, 5u);
                frame.AddQuad(centreX - 4.0f, centreY - 4.0f, centreX - 3.0f, centreY + 4.0f,
                    icon, UI::UIClipIndexNone, 0u, 5u);
                frame.AddQuad(centreX + 3.0f, centreY - 4.0f, centreX + 4.0f, centreY + 4.0f,
                    icon, UI::UIClipIndexNone, 0u, 5u);
            }
            else
            {
                UI::UIDrawTextRun close;
                close.text = "x";
                close.x = centreX - 3.0f;
                close.y = rect.y + 3.0f;
                close.width = 8.0f;
                close.height = chromeHeight;
                close.fontSize = 12.0f;
                close.fontPixelSize = 12u;
                close.color = { 0.90f, 0.90f, 0.92f, 1.0f };
                close.clipIndex = UI::UIClipIndexNone;
                close.sortKey = 5u;
                close.batchAnchor = static_cast<uint32_t>(frame.batches.size());
                frame.AddTextRun(std::move(close));
            }
        }
    }

    if (menuOpen && windowSize.x > 0.0f && windowSize.y > chromeHeight && menuPosition.x >= 0.0f)
    {
        // Tab context menu: two rows (maximize/restore and close) anchored at the click point.
        constexpr float itemHeight = 24.0f;
        const float menuWidth = (std::min)(160.0f, windowSize.x - 8.0f);
        const float menuHeight = itemHeight * 2.0f + 4.0f;
        const float menuX = (std::clamp)(menuPosition.x, 4.0f,
            (std::max)(4.0f, windowSize.x - menuWidth - 4.0f));
        const float menuY = (std::clamp)(menuPosition.y, chromeHeight + 2.0f,
            (std::max)(chromeHeight + 2.0f, windowSize.y - menuHeight - 2.0f));
        frame.AddQuad(menuX - 2.0f, menuY - 2.0f, menuX + menuWidth + 2.0f, menuY + menuHeight + 2.0f,
            { 0.06f, 0.06f, 0.07f, 0.98f }, UI::UIClipIndexNone, 0u, 1000u);
        frame.AddQuad(menuX, menuY, menuX + menuWidth, menuY + menuHeight,
            { 0.14f, 0.145f, 0.17f, 0.98f }, UI::UIClipIndexNone, 0u, 1001u);
        const std::array<const char*, 2> items{ windowMaximized ? "Restore" : "Maximize", "Close" };
        for (uint32_t index = 0u; index < items.size(); ++index)
        {
            const float itemTop = menuY + 2.0f + itemHeight * static_cast<float>(index);
            if (menuHighlighted == static_cast<int>(index))
                frame.AddQuad(menuX + 1.0f, itemTop, menuX + menuWidth - 1.0f, itemTop + itemHeight,
                    { 0.26f, 0.35f, 0.55f, 1.0f }, UI::UIClipIndexNone, 0u, 1002u);
            UI::UIDrawTextRun itemRun;
            itemRun.text = items[index];
            itemRun.x = menuX + 10.0f;
            itemRun.y = itemTop + 4.0f;
            itemRun.width = menuWidth - 20.0f;
            itemRun.height = itemHeight - 6.0f;
            itemRun.fontSize = 12.0f;
            itemRun.fontPixelSize = 12u;
            itemRun.color = { 0.93f, 0.93f, 0.95f, 1.0f };
            itemRun.clipIndex = UI::UIClipIndexNone;
            itemRun.sortKey = 1003u + index;
            itemRun.batchAnchor = static_cast<uint32_t>(frame.batches.size());
            frame.AddTextRun(std::move(itemRun));
        }
    }

    PublishFrame(driver, std::move(frame), windowSize, framebufferSize, frameId);
}

void EditorUiOverlayPresenter::RenderSnapshot(Render::Driver& driver, UI::UIDrawSnapshot frame,
    Maths::Vector2 windowSize, Maths::Vector2 framebufferSize, uint64_t frameId)
{
    PublishFrame(driver, std::move(frame), windowSize, framebufferSize, frameId);
}

void EditorUiOverlayPresenter::PublishFrame(Render::Driver& driver, UI::UIDrawSnapshot frame,
    Maths::Vector2 windowSize, Maths::Vector2 framebufferSize, uint64_t frameId)
{
    if (!frame.textRuns.empty())
    {
        NLS_PROFILE_NAMED_SCOPE("EditorUI::ExpandText");
        NLS::UI::AppendTextQuadGeometry(frame, frameId);
    }
    // Panels that finalized their own paint order already did this; a frame assembled here (a dock tab strip, a
    // floating window, a merged overlay) may not have, and an open dropdown list in it still has to land above the
    // rows it covers.
    frame.FinalizePaintOrder();
    const UI::UiTextureId fontTexture = UI::HasUiFontAtlasTextureId()
        ? UI::UiTextureId{ UI::GetUiFontAtlasTextureId(), UI::GetUiFontAtlasTextureGeneration() }
        : UI::UiTextureId{};
    const auto whitePixelUv = fontTexture.IsValid() ? UI::GetSharedUIFontAtlas().GetWhitePixelUv() : std::array<float, 2>{};
    const auto frameMetadataForWindow = [&]
    {
        NLS_PROFILE_NAMED_SCOPE("EditorUI::BuildWindowStream");
        return m_frameCache.Build(std::move(frame), windowSize, framebufferSize, frameId, fontTexture, whitePixelUv);
    };
    auto frameMetadata = frameMetadataForWindow();
    Render::DriverUIAccess::PublishUiRenderCommands(driver,
                                                    std::static_pointer_cast<const Render::RHIUiCommandStreamSnapshot>(frameMetadata->commandStream));
    Render::DriverUIAccess::PublishUiDrawDataSnapshot(driver, std::move(frameMetadata));
}

void EditorUiOverlayPresenter::Release(Render::Driver& driver)
{
    Render::DriverUIAccess::PublishUiDrawDataSnapshot(driver, nullptr);
}
}
