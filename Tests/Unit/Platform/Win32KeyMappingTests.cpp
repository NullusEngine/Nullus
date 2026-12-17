// S1: the Win32 scan-code -> key mapping, verified without a window.
//
// This table replaces the library accessor in `PlatformInputBackend::RegisterWin32Window`,
// which was the single thing forcing the Win32 input path to depend on an initialised library. Two
// properties matter and both are asserted here:
//
//   1. The values equal the shipped `.inputactions` numbering, because assets already persist
//      them (see NlsKeyCode.h and NlsKeyCodeTests.cpp).
//   2. The left/right distinction survives, because the E0 extended flag is what separates
//      0x1D (LeftCtrl) from 0x11D (RightCtrl). Collapsing them would break "right shift" bindings.

#include <gtest/gtest.h>

#include <Platform/Windowing/Inputs/Win32/Win32KeyMapping.h>
#include <Platform/Input/NlsKeyCode.h>

using namespace NLS::Platform;
namespace Keys = NLS::Platform;

// --- Letters and digits ----------------------------------------------------------------------

TEST(Win32KeyMapping, TheLetterRowMapsToTheFrozenKeyCodes)
{
    // Spot-check the scan codes that the shipped editor shortcuts actually use.
    EXPECT_EQ(KeyFromScanCode(0x01E, false), A);
    EXPECT_EQ(KeyFromScanCode(0x02C, false), Z);
    EXPECT_EQ(KeyFromScanCode(0x010, false), Q);
    EXPECT_EQ(KeyFromScanCode(0x01F, false), S);
}

TEST(Win32KeyMapping, TheNumberRowMapsToTheDigitKeysNotTheKeypad)
{
    // 0x02 is the '1' on the main row; the keypad's 1 is 0x04F. Mapping them together would
    // merge two distinct bindings.
    EXPECT_EQ(KeyFromScanCode(0x002, false), Key1);
    EXPECT_EQ(KeyFromScanCode(0x00B, false), Key0);
    EXPECT_EQ(KeyFromScanCode(0x04F, false), Keypad1);
    EXPECT_EQ(KeyFromScanCode(0x052, false), Keypad0);

    EXPECT_NE(KeyFromScanCode(0x002, false), KeyFromScanCode(0x04F, false))
        << "main-row and keypad digits must stay distinct";
}

TEST(Win32KeyMapping, ThePunctuationKeysMapToTheirFrozenCodes)
{
    // These are the keys a naive Win32 VK transcription gets wrong (see NlsKeyCode.h).
    EXPECT_EQ(KeyFromScanCode(0x033, false), Comma);
    EXPECT_EQ(KeyFromScanCode(0x034, false), Period);
    EXPECT_EQ(KeyFromScanCode(0x035, false), Slash);
    EXPECT_EQ(KeyFromScanCode(0x027, false), Semicolon);
    EXPECT_EQ(KeyFromScanCode(0x028, false), Apostrophe);
    EXPECT_EQ(KeyFromScanCode(0x00D, false), Equal);
    EXPECT_EQ(KeyFromScanCode(0x00C, false), Minus);
}

TEST(Win32KeyMapping, TheFunctionRowMapsToTheCodesShippedAssetsUse)
{
    // F5 is 294 in the engine's numbering; the shipped shortcut asset contains 294.
    EXPECT_EQ(KeyFromScanCode(0x03F, false), F5);
    EXPECT_EQ(KeyFromScanCode(0x03B, false), F1);
    EXPECT_EQ(KeyFromScanCode(0x044, false), F10);
    EXPECT_EQ(KeyFromScanCode(0x058, false), F12);
    EXPECT_EQ(static_cast<int>(KeyFromScanCode(0x03F, false)), static_cast<int>(F5));
}

// --- The extended-flag distinction -----------------------------------------------------------

TEST(Win32KeyMapping, TheExtendedFlagSeparatesLeftAndRightModifiers)
{
    // 0x1D is the scan code shared by Ctrl variants; the E0 prefix is what tells them apart.
    EXPECT_EQ(KeyFromScanCode(0x01D, false), LeftControl);
    EXPECT_EQ(KeyFromScanCode(0x01D, true), RightControl);

    EXPECT_EQ(KeyFromScanCode(0x038, false), LeftAlt);
    EXPECT_EQ(KeyFromScanCode(0x038, true), RightAlt);

    EXPECT_NE(KeyFromScanCode(0x01D, false), KeyFromScanCode(0x01D, true))
        << "collapsing left/right ctrl breaks right-modifier bindings";
    EXPECT_NE(KeyFromScanCode(0x038, false), KeyFromScanCode(0x038, true));
}

TEST(Win32KeyMapping, TheShiftKeysKeepTheirDistinctScanCodes)
{
    // Shift left/right use DIFFERENT scan codes (0x2A / 0x36) rather than the E0 prefix, so they
    // must resolve distinctly even with extended=false.
    EXPECT_EQ(KeyFromScanCode(0x02A, false), LeftShift);
    EXPECT_EQ(KeyFromScanCode(0x036, false), RightShift);
    EXPECT_NE(LeftShift, RightShift);
}

TEST(Win32KeyMapping, TheExtendedSuperAndMenuKeysResolve)
{
    EXPECT_EQ(KeyFromScanCode(0x05B, true), LeftSuper);
    EXPECT_EQ(KeyFromScanCode(0x05C, true), RightSuper);
    EXPECT_EQ(KeyFromScanCode(0x05D, true), Menu);
}

TEST(Win32KeyMapping, TheNavigationClusterUsesTheExtendedFlagWithItsBareScanCode)
{
    // The message carries the BARE scan code (0x4B) plus the E0 flag; the table stores the
    // extended form (0x14B). This is exactly the bug the first implementation had: truncating to
    // the bare byte without the flag returns keypad 4 for a Left-arrow press.
    EXPECT_EQ(KeyFromScanCode(0x4B, true), Left) << "E0 + 0x4B is the Left arrow";
    EXPECT_EQ(KeyFromScanCode(0x4B, false), Keypad4) << "no E0 + 0x4B is keypad 4";

    EXPECT_EQ(KeyFromScanCode(0x4D, true), Right);
    EXPECT_EQ(KeyFromScanCode(0x48, true), Up);
    EXPECT_EQ(KeyFromScanCode(0x50, true), Down);
    EXPECT_EQ(KeyFromScanCode(0x47, true), Home);
    EXPECT_EQ(KeyFromScanCode(0x4F, true), End);
    EXPECT_EQ(KeyFromScanCode(0x49, true), PageUp);
    EXPECT_EQ(KeyFromScanCode(0x51, true), PageDown);
    EXPECT_EQ(KeyFromScanCode(0x52, true), Insert);
    EXPECT_EQ(KeyFromScanCode(0x53, true), Delete);
}

TEST(Win32KeyMapping, TheNavigationClusterDiffersFromTheKeypadAtTheSameBareScanCode)
{
    // The load-bearing assertion: the same bare scan code must resolve differently with and
    // without the E0 flag, or the keypad and the arrow cluster would collide.
    EXPECT_NE(KeyFromScanCode(0x4B, true), KeyFromScanCode(0x4B, false))
        << "Left arrow and keypad 4 share scan code 0x4B and must not collide";
    EXPECT_EQ(KeyFromScanCode(0x4B, true), Left);
    EXPECT_EQ(KeyFromScanCode(0x4B, false), Keypad4);
}

// --- Unknown scan codes ---------------------------------------------------------------------

TEST(Win32KeyMapping, AnUnmappedScanCodeReportsUnknown)
{
    // Scan codes outside the populated set report Unknown; a key must not be invented for them.
    EXPECT_EQ(KeyFromScanCode(0x07F, false), static_cast<int16_t>(UnknownKey));
    EXPECT_EQ(KeyFromScanCode(0x054, false), static_cast<int16_t>(UnknownKey))
        << "0x54 is not in the table (no F-key or nav key lives there)";

    // Note on 0x13F: the scan-code field is one byte, so a caller passing the extended form
    // WITHOUT setting `extended` gets 0x3F masked out of it -- which is F5. That is correct
    // behaviour, not a bug: the flag is the caller's statement about the E0 prefix. Asserting
    // it here documents the masking so a future reader does not "fix" it.
    EXPECT_EQ(KeyFromScanCode(0x13F, false), F5)
        << "the low byte wins when the extended flag is not set";
}

TEST(Win32KeyMapping, AnUnmappedExtendedScanCodeDoesNotInheritTheBareMeaning)
{
    // The reverse hazard: an E0-prefixed scan code with no table entry must report Unknown rather
    // than falling back to the non-extended key at the same bare byte. Without this, 0x14B
    // (Left arrow) could resolve as keypad 4 on any code path that lost the flag.
    const auto extendedOnly = KeyFromScanCode(0x3F, true);
    EXPECT_EQ(extendedOnly, static_cast<int16_t>(UnknownKey))
        << "E0 + 0x3F is not a key; it must not report F5";
}

TEST(Win32KeyMapping, TheTableIsTheExpectedSizeAndDenselyPopulated)
{
    const auto& table = GetScanToKeyTable();
    EXPECT_EQ(table.size(), 512u);

    size_t mapped = 0u;
    for (const auto key : table)
    {
        if (key != static_cast<int16_t>(UnknownKey))
            ++mapped;
    }
    // The transcribed table has 118 entries; a sudden change means a
    // transcription error rather than an intentional edit.
    EXPECT_EQ(mapped, 118u) << "the Win32 key table must stay at the 118 shipped entries";
}

// --- Reverse lookup --------------------------------------------------------------------------

TEST(Win32KeyMapping, TheReverseLookupFindsTheScanCodeForAKey)
{
    EXPECT_EQ(ScanCodeFromKey(A), 0x01Eu);
    EXPECT_EQ(ScanCodeFromKey(F5), 0x03Fu);
    EXPECT_EQ(ScanCodeFromKey(KeypadEnter), 0x11Cu);
    EXPECT_EQ(ScanCodeFromKey(RightControl), 0x11Du);
}

TEST(Win32KeyMapping, TheReverseLookupReportsUnknownForUnmappedKeys)
{
    EXPECT_EQ(ScanCodeFromKey(static_cast<int16_t>(Unknown)), -1);
    // World1 shares its numeric value with Equal in the frozen numbering, so it is not an
    // independent reverse target; asserting the sentinel behaviour on Unknown is the meaningful check.
}

TEST(Win32KeyMapping, ForwardAndReverseAgreeForEveryMappedEntry)
{
    // The two directions must describe the same table, or a binding would save one scan code and
    // reload as another.
    const auto& table = GetScanToKeyTable();
    for (uint32_t scan = 0; scan < table.size(); ++scan)
    {
        const int16_t key = table[scan];
        if (key == static_cast<int16_t>(UnknownKey))
            continue;

        const int32_t back = ScanCodeFromKey(key);
        EXPECT_GE(back, 0) << "key " << key << " has no reverse scan code";
        // The reverse map returns the FIRST scan code for a key. Where a key appears once this is
        // exact; the table has no duplicate values, so it must match precisely.
        EXPECT_EQ(static_cast<uint32_t>(back), scan)
            << "scan 0x" << std::hex << scan << " -> key " << std::dec << key
            << " -> scan " << back << " (round-trip mismatch)";
    }
}
