#include <gtest/gtest.h>

#include "Platform/Windowing/Window.h"
#include "Platform/Windowing/Inputs/PlatformInputBackend.h"
#include "Platform/Windowing/Inputs/WindowKeyToUiKey.h"
#include "Platform/Windowing/Inputs/PointerClickTracker.h"
#include "UI/Controls/TextField.h"
#include "UI/Events/UIWindowInput.h"
#include "UI/Panels/DockArea.h"
#include "UI/Panels/Panel.h"
#include "UI/Panels/PanelView.h"
#include "UI/Text/UIImeBridge.h"

#include <cmath>

#include <Windows.h>
#include <imm.h>

namespace NLS::Tests
{
namespace
{
NLS::Windowing::WindowSettings Settings()
{
    NLS::Windowing::WindowSettings settings;
    settings.title = "IME coordinate regression";
    settings.width = 400u;
    settings.height = 180u;
    settings.visible = false;
    settings.focused = false;
    settings.clientAPI = NLS::Windowing::WindowClientAPI::NoAPI;
    return settings;
}

class ImePositionTests : public ::testing::Test
{
protected:
    NLS::Input::InputSystem input;
    NLS::Context::Device device{ NLS::Windowing::DeviceSettings{} };
    NLS::Windowing::Window window{ device, Settings() };
    NLS::Windowing::PlatformInputBackend backend{ input, window };
    HWND hwnd = static_cast<HWND>(window.GetNativeWindowHandle());
    HIMC context = nullptr;
    HIMC previous = nullptr;

    void SetUp() override
    {
        window.SetPosition(410, 230);
        context = ImmCreateContext();
        ASSERT_NE(context, nullptr);
        previous = ImmAssociateContext(hwnd, context);
    }
    void TearDown() override
    {
        ImmAssociateContext(hwnd, previous);
        if (context)
            ImmDestroyContext(context);
    }
    POINT ScreenCaret(LONG x = 130, LONG y = 45)
    {
        POINT point{ x, y };
        EXPECT_TRUE(ClientToScreen(hwnd, &point));
        return point;
    }
};

TEST_F(ImePositionTests, WrappingCaptureBelongsOnlyToTheRequestingSurface)
{
    // Keep the test window hidden so polling never moves the desktop cursor.
    ASSERT_FALSE(window.IsFocused());
    ASSERT_TRUE(input.SynchronizeWindowFocus(backend.GetMainWindowId(), true, Input::InputEventSource::Win32));
    UI::UIWindowInput::SyncPointerWrap(backend, this, true);
    EXPECT_TRUE(backend.OwnsPointerCapture(this));
    EXPECT_TRUE(window.IsInfiniteCursorWrapEnabled());
    UI::UIWindowInput::SyncPointerWrap(backend, &window, false);
    EXPECT_TRUE(backend.OwnsPointerCapture(this));
    UI::UIWindowInput::SyncPointerWrap(backend, this, false);
    EXPECT_FALSE(backend.OwnsPointerCapture(this));
    EXPECT_FALSE(window.IsInfiniteCursorWrapEnabled());
}

TEST_F(ImePositionTests, PlaySurfaceMapsBothCaretAxesAndClearsOnFocusLoss)
{
    const auto id = backend.GetMainWindowId();
    ASSERT_TRUE(input.SynchronizeWindowFocus(id, true, Input::InputEventSource::Win32));
    const auto origin = ScreenCaret(20, 15);
    const UI::UIImeRectMapping mapping{
        id, {static_cast<float>(origin.x), static_cast<float>(origin.y)}, {1.5f, 2.0f}, this, 42u};
    ASSERT_TRUE(UI::UIImeBridge::SyncRect(backend, mapping, Maths::Rect{10.0f, 12.0f, 1.0f, 11.0f}));
    IMECHARPOSITION query{};
    query.dwSize = sizeof(query);
    const auto position = reinterpret_cast<LPARAM>(&query);
    ASSERT_EQ(SendMessageW(hwnd, WM_IME_REQUEST, IMR_QUERYCHARPOSITION, position), TRUE);
    EXPECT_EQ(query.pt.x, origin.x + 15);
    EXPECT_EQ(query.pt.y, origin.y + 24);
    EXPECT_EQ(query.cLineHeight, 22u);
    UI::UIImeBridge::SyncRect(backend, mapping, std::nullopt);
    EXPECT_FALSE(backend.HandleNativeInputMessage(WM_IME_REQUEST, IMR_QUERYCHARPOSITION, position));
}

TEST_F(ImePositionTests, SecondaryWindowOwnsImeMessagesAndCommitsCharactersOnce)
{
    NLS::Windowing::Window secondary(device, Settings());
    const auto handle = static_cast<HWND>(secondary.GetNativeWindowHandle());
    const auto id = backend.RegisterWin32Window(handle);
    ASSERT_TRUE(id);
    EXPECT_TRUE(backend.GetTextInputCapabilities(id).composition);
    EXPECT_TRUE(backend.GetTextInputCapabilities(id).candidatePosition);
    SendMessageW(handle, WM_IME_STARTCOMPOSITION, 0, 0);
    EXPECT_TRUE(backend.GetTextInput().HasComposition(id));
    SendMessageW(handle, WM_IME_CHAR, L'中', 0);
    SendMessageW(handle, WM_IME_ENDCOMPOSITION, 0, 0);
    SendMessageW(handle, WM_CHAR, L'中', 0);
    SendMessageW(handle, WM_CHAR, VK_BACK, 0);
    SendMessageW(hwnd, WM_CHAR, L'A', 0);
    const auto operations = backend.GetTextInput().GetOperations();
    EXPECT_EQ(backend.GetTextInput().GetCommittedText(), "中A");
    EXPECT_EQ(operations.size(), 2u);
    if (operations.size() == 2u)
    {
        EXPECT_EQ(operations[0].window, id);
        EXPECT_EQ(operations[1].window, backend.GetMainWindowId());
    }
    EXPECT_TRUE(backend.UnregisterWindow(id));
}

TEST_F(ImePositionTests, ScreenCaretBecomesClientFormsWithoutAddingLineHeightTwice)
{
    const POINT screen = ScreenCaret();
    ASSERT_TRUE(backend.SetTextInputRect(backend.GetMainWindowId(),
        { static_cast<float>(screen.x), static_cast<float>(screen.y) }, 22.0f));
    COMPOSITIONFORM composition{};
    ASSERT_TRUE(ImmGetCompositionWindow(context, &composition));
    EXPECT_EQ(composition.ptCurrentPos.x, 130);
    EXPECT_EQ(composition.ptCurrentPos.y, 45);
    CANDIDATEFORM candidate{};
    ASSERT_TRUE(ImmGetCandidateWindow(context, 0u, &candidate));
    EXPECT_EQ(candidate.dwStyle, static_cast<DWORD>(CFS_EXCLUDE));
    EXPECT_EQ(candidate.ptCurrentPos.x, 130);
    EXPECT_EQ(candidate.ptCurrentPos.y, 45);
    EXPECT_EQ(candidate.rcArea.top, 45);
    EXPECT_EQ(candidate.rcArea.bottom, 67);

    IMECHARPOSITION query{};
    query.dwSize = sizeof(query);
    EXPECT_EQ(SendMessageW(hwnd, WM_IME_REQUEST, IMR_QUERYCHARPOSITION,
        reinterpret_cast<LPARAM>(&query)), TRUE);
    EXPECT_EQ(query.pt.x, screen.x);
    EXPECT_EQ(query.pt.y, screen.y);
    EXPECT_EQ(query.cLineHeight, 22u);
    EXPECT_GT(query.rcDocument.right, query.rcDocument.left);
    EXPECT_GT(query.rcDocument.bottom, query.rcDocument.top);
}

TEST_F(ImePositionTests, MovingWindowAndStartingCompositionReuseTheCurrentAnchor)
{
    auto screen = ScreenCaret();
    ASSERT_TRUE(backend.SetTextInputRect(backend.GetMainWindowId(),
        { static_cast<float>(screen.x), static_cast<float>(screen.y) }, 22.0f));
    window.SetPosition(-120, 320);
    screen = ScreenCaret();
    ASSERT_TRUE(backend.SetTextInputRect(backend.GetMainWindowId(),
        { static_cast<float>(screen.x), static_cast<float>(screen.y) }, 22.0f));
    ASSERT_TRUE(backend.HandleNativeInputMessage(WM_IME_STARTCOMPOSITION, 0, 0));
    CANDIDATEFORM candidate{};
    ASSERT_TRUE(ImmGetCandidateWindow(context, 0u, &candidate));
    EXPECT_EQ(candidate.ptCurrentPos.x, 130);
    EXPECT_EQ(candidate.ptCurrentPos.y, 45);
    IMECHARPOSITION query{};
    query.dwSize = sizeof(query);
    EXPECT_TRUE(backend.HandleNativeInputMessage(WM_IME_REQUEST, IMR_QUERYCHARPOSITION,
        reinterpret_cast<intptr_t>(&query)));
    EXPECT_EQ(query.pt.x, screen.x);
    EXPECT_EQ(query.pt.y, screen.y);
    ASSERT_TRUE(backend.ClearTextInputRect(backend.GetMainWindowId()));
    EXPECT_FALSE(backend.HandleNativeInputMessage(WM_IME_REQUEST, IMR_QUERYCHARPOSITION,
        reinterpret_cast<intptr_t>(&query)));
}

class CaretPanel final : public UI::Panel
{
public:
    std::unique_ptr<UI::UIElement> BuildContent(float width, float height) override
    {
        auto field = std::make_unique<UI::TextField>("search");
        field->SetIdentity(42u);
        UI::UILayoutParams layout;
        layout.size = {width, height};
        field->SetLayout(layout);
        (void)field->BeginEdit(false);
        RequestContentFocus(field->GetIdentity());
        return field;
    }
};

TEST_F(ImePositionTests, ChildDockPublishesTheScaledCaretBelowTheTabBeforeComposition)
{
    auto settings = Settings();
    settings.decorated = false;
    settings.child = true;
    settings.parentNativeHandle = hwnd;
    Windowing::Window child(device, settings);
    child.SetPosition(40, 20);
    const auto handle = static_cast<HWND>(child.GetNativeWindowHandle());
    const auto id = backend.RegisterWin32Window(handle);
    ASSERT_TRUE(id);
    ASSERT_TRUE(input.SynchronizeWindowFocus(id, true, Input::InputEventSource::Win32));

    CaretPanel panel;
    panel.SetFocused(true);
    UI::DockArea area("dock");
    area.SetRect({120.0f, 80.0f, 200.0f, 60.0f});
    area.SetTabStripVisible(true);
    area.SetTabHeight(24.0f);
    area.AddPane(std::make_unique<UI::PanelView>(panel));
    UI::UIDrawSnapshot snapshot;
    ASSERT_TRUE(area.BuildFrame(snapshot, 1u));
    const auto caret = panel.GetTextInputRect();
    ASSERT_GT(caret.height, 0.0f);
    const UI::UIImeBridge bridge(backend, child, 1.5f);
    bridge.Sync(area, {122.0f, 80.0f});

    IMECHARPOSITION query{};
    query.dwSize = sizeof(query);
    const auto position = reinterpret_cast<LPARAM>(&query);
    EXPECT_EQ(SendMessageW(handle, WM_IME_REQUEST, IMR_QUERYCHARPOSITION, position), TRUE);
    POINT expected{std::lround((caret.x - 2.0f) * 1.5f), std::lround((caret.y + 24.0f) * 1.5f)};
    EXPECT_TRUE(ClientToScreen(handle, &expected));
    EXPECT_EQ(query.pt.x, expected.x);
    EXPECT_EQ(query.pt.y, expected.y);
    EXPECT_EQ(query.cLineHeight, static_cast<UINT>(std::ceil(caret.height * 1.5f)));
    EXPECT_FALSE(backend.HandleNativeInputMessage(WM_IME_REQUEST, IMR_QUERYCHARPOSITION, position));

    panel.CancelInputAt();
    bridge.Sync(area, {122.0f, 80.0f});
    EXPECT_FALSE(backend.HandleNativeInputMessage(handle, id, WM_IME_REQUEST, IMR_QUERYCHARPOSITION, position));
    EXPECT_TRUE(backend.UnregisterWindow(id));
}
}
}

namespace NLS::Tests
{
TEST(NativeTextInputTests, VirtualKeysAreNotPhysicalKeyOrdinals)
{
    using namespace NLS::Windowing;
    EXPECT_EQ(Win32VirtualKeyToUiKey(VK_LEFT), 37u);
    EXPECT_EQ(Win32VirtualKeyToUiKey(VK_RIGHT), 39u);
    EXPECT_EQ(Win32VirtualKeyToUiKey(VK_DELETE), 127u);
    EXPECT_EQ(Win32VirtualKeyToUiKey(VK_OEM_7), 222u);
    EXPECT_EQ(WindowKeyToUiKey(static_cast<uint32_t>(EKey::KEY_RIGHT)), 39u);
    EXPECT_EQ(WindowKeyToUiKey(static_cast<uint32_t>(EKey::KEY_APOSTROPHE)), 222u);
}

TEST(NativeTextInputTests, DoubleAndTripleClicksRespectNativeTimingAndDistance)
{
    NLS::Windowing::PointerClickTracker clicks;
    EXPECT_EQ(clicks.Press(100u, { 20.0f, 20.0f }, 0u, 500u, { 2.0f, 2.0f }), 1u);
    EXPECT_EQ(clicks.Press(200u, { 21.0f, 20.0f }, 0u, 500u, { 2.0f, 2.0f }), 2u);
    EXPECT_EQ(clicks.Press(300u, { 20.0f, 21.0f }, 0u, 500u, { 2.0f, 2.0f }), 3u);
    EXPECT_EQ(clicks.Press(400u, { 20.0f, 21.0f }, 0u, 500u, { 2.0f, 2.0f }), 1u);
    EXPECT_EQ(clicks.Press(1000u, { 20.0f, 21.0f }, 0u, 500u, { 2.0f, 2.0f }), 1u);
    EXPECT_EQ(clicks.Press(1100u, { 40.0f, 21.0f }, 0u, 500u, { 2.0f, 2.0f }), 1u);
    EXPECT_EQ(clicks.Press(1200u, { 40.0f, 21.0f }, 1u, 500u, { 2.0f, 2.0f }), 1u);
    clicks.Reset();
    EXPECT_EQ(clicks.Press(1300u, { 40.0f, 21.0f }, 1u, 500u, { 2.0f, 2.0f }), 1u);
}
}
