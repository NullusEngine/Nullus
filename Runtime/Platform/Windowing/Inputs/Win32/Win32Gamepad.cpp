#include "Win32Gamepad.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <XInput.h>

#include <cmath>
#include <cstdio>
#include <limits>

namespace NLS::Platform
{
namespace
{
struct XInputApi
{
    HMODULE module = nullptr;
    decltype(&XInputGetState) getState = nullptr;
    decltype(&XInputGetCapabilities) getCapabilities = nullptr;

    void EnsureLoaded()
    {
        if (module != nullptr || getState != nullptr)
            return;
        module = LoadLibraryExW(
            L"XInput1_4.dll",
            nullptr,
            LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (module == nullptr)
            module = LoadLibraryW(L"XInput1_4.dll");
        if (module == nullptr)
            return;
        getState = reinterpret_cast<decltype(getState)>(
            GetProcAddress(module, "XInputGetState"));
        getCapabilities = reinterpret_cast<decltype(getCapabilities)>(
            GetProcAddress(module, "XInputGetCapabilities"));
        if (getState == nullptr || getCapabilities == nullptr)
        {
            FreeLibrary(module);
            module = nullptr;
            getState = nullptr;
            getCapabilities = nullptr;
        }
    }
};

XInputApi& GetXInputApi()
{
    static XInputApi api;
    api.EnsureLoaded();
    return api;
}

// XInput button bits, spelled out so the mapping below reads as data rather than magic numbers.
constexpr uint16_t kXinputDpadUp = 0x0001;
constexpr uint16_t kXinputDpadDown = 0x0002;
constexpr uint16_t kXinputDpadLeft = 0x0004;
constexpr uint16_t kXinputDpadRight = 0x0008;
constexpr uint16_t kXinputStart = 0x0010;
constexpr uint16_t kXinputBack = 0x0020;
constexpr uint16_t kXinputLeftThumb = 0x0040;
constexpr uint16_t kXinputRightThumb = 0x0080;
constexpr uint16_t kXinputLeftShoulder = 0x0100;
constexpr uint16_t kXinputRightShoulder = 0x0200;
constexpr uint16_t kXinputGuide = 0x0400;
constexpr uint16_t kXinputA = 0x1000;
constexpr uint16_t kXinputB = 0x2000;
constexpr uint16_t kXinputX = 0x4000;
constexpr uint16_t kXinputY = 0x8000;

// Shortest sensible name for each controller generation. XInput exposes only the sub-type, so this
// is a display name rather than a product string (which XInput does not provide at all).
const char* NameForSubType(const uint8_t subType)
{
    switch (subType)
    {
    case XINPUT_DEVSUBTYPE_GAMEPAD: return "XInput Gamepad";
    case XINPUT_DEVSUBTYPE_WHEEL: return "XInput Wheel";
    case XINPUT_DEVSUBTYPE_ARCADE_STICK: return "XInput Arcade Stick";
    case XINPUT_DEVSUBTYPE_FLIGHT_STICK: return "XInput Flight Stick";
    case XINPUT_DEVSUBTYPE_DANCE_PAD: return "XInput Dance Pad";
    case XINPUT_DEVSUBTYPE_GUITAR: return "XInput Guitar";
    case XINPUT_DEVSUBTYPE_DRUM_KIT: return "XInput Drum Kit";
    default: return "XInput Controller";
    }
}
}

float NormalizeTrigger(const uint8_t value)
{
    // XInput triggers are 0..255 with 0 == released. The axis layout expects [0,1] for indices >= 4,
    // so pass the normalized value here and let ControllerInput's own clamp see an in-range number.
    return static_cast<float>(value) / 255.0f;
}

float NormalizeThumbstick(const int16_t value)
{
    // The negative range is one wider than the positive one (-32768..32767). Dividing both by
    // 32767 would yield < -1 for the extreme; clamp after scaling so a full-left stick reads
    // exactly -1 rather than a value outside the documented range.
    constexpr float kMaxPositive = 32767.0f;
    const float scaled = static_cast<float>(value) / kMaxPositive;
    return scaled < -1.0f ? -1.0f : scaled;
}

std::array<uint8_t, GamepadButtonCount> MapButtonMask(const uint16_t xinputButtons)
{
    std::array<uint8_t, GamepadButtonCount> buttons{};
    const auto set = [&buttons](const GamepadButton button, const bool down)
    {
        buttons[static_cast<size_t>(button)] = down ? 1u : 0u;
    };

    set(GamepadButton::A, (xinputButtons & kXinputA) != 0);
    set(GamepadButton::B, (xinputButtons & kXinputB) != 0);
    set(GamepadButton::X, (xinputButtons & kXinputX) != 0);
    set(GamepadButton::Y, (xinputButtons & kXinputY) != 0);
    set(GamepadButton::LeftBumper, (xinputButtons & kXinputLeftShoulder) != 0);
    set(GamepadButton::RightBumper, (xinputButtons & kXinputRightShoulder) != 0);
    set(GamepadButton::Back, (xinputButtons & kXinputBack) != 0);
    set(GamepadButton::Start, (xinputButtons & kXinputStart) != 0);
    set(GamepadButton::Guide, (xinputButtons & kXinputGuide) != 0);
    set(GamepadButton::LeftStick, (xinputButtons & kXinputLeftThumb) != 0);
    set(GamepadButton::RightStick, (xinputButtons & kXinputRightThumb) != 0);
    set(GamepadButton::DpadUp, (xinputButtons & kXinputDpadUp) != 0);
    set(GamepadButton::DpadRight, (xinputButtons & kXinputDpadRight) != 0);
    set(GamepadButton::DpadDown, (xinputButtons & kXinputDpadDown) != 0);
    set(GamepadButton::DpadLeft, (xinputButtons & kXinputDpadLeft) != 0);
    return buttons;
}

std::string MakeHardwareGuid(const uint32_t slot, const uint32_t capabilityFlags)
{
    // XInput has no hardware GUID. The consumer only needs identity to be stable while the same
    // controller stays in the same slot, and different when it is replaced; slot + capability flags
    // satisfies that without inventing a real device id.
    char buffer[32]{};
    std::snprintf(buffer, sizeof(buffer), "XInput:%u:%08X", slot, capabilityFlags);
    return std::string(buffer);
}

std::array<GamepadState, MaxGamepads> PollGamepads()
{
    std::array<GamepadState, MaxGamepads> result{};
    auto& api = GetXInputApi();
    if (api.getState == nullptr || api.getCapabilities == nullptr)
        return result;

    for (DWORD index = 0u; index < MaxGamepads; ++index)
    {
        GamepadState& state = result[index];
        state.slot = index;

        XINPUT_STATE xinputState{};
        if (api.getState(index, &xinputState) != ERROR_SUCCESS)
        {
            // Not connected. Leave `connected` false so the caller disconnects that slot; the
            // previous device must be dropped rather than reported as a zeroed live pad.
            continue;
        }

        XINPUT_CAPABILITIES capabilities{};
        if (api.getCapabilities(index, XINPUT_FLAG_GAMEPAD, &capabilities) != ERROR_SUCCESS)
            continue;

        state.connected = true;
        state.name = NameForSubType(capabilities.SubType);
        state.hardwareGuid = MakeHardwareGuid(index, capabilities.Flags);

        const XINPUT_GAMEPAD& pad = xinputState.Gamepad;
        state.buttons = MapButtonMask(pad.wButtons);

        // Sticks/triggers are normalized here because the consumer expects [-1,1] sticks and [0,1]
        // triggers already; passing raw shorts would be clamped to 1.0 and lose all resolution.
        state.axes[static_cast<size_t>(GamepadAxis::LeftStickX)] = NormalizeThumbstick(pad.sThumbLX);
        state.axes[static_cast<size_t>(GamepadAxis::LeftStickY)] = NormalizeThumbstick(pad.sThumbLY);
        state.axes[static_cast<size_t>(GamepadAxis::RightStickX)] = NormalizeThumbstick(pad.sThumbRX);
        state.axes[static_cast<size_t>(GamepadAxis::RightStickY)] = NormalizeThumbstick(pad.sThumbRY);
        state.axes[static_cast<size_t>(GamepadAxis::LeftTrigger)] = NormalizeTrigger(pad.bLeftTrigger);
        state.axes[static_cast<size_t>(GamepadAxis::RightTrigger)] = NormalizeTrigger(pad.bRightTrigger);
    }

    return result;
}

} // namespace NLS::Platform
