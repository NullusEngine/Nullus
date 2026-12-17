#include "Win32EventPump.h"

namespace NLS::Platform
{
namespace
{
// Win32 message identifiers, declared locally so this file needs no <Windows.h> and therefore
// compiles (and can be unit-tested) on any platform. Values are the documented constants.
constexpr uint32_t kKeyDown = 0x0100u;
constexpr uint32_t kKeyUp = 0x0101u;
constexpr uint32_t kSysKeyDown = 0x0104u;
constexpr uint32_t kSysKeyUp = 0x0105u;
constexpr uint32_t kChar = 0x0102u;
constexpr uint32_t kMouseMove = 0x0200u;
constexpr uint32_t kLeftButtonDown = 0x0201u;
constexpr uint32_t kLeftButtonUp = 0x0202u;
constexpr uint32_t kRightButtonDown = 0x0204u;
constexpr uint32_t kRightButtonUp = 0x0205u;
constexpr uint32_t kMiddleButtonDown = 0x0207u;
constexpr uint32_t kMiddleButtonUp = 0x0208u;
constexpr uint32_t kXButtonDown = 0x020Bu;
constexpr uint32_t kXButtonUp = 0x020Cu;
constexpr uint32_t kMouseWheel = 0x020Au;
constexpr uint32_t kMouseHWheel = 0x020Eu;
constexpr uint32_t kSetFocus = 0x0007u;
constexpr uint32_t kKillFocus = 0x0008u;
constexpr uint32_t kCaptureChanged = 0x0215u;

using EventType = NLS::Windowing::WindowInputEventType;

// lParam bit 30 marks an auto-repeat key down (the same test the existing WndProc uses).
constexpr int64_t kPreviousKeyStateBit = int64_t{1} << 30;
// lParam bit 24 marks an extended (E0-prefixed) key.
constexpr int64_t kExtendedKeyBit = int64_t{1} << 24;

// Wheel delta lives in the high word of wParam; the constant is 120 per notch.
constexpr int32_t kWheelDelta = 120;
}

CharUnitKind ClassifyCharUnit(const char16_t unit, TextSurrogateState& state, uint32_t& outCodePoint,
    uint32_t& outAbandoned)
{
    constexpr char16_t highMin = 0xD800u;
    constexpr char16_t highMax = 0xDBFFu;
    constexpr char16_t lowMin = 0xDC00u;
    constexpr char16_t lowMax = 0xDFFFu;
    constexpr uint32_t replacement = 0xFFFDu;

    outAbandoned = 0u;

    if (unit >= highMin && unit <= highMax)
    {
        // A second high half abandons the first. Emitting U+FFFD for it keeps the loss visible
        // rather than silently dropping it, matching the platform text layer's rule.
        state.high = unit;
        outCodePoint = replacement;
        return CharUnitKind::HighSurrogate;
    }

    if (unit >= lowMin && unit <= lowMax)
    {
        if (state.high == 0u)
        {
            // Nothing to pair with.
            outCodePoint = replacement;
            return CharUnitKind::LowSurrogateOrphan;
        }
        outCodePoint = 0x10000u + ((static_cast<uint32_t>(state.high) - highMin) << 10u)
            + (static_cast<uint32_t>(unit) - lowMin);
        state.high = 0u;
        return CharUnitKind::LowSurrogateCompleted;
    }

    // Ordinary BMP unit. A dangling high half is abandoned, but the BMP unit itself must still
    // be emitted NOW: the production window procedure this replaces did exactly that
    // (PlatformInputBackend.cpp's previous WM_CHAR arm set event.character = unit and cleared
    // highSurrogate), and deferring the character to the next message would lose the keystroke's
    // frame association. The abandoned half is reported in `abandonedHighSurrogate` so a caller
    // can account for it without stealing the current character's event slot.
    if (state.high != 0u)
    {
        outAbandoned = static_cast<uint32_t>(state.high);
        state.high = 0u;
        outCodePoint = static_cast<uint32_t>(unit);
        return CharUnitKind::BmpAfterAbandonedHigh;
    }

    outCodePoint = static_cast<uint32_t>(unit);
    return CharUnitKind::Bmp;
}

MessageTranslateResult TranslateMessage(const MessageTranslateInput& input,
    TextSurrogateState& state)
{
    MessageTranslateResult result;

    const auto setModifiers = [&result, &input]()
    {
        result.event.modifiers = input.modifiers;
    };

    switch (input.message)
    {
    case kKeyDown:
    case kSysKeyDown:
    case kKeyUp:
    case kSysKeyUp:
    {
        const bool isUp = input.message == kKeyUp || input.message == kSysKeyUp;
        const bool isRepeat = !isUp && (input.lParam & kPreviousKeyStateBit) != 0;

        result.consumed = true;
        result.hasEvent = true;
        result.event.type = isUp ? EventType::KeyUp
            : isRepeat ? EventType::KeyRepeat
            : EventType::KeyDown;

        // The scan-code field is one byte; the E0 prefix arrives as bit 24 and is folded into
        // 0x1xx so extended keys stay distinguishable from their non-extended twins (0x1D/0x11D).
        const uint16_t scan = static_cast<uint16_t>(((input.lParam >> 16) & 0xff)
            | ((input.lParam & kExtendedKeyBit) ? 0x100 : 0));
        result.event.scanCode = static_cast<int>(scan);
        result.event.key = (input.scanToKey != nullptr && scan < input.scanToKey->size())
            ? static_cast<int>((*input.scanToKey)[scan])
            : -1;
        setModifiers();
        break;
    }

    case kLeftButtonDown:
    case kRightButtonDown:
    case kMiddleButtonDown:
    case kXButtonDown:
    case kLeftButtonUp:
    case kRightButtonUp:
    case kMiddleButtonUp:
    case kXButtonUp:
    {
        const bool isDown = input.message == kLeftButtonDown || input.message == kRightButtonDown
            || input.message == kMiddleButtonDown || input.message == kXButtonDown;

        result.consumed = true;
        result.hasEvent = true;
        result.event.type = isDown ? EventType::MouseDown : EventType::MouseUp;

        // Button numbering matches the existing WndProc: 0 left, 1 right, 2 middle, 3/4 X buttons.
        switch (input.message)
        {
        case kLeftButtonDown:
        case kLeftButtonUp: result.event.key = 0; break;
        case kRightButtonDown:
        case kRightButtonUp: result.event.key = 1; break;
        case kMiddleButtonDown:
        case kMiddleButtonUp: result.event.key = 2; break;
        default:
        {
            // XBUTTON1 arrives as 1 in the high word of wParam, XBUTTON2 as 2.
            const uint16_t xButton = static_cast<uint16_t>((input.wParam >> 16) & 0xFFFFu);
            result.event.key = (xButton == 1u) ? 3 : 4;
            break;
        }
        }
        setModifiers();
        break;
    }

    case kMouseMove:
        result.consumed = true;
        result.hasEvent = true;
        result.event.type = EventType::PointerMove;
        result.event.x = static_cast<double>(static_cast<int16_t>(input.lParam & 0xFFFFu));
        result.event.y = static_cast<double>(static_cast<int16_t>((input.lParam >> 16) & 0xFFFFu));
        setModifiers();
        break;

    case kMouseWheel:
    case kMouseHWheel:
    {
        result.consumed = true;
        result.hasEvent = true;
        result.event.type = EventType::Wheel;
        const int32_t delta = static_cast<int32_t>(static_cast<int16_t>((input.wParam >> 16) & 0xFFFFu));
        if (input.message == kMouseWheel)
            result.event.y = static_cast<double>(delta) / kWheelDelta;
        else
            // Horizontal scroll is reported with the opposite sign, matching the existing mapping.
            result.event.x = -static_cast<double>(delta) / kWheelDelta;
        setModifiers();
        break;
    }

    case kSetFocus:
        result.consumed = true;
        result.hasEvent = true;
        result.event.type = EventType::FocusGained;
        break;

    case kKillFocus:
        result.consumed = true;
        result.hasEvent = true;
        result.event.type = EventType::FocusLost;
        break;

    case kCaptureChanged:
        result.consumed = true;
        result.hasEvent = true;
        result.event.type = EventType::CaptureLost;
        break;

    case kChar:
    {
        result.consumed = true;
        uint32_t codePoint = 0u;
        uint32_t abandoned = 0u;
        const CharUnitKind kind = ClassifyCharUnit(
            static_cast<char16_t>(input.wParam & 0xFFFFu), state, codePoint, abandoned);
        result.event.character = codePoint;
        result.abandonedHighSurrogate = abandoned;

        if (kind == CharUnitKind::HighSurrogate)
        {
            // A high half is consumed (Windows must not also translate it into a character) but
            // produces no event until the low half arrives.
            result.storedHighSurrogate = true;
            result.hasEvent = false;
            break;
        }

        // Both a plain BMP character and one that displaced a dangling high half are emitted now,
        // matching the previous inline implementation: the keystroke belongs to this message.
        result.hasEvent = true;
        result.event.type = EventType::Character;
        break;
    }

    default:
        // Not one of ours: the caller forwards it to the original window procedure.
        result.consumed = false;
        break;
    }

    return result;
}

} // namespace NLS::Platform
