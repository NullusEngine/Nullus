// S1: the XInput gamepad backend, tested without a physical controller.
//
// The poll itself needs hardware, but the parts that can silently corrupt input are pure:
//   * the bit -> button-index mapping (a wrong index makes the wrong button fire),
//   * trigger normalization (raw 0..255 passed through would clamp to 1.0),
//   * thumbstick normalization (the asymmetric -32768 must not read below -1),
//   * the layout size contract ControllerInput enforces (exactly 15 buttons, 6 axes).

#include <gtest/gtest.h>

#include <Platform/Windowing/Inputs/Win32/Win32Gamepad.h>

using namespace NLS::Platform;

namespace
{
size_t IndexOf(const GamepadButton button) { return static_cast<size_t>(button); }
size_t IndexOf(const GamepadAxis axis) { return static_cast<size_t>(axis); }
}

// --- Layout contract ------------------------------------------------------------------------

TEST(Win32Gamepad, TheLayoutMatchesWhatControllerInputRequires)
{
    // ControllerInput.cpp:11 rejects a "mapped" pad whose layout is not exactly 15 buttons and 6
    // axes, so these constants are a contract, not a preference.
    EXPECT_EQ(GamepadButtonCount, 15u);
    EXPECT_EQ(GamepadAxisCount, 6u);
    EXPECT_EQ(MaxGamepads, 4u) << "XInput supports four simultaneous controllers";
}

TEST(Win32Gamepad, EveryButtonIndexIsInRange)
{
    // A misnumbered enum would write past the array; the last enum value must be 14.
    EXPECT_EQ(IndexOf(GamepadButton::A), 0u);
    EXPECT_EQ(IndexOf(GamepadButton::DpadLeft), 14u);
}

TEST(Win32Gamepad, EveryAxisIndexIsInRange)
{
    EXPECT_EQ(IndexOf(GamepadAxis::LeftStickX), 0u);
    EXPECT_EQ(IndexOf(GamepadAxis::RightTrigger), 5u);
}

// --- Button bitmask mapping -----------------------------------------------------------------

TEST(Win32Gamepad, EachXInputBitMapsToItsOwnButtonSlot)
{
    // Probing one bit at a time catches a copy-paste error in the mapping table, which would
    // otherwise only show up as "the wrong button does something" on real hardware.
    const std::pair<uint16_t, GamepadButton> probes[] = {
        { 0x1000, GamepadButton::A },
        { 0x2000, GamepadButton::B },
        { 0x4000, GamepadButton::X },
        { 0x8000, GamepadButton::Y },
        { 0x0100, GamepadButton::LeftBumper },
        { 0x0200, GamepadButton::RightBumper },
        { 0x0020, GamepadButton::Back },
        { 0x0010, GamepadButton::Start },
        { 0x0400, GamepadButton::Guide },
        { 0x0040, GamepadButton::LeftStick },
        { 0x0080, GamepadButton::RightStick },
        { 0x0001, GamepadButton::DpadUp },
        { 0x0008, GamepadButton::DpadRight },
        { 0x0002, GamepadButton::DpadDown },
        { 0x0004, GamepadButton::DpadLeft },
    };

    for (const auto& [bit, expected] : probes)
    {
        const auto buttons = MapButtonMask(bit);
        EXPECT_EQ(buttons[IndexOf(expected)], 1u) << "bit 0x" << std::hex << bit << " must set its slot";

        // And no other slot may be set: exactly one button per single bit.
        size_t setCount = 0u;
        for (const auto value : buttons)
        {
            if (value != 0u)
                ++setCount;
        }
        EXPECT_EQ(setCount, 1u) << "bit 0x" << std::hex << bit << " set more than one slot";
    }
}

TEST(Win32Gamepad, NoButtonsPressedProducesAnAllZeroLayout)
{
    const auto buttons = MapButtonMask(0u);
    for (const auto value : buttons)
        EXPECT_EQ(value, 0u);
}

TEST(Win32Gamepad, AnUnknownBitIsIgnoredRatherThanShiftingTheLayout)
{
    // XInput bits outside the defined set (e.g. 0x0800) must not perturb the 15-entry array.
    const auto buttons = MapButtonMask(0x0800);
    size_t setCount = 0u;
    for (const auto value : buttons)
    {
        if (value != 0u)
            ++setCount;
    }
    EXPECT_EQ(setCount, 0u) << "an undefined bit must not set any button";
}

TEST(Win32Gamepad, AllBitsTogetherSetAllFifteenButtons)
{
    // The full mask must not overflow the array or wrap a multi-bit field onto two slots.
    const auto buttons = MapButtonMask(0xFFFF);
    size_t setCount = 0u;
    for (const auto value : buttons)
    {
        if (value != 0u)
            ++setCount;
    }
    EXPECT_EQ(setCount, 15u) << "every defined button must be set exactly once";
}

// --- Axis normalization ---------------------------------------------------------------------

TEST(Win32Gamepad, TriggersNormalizeFromByteToUnitRange)
{
    // Passing raw 0..255 through would clamp to 1.0 in the consumer, destroying all resolution.
    EXPECT_FLOAT_EQ(NormalizeTrigger(0u), 0.0f);
    EXPECT_FLOAT_EQ(NormalizeTrigger(255u), 1.0f);
    EXPECT_GT(NormalizeTrigger(128u), 0.45f);
    EXPECT_LT(NormalizeTrigger(128u), 0.55f);
}

TEST(Win32Gamepad, ThumbsticksNormalizeAcrossTheAsymmetricRange)
{
    EXPECT_FLOAT_EQ(NormalizeThumbstick(0), 0.0f);
    EXPECT_FLOAT_EQ(NormalizeThumbstick(32767), 1.0f);

    // -32768 is one wider than the positive range; a naive /32767 yields -1.00003, outside the
    // documented [-1,1]. It must clamp to exactly -1.
    EXPECT_FLOAT_EQ(NormalizeThumbstick(-32768), -1.0f);
    EXPECT_GE(NormalizeThumbstick(-32768), -1.0f);
}

TEST(Win32Gamepad, ThumbstickValuesStayWithinRangeAcrossTheWholeDomain)
{
    for (int value = -32768; value <= 32767; value += 137)
    {
        const float normalized = NormalizeThumbstick(static_cast<int16_t>(value));
        EXPECT_GE(normalized, -1.0f);
        EXPECT_LE(normalized, 1.0f);
    }
}

// --- Identity -------------------------------------------------------------------------------

TEST(Win32Gamepad, TheHardwareGuidIsStableForTheSameSlotAndFlags)
{
    // ControllerInput uses the GUID to decide "same device" vs "new device"; instability would
    // make every frame look like a reconnect.
    const std::string first = MakeHardwareGuid(0u, 0x0004u);
    const std::string second = MakeHardwareGuid(0u, 0x0004u);
    EXPECT_EQ(first, second);
}

TEST(Win32Gamepad, DifferentSlotsProduceDifferentGuids)
{
    // Four pads in four slots must not collapse into one device.
    EXPECT_NE(MakeHardwareGuid(0u, 0x0004u), MakeHardwareGuid(1u, 0x0004u));
}

TEST(Win32Gamepad, TheHardwareGuidNamesItsSource)
{
    // A guid that does not identify the backend makes troubleshooting ambiguous when both a library and
    // XInput paths are present.
    EXPECT_NE(MakeHardwareGuid(0u, 0u).find("XInput"), std::string::npos);
}

// --- Poll contract --------------------------------------------------------------------------

TEST(Win32Gamepad, PollingReportsAConnectedFlagForEverySlot)
{
    // Without hardware every slot must report disconnected -- critically, NOT "connected with a
    // zeroed pad", which would register four phantom controllers.
    const auto pads = PollGamepads();
    ASSERT_EQ(pads.size(), MaxGamepads);

    for (size_t slot = 0u; slot < pads.size(); ++slot)
    {
        EXPECT_EQ(pads[slot].slot, slot) << "the slot index must be filled in";
        if (!pads[slot].connected)
        {
            EXPECT_TRUE(pads[slot].name.empty()) << "a disconnected slot must not carry a name";
            EXPECT_TRUE(pads[slot].hardwareGuid.empty())
                << "a disconnected slot must not carry an identity";
        }
    }
}

TEST(Win32Gamepad, APolledPadThatIsConnectedHasTheRequiredLayout)
{
    // If a pad IS present, its arrays must be exactly the contract size. Skipped when no hardware
    // is attached so the suite stays runnable on CI.
    const auto pads = PollGamepads();
    bool anyConnected = false;
    for (const auto& pad : pads)
    {
        if (!pad.connected)
            continue;
        anyConnected = true;
        EXPECT_EQ(pad.buttons.size(), GamepadButtonCount);
        EXPECT_EQ(pad.axes.size(), GamepadAxisCount);
        for (const auto axis : pad.axes)
        {
            if (axis >= -1.0f && axis <= 1.0f)
                continue;
            // Trigger axes are [0,1] and sticks [-1,1], both inside this bound.
            FAIL() << "axis value out of range: " << axis;
        }
    }
    if (!anyConnected)
        GTEST_SKIP() << "no XInput controller attached";
}
