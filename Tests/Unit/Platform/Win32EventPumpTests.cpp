// S1: Win32 message -> engine event translation, verified with no window and no OS calls.
//
// The production window procedure already performs this mapping inline, but inside a WndProc it
// can only be exercised by creating a window and posting messages. This suite drives the same
// implementation with literal message values, which is what makes surrogate pairing, auto-repeat
// detection, the E0 flag and the wheel sign assertable in CI.

#include <gtest/gtest.h>

#include <Platform/Windowing/Backends/Win32/Win32EventPump.h>
#include <Platform/Windowing/Inputs/Win32/Win32KeyMapping.h>
#include <Platform/Input/NlsKeyCode.h>

using namespace NLS::Platform;
namespace Keys = NLS::Platform;
using EventType = NLS::Windowing::WindowInputEventType;

namespace
{
constexpr uint32_t WM_KEYDOWN = 0x0100u;
constexpr uint32_t WM_KEYUP = 0x0101u;
constexpr uint32_t WM_CHAR = 0x0102u;
constexpr uint32_t WM_SYSKEYDOWN = 0x0104u;
constexpr uint32_t WM_MOUSEMOVE = 0x0200u;
constexpr uint32_t WM_LBUTTONDOWN = 0x0201u;
constexpr uint32_t WM_RBUTTONUP = 0x0205u;
constexpr uint32_t WM_XBUTTONDOWN = 0x020Bu;
constexpr uint32_t WM_MOUSEWHEEL = 0x020Au;
constexpr uint32_t WM_MOUSEHWHEEL = 0x020Eu;
constexpr uint32_t WM_SETFOCUS = 0x0007u;
constexpr uint32_t WM_KILLFOCUS = 0x0008u;
constexpr uint32_t WM_CAPTURECHANGED = 0x0215u;
constexpr uint32_t WM_CLOSE = 0x0010u;

// Build lParam the way Windows does: scan code in bits 16-23, flags in the high bits.
int64_t MakeKeyLParam(uint32_t scanCode, bool extended = false, bool previousDown = false)
{
    int64_t lParam = static_cast<int64_t>(scanCode & 0xFFu) << 16;
    if (extended)
        lParam |= int64_t{1} << 24;
    if (previousDown)
        lParam |= int64_t{1} << 30;
    return lParam;
}

MessageTranslateInput KeyInput(uint32_t message, uint32_t scanCode, bool extended = false,
    bool previousDown = false, uint32_t modifiers = 0u)
{
    MessageTranslateInput input;
    input.message = message;
    input.lParam = MakeKeyLParam(scanCode, extended, previousDown);
    input.modifiers = modifiers;
    input.scanToKey = &NLS::Platform::GetScanToKeyTable();
    return input;
}

MessageTranslateInput CharInput(char16_t unit)
{
    MessageTranslateInput input;
    input.message = WM_CHAR;
    input.wParam = unit;
    return input;
}
}

// --- Key messages ---------------------------------------------------------------------------

TEST(Win32EventPump, AKeyDownResolvesItsScanCodeToTheEngineKey)
{
    TextSurrogateState state;
    const auto result = TranslateMessage(KeyInput(WM_KEYDOWN, 0x01E), state);

    EXPECT_TRUE(result.consumed);
    EXPECT_TRUE(result.hasEvent);
    EXPECT_EQ(result.event.type, EventType::KeyDown);
    EXPECT_EQ(result.event.key, static_cast<int>(A)) << "scan 0x1E is the A key";
    EXPECT_EQ(result.event.scanCode, 0x1E);
}

TEST(Win32EventPump, AKeyUpIsReportedAsKeyUp)
{
    TextSurrogateState state;
    const auto result = TranslateMessage(KeyInput(WM_KEYUP, 0x01E), state);
    EXPECT_EQ(result.event.type, EventType::KeyUp);
    EXPECT_EQ(result.event.key, static_cast<int>(A));
}

TEST(Win32EventPump, AutoRepeatIsDetectedFromThePreviousKeyStateBit)
{
    // Windows sets lParam bit 30 when the key was already down, which is how auto-repeat is
    // distinguished from a fresh press. Without this the engine would see a stream of KeyDown.
    TextSurrogateState state;
    const auto fresh = TranslateMessage(KeyInput(WM_KEYDOWN, 0x01E, false, false), state);
    EXPECT_EQ(fresh.event.type, EventType::KeyDown);

    const auto repeat = TranslateMessage(KeyInput(WM_KEYDOWN, 0x01E, false, true), state);
    EXPECT_EQ(repeat.event.type, EventType::KeyRepeat) << "bit 30 marks an auto-repeat";
}

TEST(Win32EventPump, TheExtendedFlagSelectsTheRightModifier)
{
    // 0x1D is Ctrl; 0x11D (E0-prefixed) is the right-hand Ctrl.
    TextSurrogateState state;
    const auto left = TranslateMessage(KeyInput(WM_KEYDOWN, 0x1D, false), state);
    EXPECT_EQ(left.event.key, static_cast<int>(LeftControl));

    const auto right = TranslateMessage(KeyInput(WM_KEYDOWN, 0x1D, true), state);
    EXPECT_EQ(right.event.key, static_cast<int>(RightControl));
    EXPECT_NE(left.event.key, right.event.key);
}

TEST(Win32EventPump, TheExtendedFlagSeparatesArrowKeysFromTheKeypad)
{
    // The load-bearing case: Left arrow and keypad 4 share bare scan code 0x4B.
    TextSurrogateState state;
    const auto arrow = TranslateMessage(KeyInput(WM_KEYDOWN, 0x4B, true), state);
    EXPECT_EQ(arrow.event.type, EventType::KeyDown);
    EXPECT_EQ(arrow.event.key, static_cast<int>(Left)) << "E0 + 0x4B is the Left arrow";
    EXPECT_EQ(arrow.event.scanCode, 0x14B) << "the extended bit is folded into the scan code";

    const auto keypad = TranslateMessage(KeyInput(WM_KEYDOWN, 0x4B, false), state);
    EXPECT_EQ(keypad.event.key, static_cast<int>(Keypad4)) << "no E0 + 0x4B is keypad 4";
}

TEST(Win32EventPump, ModifiersAreCarriedThroughFromTheCaller)
{
    // Ctrl/Alt are not in lParam; the caller samples them with GetKeyState and passes them in.
    TextSurrogateState state;
    MessageTranslateInput input = KeyInput(WM_KEYDOWN, 0x01E);
    input.modifiers = ModifierShift | ModifierControl;
    const auto result = TranslateMessage(input, state);

    EXPECT_EQ(result.event.modifiers & ModifierShift, ModifierShift);
    EXPECT_EQ(result.event.modifiers & ModifierControl, ModifierControl);
    EXPECT_EQ(result.event.modifiers & ModifierAlt, 0u);
}

TEST(Win32EventPump, SysKeysAreTreatedAsOrdinaryKeys)
{
    // Alt+key arrives as WM_SYSKEYDOWN; treating it as unrelated would drop every Alt shortcut.
    TextSurrogateState state;
    const auto result = TranslateMessage(KeyInput(WM_SYSKEYDOWN, 0x01E), state);
    EXPECT_TRUE(result.consumed);
    EXPECT_EQ(result.event.type, EventType::KeyDown);
}

// --- Pointer messages -----------------------------------------------------------------------

TEST(Win32EventPump, MouseButtonsMapToTheEstablishedButtonNumbers)
{
    TextSurrogateState state;

    MessageTranslateInput left;
    left.message = WM_LBUTTONDOWN;
    EXPECT_EQ(TranslateMessage(left, state).event.key, 0) << "left is 0";

    MessageTranslateInput right;
    right.message = WM_RBUTTONUP;
    EXPECT_EQ(TranslateMessage(right, state).event.key, 1) << "right is 1";
    EXPECT_EQ(TranslateMessage(right, state).event.type, EventType::MouseUp);

    MessageTranslateInput x1;
    x1.message = WM_XBUTTONDOWN;
    x1.wParam = uint64_t{1} << 16; // XBUTTON1 in the high word
    const auto x1Result = TranslateMessage(x1, state);
    EXPECT_EQ(x1Result.event.key, 3) << "XBUTTON1 is 3";
    EXPECT_EQ(x1Result.event.type, EventType::MouseDown);
}

TEST(Win32EventPump, AMouseMoveCarriesSignedClientCoordinates)
{
    TextSurrogateState state;
    MessageTranslateInput input;
    input.message = WM_MOUSEMOVE;
    // Pack (x=100, y=200) into lParam as Windows does.
    input.lParam = static_cast<int64_t>(100) | (static_cast<int64_t>(200) << 16);

    const auto result = TranslateMessage(input, state);
    EXPECT_EQ(result.event.type, EventType::PointerMove);
    EXPECT_DOUBLE_EQ(result.event.x, 100.0);
    EXPECT_DOUBLE_EQ(result.event.y, 200.0);
}

TEST(Win32EventPump, NegativePointerCoordinatesSurviveThePacking)
{
    // Capturing outside the client area yields negative coordinates; a naive unsigned unpack
    // would turn them into huge positives and fling the pointer off screen.
    TextSurrogateState state;
    MessageTranslateInput input;
    input.message = WM_MOUSEMOVE;
    const int16_t x = -5;
    const int16_t y = -7;
    input.lParam = static_cast<int64_t>(static_cast<uint16_t>(x))
        | (static_cast<int64_t>(static_cast<uint16_t>(y)) << 16);

    const auto result = TranslateMessage(input, state);
    EXPECT_DOUBLE_EQ(result.event.x, -5.0);
    EXPECT_DOUBLE_EQ(result.event.y, -7.0);
}

TEST(Win32EventPump, VerticalWheelScalesByTheNotchDelta)
{
    TextSurrogateState state;
    MessageTranslateInput input;
    input.message = WM_MOUSEWHEEL;
    input.wParam = static_cast<uint64_t>(120) << 16; // one notch up

    const auto result = TranslateMessage(input, state);
    EXPECT_EQ(result.event.type, EventType::Wheel);
    EXPECT_DOUBLE_EQ(result.event.y, 1.0) << "one notch is +1";
}

TEST(Win32EventPump, HorizontalWheelUsesTheOppositeSign)
{
    // Matches the existing mapping: horizontal scroll is negated so positive means "right".
    TextSurrogateState state;
    MessageTranslateInput input;
    input.message = WM_MOUSEHWHEEL;
    input.wParam = static_cast<uint64_t>(120) << 16;

    const auto result = TranslateMessage(input, state);
    EXPECT_DOUBLE_EQ(result.event.x, -1.0);
}

// --- Focus ----------------------------------------------------------------------------------

TEST(Win32EventPump, FocusChangesAndCaptureLossBecomeDistinctEvents)
{
    TextSurrogateState state;

    MessageTranslateInput focus;
    focus.message = WM_SETFOCUS;
    EXPECT_EQ(TranslateMessage(focus, state).event.type, EventType::FocusGained);

    MessageTranslateInput blur;
    blur.message = WM_KILLFOCUS;
    EXPECT_EQ(TranslateMessage(blur, state).event.type, EventType::FocusLost);

    MessageTranslateInput capture;
    capture.message = WM_CAPTURECHANGED;
    EXPECT_EQ(TranslateMessage(capture, state).event.type, EventType::CaptureLost);
}

// --- Surrogate pairing ----------------------------------------------------------------------

TEST(Win32EventPump, AHighSurrogateIsStoredAndEmitsNoEvent)
{
    // WM_CHAR delivers the pair as two messages; the first one must not produce a character.
    TextSurrogateState state;
    const auto result = TranslateMessage(CharInput(0xD83Du), state);

    EXPECT_TRUE(result.consumed) << "the message is still consumed, or Windows would double it";
    EXPECT_FALSE(result.hasEvent) << "a lone high half is not a character";
    EXPECT_TRUE(result.storedHighSurrogate);
    EXPECT_TRUE(state.HasPending());
}

TEST(Win32EventPump, ALowSurrogateCompletesTheStoredHighHalf)
{
    TextSurrogateState state;
    const auto high = TranslateMessage(CharInput(0xD83Du), state);
    EXPECT_FALSE(high.hasEvent);

    const auto low = TranslateMessage(CharInput(0xDE00u), state);
    EXPECT_TRUE(low.hasEvent);
    EXPECT_EQ(low.event.type, EventType::Character);
    EXPECT_EQ(low.event.character, 0x1F600u) << "the pair decodes to one code point";
    EXPECT_FALSE(state.HasPending()) << "state is cleared once the pair completes";
}

TEST(Win32EventPump, AnOrphanLowSurrogateReportsAReplacementCharacter)
{
    TextSurrogateState state;
    const auto result = TranslateMessage(CharInput(0xDE00u), state);
    EXPECT_TRUE(result.hasEvent);
    EXPECT_EQ(result.event.character, 0xFFFDu) << "an unpaired half must not vanish silently";
}

TEST(Win32EventPump, AnOrdinaryCharacterIsEmittedDirectly)
{
    TextSurrogateState state;
    const auto result = TranslateMessage(CharInput(u'a'), state);
    EXPECT_TRUE(result.hasEvent);
    EXPECT_EQ(result.event.character, static_cast<uint32_t>('a'));
}

TEST(Win32EventPump, ABmpCharacterAfterADanglingHighHalfStillEmitsTheCharacterNow)
{
    // Regression guard for an equivalence break introduced when this layer was extracted: the
    // previous inline implementation emitted the BMP character immediately and cleared the half.
    // An earlier version of the extracted function emitted U+FFFD instead and deferred the
    // character to the next message, which would have lost the keystroke's frame association.
    TextSurrogateState state;
    TranslateMessage(CharInput(0xD83Du), state); // store a dangling high half
    const auto result = TranslateMessage(CharInput(u'x'), state);

    EXPECT_TRUE(result.hasEvent) << "the BMP character must still be delivered now";
    EXPECT_EQ(result.event.character, static_cast<uint32_t>('x'))
        << "the character itself must not be replaced by U+FFFD";
    EXPECT_EQ(result.abandonedHighSurrogate, static_cast<uint32_t>(0xD83Du))
        << "the abandoned half is reported separately";
    EXPECT_FALSE(state.HasPending()) << "the dangling half is cleared";
}

TEST(Win32EventPump, ACleanBmpCharacterReportsNoAbandonedHalf)
{
    TextSurrogateState state;
    const auto result = TranslateMessage(CharInput(u'y'), state);
    EXPECT_EQ(result.event.character, static_cast<uint32_t>('y'));
    EXPECT_EQ(result.abandonedHighSurrogate, 0u) << "nothing was abandoned";
}

// --- Messages that are not ours ---------------------------------------------------------

TEST(Win32EventPump, AnUnhandledMessageIsNotConsumed)
{
    // Returning consumed=false is what tells the WndProc to call the original procedure.
    TextSurrogateState state;
    MessageTranslateInput input;
    input.message = WM_CLOSE;

    const auto result = TranslateMessage(input, state);
    EXPECT_FALSE(result.consumed) << "WM_CLOSE must reach the original window procedure";
    EXPECT_FALSE(result.hasEvent);
}

TEST(Win32EventPump, TheClassifyHelperIsConsistentWithFullTranslation)
{
    TextSurrogateState state;
    uint32_t codePoint = 0;
    uint32_t abandoned = 0;

    EXPECT_EQ(ClassifyCharUnit(u'Z', state, codePoint, abandoned), CharUnitKind::Bmp);
    EXPECT_EQ(codePoint, static_cast<uint32_t>('Z'));
    EXPECT_EQ(abandoned, 0u);

    EXPECT_EQ(ClassifyCharUnit(0xD83Du, state, codePoint, abandoned),
        CharUnitKind::HighSurrogate);
    EXPECT_TRUE(state.HasPending());

    EXPECT_EQ(ClassifyCharUnit(0xDE00u, state, codePoint, abandoned),
        CharUnitKind::LowSurrogateCompleted);
    EXPECT_EQ(codePoint, 0x1F600u);
    EXPECT_FALSE(state.HasPending());
}

TEST(Win32EventPump, TheClassifyHelperReportsTheAbandonedHalfKind)
{
    // The kind named for the "BMP displaced a dangling half" case must be reachable, and it must
    // still yield the BMP character rather than a replacement char.
    TextSurrogateState state;
    uint32_t scratch = 0;
    uint32_t scratchAbandoned = 0;
    ClassifyCharUnit(0xD83Du, state, scratch, scratchAbandoned); // store a half

    uint32_t codePoint = 0;
    uint32_t abandoned = 0;
    EXPECT_EQ(ClassifyCharUnit(u'k', state, codePoint, abandoned),
        CharUnitKind::BmpAfterAbandonedHigh);
    EXPECT_EQ(codePoint, static_cast<uint32_t>('k'));
    EXPECT_EQ(abandoned, static_cast<uint32_t>(0xD83Du));
}

