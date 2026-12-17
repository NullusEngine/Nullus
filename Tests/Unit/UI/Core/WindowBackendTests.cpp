#include "UI/Core/EntityId.h"
#include "UI/Panels/DefaultWindowBackend.h"
#include "UI/Panels/PanelWindowBackend.h"
#include "UI/Panels/PanelView.h"
#include "UI/Panels/Panel.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(EntityIdTests, EncodeDecodeAndLegacyConversion)
{
    const auto id = EntityId::Decode(EntityId{ 7u, 3u }.Encode());
    EXPECT_EQ(id.index, 7u);
    EXPECT_EQ(id.version, 3u);
    EXPECT_TRUE(id.IsValid());
    EXPECT_FALSE(EntityId::Invalid().IsValid());
    EXPECT_EQ(EntityId::FromLegacy(42).index, 42u);
    EXPECT_FALSE(EntityId::FromLegacy(0).IsValid());
}

TEST(DefaultWindowBackendTests, RepaintBuildsSnapshotAndRenderReplaysCommands)
{
    DefaultWindowBackend backend(EntityId{ 2u, 1u });
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->SetBackgroundColor({ 0.1f, 0.2f, 0.3f, 1.0f });
    UILayoutParams layout;
    layout.size = { 100.0f, 50.0f };
    root->SetLayout(layout);
    backend.SetRoot(std::move(root));
    backend.SetSettings({ 100.0f, 50.0f, 1.0f, 1u });

    EXPECT_TRUE(backend.Repaint());
    EXPECT_EQ(backend.GetEntityId().index, 2u);
    EXPECT_GE(backend.GetPanel()->GetRenderTree().GetCommandCount(), 1u);

    std::size_t rendered = 0u;
    backend.Render([&rendered](const UIRenderCommand&) { ++rendered; });
    EXPECT_EQ(rendered, backend.GetPanel()->GetRenderTree().GetCommandCount());
}
}

namespace
{
class BackendTestPanel final : public NLS::UI::Panel
{
public:
    BackendTestPanel() : Panel(NLS::UI::PanelSpec{ "TestPanel", "TestPanel" }) {}
    std::unique_ptr<NLS::UI::UIElement> BuildContent(float, float) override
    {
        auto root = std::make_unique<NLS::UI::UIElement>(NLS::UI::UIElementType::Panel, "root");
        root->SetBackgroundColor({ 0.1f, 0.2f, 0.3f, 1.0f });
        NLS::UI::UILayoutParams layout;
        layout.size = { 100.0f, 50.0f };
        root->SetLayout(layout);
        return root;
    }
};
}

TEST(PanelWindowBackendTests, RepaintAndRenderAreSeparatePhases)
{
    BackendTestPanel panel;
    PanelWindowBackend backend(panel, EntityId{ 3u, 1u });
    backend.SetViewport(100.0f, 50.0f, 1.0f, 1u);
    EXPECT_TRUE(backend.Repaint());
    EXPECT_NE(backend.GetPanel(), nullptr);
    const auto commands = backend.GetPanel()->GetRenderTree().GetCommandCount();
    EXPECT_GE(commands, 1u);

    std::size_t rendered = 0u;
    backend.Render([&rendered](const UIRenderCommand&) { ++rendered; });
    EXPECT_EQ(rendered, commands);

    // Render only replays; it must not build a new frame.
    const auto snapshotFrame = backend.GetSnapshot().frameId;
    backend.Render([&rendered](const UIRenderCommand&) { ++rendered; });
    EXPECT_EQ(backend.GetSnapshot().frameId, snapshotFrame);
}

TEST(PanelWindowBackendTests, PanelViewUsesTheBackendForRepaintAndRender)
{
    BackendTestPanel panel;
    PanelView view(panel, EntityId{ 4u, 1u });
    view.SetRect({ 0.0f, 0.0f, 100.0f, 50.0f });
    UIDrawSnapshot snapshot;
    EXPECT_TRUE(view.BuildFrame(snapshot, 7u));
    EXPECT_EQ(snapshot.frameId, 7u);

    std::size_t rendered = 0u;
    view.Render([&rendered](const UIRenderCommand&) { ++rendered; });
    EXPECT_GE(rendered, 1u);
    EXPECT_FALSE(view.ProcessEvent(EntityId{ 4u, 2u }, UIInputEvent{}));
}
