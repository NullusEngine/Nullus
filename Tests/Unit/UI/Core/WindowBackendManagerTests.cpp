#include "UI/Panels/DefaultWindowBackend.h"
#include "UI/Panels/GUIView.h"
#include "UI/Panels/WindowBackendManager.h"

#include <gtest/gtest.h>

namespace
{
using namespace NLS::UI;

TEST(WindowBackendManagerTests, CreatesAddressesAndReplaysBackends)
{
    WindowBackendManager manager;
    auto first = std::make_unique<DefaultWindowBackend>(EntityId{ 1u, 1u });
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->SetBackgroundColor({ 0.2f, 0.2f, 0.2f, 1.0f });
    UILayoutParams layout;
    layout.size = { 40.0f, 40.0f };
    root->SetLayout(layout);
    first->SetRoot(std::move(root));
    first->SetSettings({ 40.0f, 40.0f, 1.0f, 1u });

    auto* created = manager.Create(EntityId{ 1u, 1u }, std::move(first));
    EXPECT_NE(created, nullptr);
    EXPECT_NE(manager.Find(EntityId{ 1u, 1u }), nullptr);
    EXPECT_EQ(manager.Create(EntityId{ 1u, 1u }, nullptr), nullptr);

    manager.RepaintAll();
    std::size_t rendered = 0u;
    manager.RenderAll([&rendered](const UIRenderCommand&) { ++rendered; });
    EXPECT_GE(rendered, 1u);
    EXPECT_TRUE(manager.Remove(EntityId{ 1u, 1u }));
    EXPECT_EQ(manager.GetCount(), 0u);
}

TEST(GUIViewTests, ProcessEventRejectsAMismatchedEntity)
{
    GUIView view("view");
    auto backend = std::make_unique<DefaultWindowBackend>(EntityId{ 5u, 2u });
    auto root = std::make_unique<UIElement>(UIElementType::Panel, "root");
    root->SetInteractive(true);
    UILayoutParams layout;
    layout.size = { 100.0f, 100.0f };
    root->SetLayout(layout);
    root->AddEventListener(UIEventType::PointerDown, [](UIEvent& event) { event.consumed = true; });
    backend->SetSettings({ 100.0f, 100.0f, 1.0f, 1u });
    view.SetBackend(std::move(backend));
    view.SetRoot(std::move(root));
    view.SetRect({ 0.0f, 0.0f, 100.0f, 100.0f });

    UIInputEvent event;
    event.position = { 10.0f, 10.0f };
    event.type = UIEventType::PointerDown;
    UIDrawSnapshot snapshot;
    view.BuildFrame(snapshot);
    EXPECT_FALSE(view.ProcessEvent(EntityId{ 5u, 1u }, event));
    EXPECT_TRUE(view.ProcessEvent(EntityId{ 5u, 2u }, event));
}
}
