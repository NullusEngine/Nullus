#include <gtest/gtest.h>

#include "Platform/Windowing/Window.h"
#include "Platform/Windowing/Inputs/PlatformInputBackend.h"
#include "Platform/Windowing/Inputs/Text/ImeCandidateWindow.h"
#include "Platform/Windowing/Inputs/WindowKeyToUiKey.h"
#include "Platform/Windowing/Inputs/PointerClickTracker.h"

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

TEST_F(ImePositionTests, CandidateBridgeUsesTheSameClientCaretContract)
{
    NLS::Platform::ImeCandidateWindow bridge;
    bridge.SetWindow(hwnd);
    bridge.SetCandidateRect({ 130.0f, 45.0f, 2.0f, 22.0f });
    CANDIDATEFORM candidate{};
    ASSERT_TRUE(ImmGetCandidateWindow(context, 0u, &candidate));
    EXPECT_EQ(candidate.dwStyle, static_cast<DWORD>(CFS_EXCLUDE));
    EXPECT_EQ(candidate.ptCurrentPos.x, 130);
    EXPECT_EQ(candidate.ptCurrentPos.y, 45);
    EXPECT_EQ(candidate.rcArea.bottom, 67);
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
