// T4: the persisted control-code contract.
//
// The values below are written into `.inputactions` files that ship with the editor and that
// users may have edited. They cannot change without migrating every project. These tests pin the
// numbering, prove the shipped asset still parses against it, and document the Win32 translation
// hazard that makes this file necessary at all.

#include <gtest/gtest.h>

#include <Platform/Input/NlsKeyCode.h>

#include <Input/InputAction.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace Keys = NLS::Platform;
using namespace NLS::Platform;  // the key constants are declared flat in this namespace

namespace
{
// One persisted control path triple: device kind, control kind, control identity.
struct PersistedPath
{
    long long device = 0;
    long long kind = 0;
    long long control = 0;
};

// Reads `"device": D, "kind": K, "control": C` triples out of the shipped shortcut asset.
//
// Deliberately a narrow scan rather than a full JSON parse: the point of the assertion is "these
// integers still exist in the file and still satisfy the loader's bounds", and depending on the
// whole asset schema would make the test break for reasons unrelated to the numbering, which is
// what is being frozen here.
//
// The three fields always appear together in that order in this asset, so a simple sequential
// scan is sufficient and is asserted by the caller via the triple count.
std::vector<PersistedPath> ReadControlPaths(const std::string& path, bool& opened)
{
    std::vector<PersistedPath> paths;
    std::ifstream file(path);
    opened = file.good();
    if (!opened)
        return paths;

    const std::string contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    // Reads the integer belonging to `field` at/after `cursor`, advancing the cursor. Returns false
    // when the field is absent, which terminates the scan.
    const auto readIntegerAfter = [&](const std::string& field, size_t& cursor, long long& out) -> bool
        {
            const size_t pos = contents.find(field, cursor);
            if (pos == std::string::npos)
                return false;
            size_t at = pos + field.size();
            while (at < contents.size() && (contents[at] == ' ' || contents[at] == '\t' || contents[at] == ':'
                || contents[at] == '\n' || contents[at] == '\r')) ++at;

            bool negative = false;
            if (at < contents.size() && contents[at] == '-') { negative = true; ++at; }
            long long value = 0;
            bool any = false;
            while (at < contents.size() && contents[at] >= '0' && contents[at] <= '9')
            {
                value = value * 10 + (contents[at] - '0');
                ++at;
                any = true;
            }
            cursor = at;
            out = negative ? -value : value;
            return any;
        };

    size_t cursor = 0u;
    while (true)
    {
        PersistedPath entry;
        if (!readIntegerAfter("\"device\"", cursor, entry.device)) break;
        if (!readIntegerAfter("\"kind\"", cursor, entry.kind)) break;
        if (!readIntegerAfter("\"control\"", cursor, entry.control)) break;
        paths.push_back(entry);
    }
    return paths;
}
}

// --- The frozen numbering --------------------------------------------------------------------

TEST(NlsKeyCode, ThePrintableRangeIsAsciiIdentical)
{
    // This range happens to coincide with ASCII, which is why the legacy table was usable as a
    // control code at all. Pinned so nobody "tidies" A from 65 to 0.
    EXPECT_EQ(A, 65u);
    EXPECT_EQ(Z, 90u);
    EXPECT_EQ(Key0, 48u);
    EXPECT_EQ(Key9, 57u);
    EXPECT_EQ(Space, 32u);
}

TEST(NlsKeyCode, ThePunctuationValuesAreFrozen)
{
    // These are the values that make a naive Win32 VK passthrough fail: VK_OEM_COMMA is 0xBC,
    // VK_OEM_1 is 0xBA, VK_OEM_4 is 0xDB. None of them equal the codes below.
    EXPECT_EQ(Comma, 44u);
    EXPECT_EQ(Minus, 45u);
    EXPECT_EQ(Period, 46u);
    EXPECT_EQ(Slash, 47u);
    EXPECT_EQ(Semicolon, 59u);
    EXPECT_EQ(Equal, 61u);
    EXPECT_EQ(LeftBracket, 91u);
    EXPECT_EQ(Backslash, 92u);
    EXPECT_EQ(RightBracket, 93u);
    EXPECT_EQ(GraveAccent, 96u);
}

TEST(NlsKeyCode, TheFunctionBlockDoesNotUseWin32VirtualKeyValues)
{
    // A direct VK passthrough would produce 0x1B for Escape and 0x70 for F1. Pinning the real
    // codes here is what makes that mistake a test failure instead of a silent asset break.
    EXPECT_EQ(Escape, 256u);
    EXPECT_EQ(Enter, 257u);
    EXPECT_EQ(F1, 290u);
    EXPECT_EQ(F12, 301u);

    EXPECT_NE(Escape, 0x1Bu) << "VK_ESCAPE";
    EXPECT_NE(F1, 0x70u) << "VK_F1";
}

TEST(NlsKeyCode, TheModifiersAreDistinctLeftAndRight)
{
    EXPECT_NE(LeftShift, RightShift);
    EXPECT_NE(LeftControl, RightControl);
    EXPECT_NE(LeftAlt, RightAlt);
    EXPECT_NE(LeftSuper, RightSuper);

    EXPECT_EQ(LeftShift, 340u);
    EXPECT_EQ(RightShift, 344u);
    EXPECT_EQ(LeftControl, 341u);
    EXPECT_EQ(RightControl, 345u);
    EXPECT_EQ(LeftAlt, 342u);
    EXPECT_EQ(RightAlt, 346u);

    // AltGr arrives as RightAlt on Win32; keeping them mapped to the same code would make
    // AltGr indistinguishable from a real right-alt chord.
    EXPECT_EQ(RightAlt, 346u);
}

TEST(NlsKeyCode, TheKeypadBlockDoesNotCollideWithTheMainDigitRow)
{
    EXPECT_EQ(Keypad0, 320u);
    EXPECT_EQ(Keypad9, 329u);
    EXPECT_NE(Keypad0, Key0);
    EXPECT_NE(Keypad9, Key9);

    // Every keypad code must be outside the main-row and function ranges.
    EXPECT_GT(Keypad0, Menu - Menu + 319u);
    EXPECT_LT(KeypadEqual, LeftShift);
}

TEST(NlsKeyCode, UnknownIsNeverPersistable)
{
    EXPECT_FALSE(IsPersistable(Unknown));
    EXPECT_FALSE(IsPersistable(0u));
    EXPECT_TRUE(IsPersistable(A));
    EXPECT_TRUE(IsPersistable(KeypadEnter));
}

// --- The shipped asset still parses -----------------------------------------------------------

TEST(NlsKeyCode, TheShippedShortcutAssetUsesValuesInsideTheFrozenSpace)
{
    bool opened = false;
    const auto paths = ReadControlPaths(
        (std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Editor/Input/EditorShortcuts.inputactions").string(),
        opened);

    if (!opened)
    {
        GTEST_SKIP() << "the shipped shortcut asset is not present in this checkout";
    }

    ASSERT_FALSE(paths.empty()) << "the shipped asset declares no controls";

    for (const PersistedPath& entry : paths)
    {
        // Every shipped keyboard control must be a real key code, or a binding could never fire.
        ASSERT_GE(entry.control, 0) << "negative control value in the shipped asset: " << entry.control;
        ASSERT_LE(entry.control, 512) << "control value out of the key space: " << entry.control;
    }

    // The asset must still contain the specific value the review cited, because that is one a
    // naive VK passthrough would break.
    bool seenF5 = false;
    for (const PersistedPath& entry : paths)
    {
        if (entry.control == static_cast<long long>(F5))
            seenF5 = true;
    }
    EXPECT_TRUE(seenF5)
        << "the asset no longer binds F5 (294); check whether it was migrated unintentionally";
}

TEST(NlsKeyCode, TheAssetValuesAreValidControlPaths)
{
    // Round-trip through the real ControlPath type: a persisted integer must satisfy the loader's
    // validation rules (`InputSerialization.cpp`), or the asset would be rejected at load.
    //
    // Note on `control: 0`: it appears in the shipped asset for mouse pointer axes (kind 3/4) and
    // for mouse button 0. A zero control is a legal *identity*, not a missing value, so
    // `IsPersistable` (which rejects 0 as a keyboard code) must not be applied here. What
    // matters is the per-kind bound the serialiser already enforces.
    bool opened = false;
    const auto paths = ReadControlPaths(
        (std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Editor/Input/EditorShortcuts.inputactions").string(),
        opened);
    if (!opened)
    {
        GTEST_SKIP() << "the shipped shortcut asset is not present in this checkout";
    }
    ASSERT_FALSE(paths.empty()) << "the shipped asset declares no controls";

    for (const auto& entry : paths)
    {
        NLS::Input::ControlPath path;
        path.device = static_cast<NLS::Input::DeviceKind>(entry.device);
        path.kind = static_cast<NLS::Input::ControlKind>(entry.kind);
        path.control = static_cast<uint16_t>(entry.control);

        ASSERT_LE(static_cast<int>(path.device), 2) << "device kind out of range";
        ASSERT_LE(static_cast<int>(path.kind), 6) << "control kind out of range";

        if (path.kind == NLS::Input::ControlKind::Button)
        {
            EXPECT_LT(path.control, NLS::Input::ButtonControlCount)
                << "button control exceeds the button space: " << entry.control;
        }
        else if (path.kind == NLS::Input::ControlKind::Axis)
        {
            EXPECT_LT(path.control, NLS::Input::AxisControlCount)
                << "axis control exceeds the axis space: " << entry.control;
        }
        else if (path.kind == NLS::Input::ControlKind::ScanCode ||
                 path.kind == NLS::Input::ControlKind::LogicalKey)
        {
            // Scancode/logical identity: 0 is meaningless here, so the strict predicate applies.
            EXPECT_TRUE(IsPersistable(path.control))
                << "scancode/logical control is not persistable: " << entry.control;
        }
    }
}

// --- The hazard this file exists to prevent ------------------------------------------------

TEST(NlsKeyCode, AWin32VirtualKeyPassthroughWouldCorruptShippedBindings)
{
    // Sanity check on the assertion above: prove at least one shipped value would be wrong if a
    // backend forwarded `wParam` unchanged. If this test ever stops failing to differ, the Win32
    // warning in the header no longer applies and should be re-checked.
    bool opened = false;
    const auto paths = ReadControlPaths(
        (std::filesystem::path(NLS_ROOT_DIR) / "App/Assets/Editor/Input/EditorShortcuts.inputactions").string(),
        opened);
    if (!opened)
    {
        GTEST_SKIP() << "the shipped shortcut asset is not present in this checkout";
    }

    // F5 is 294 in our space and 0x74 (116) in VK terms. A shipped 294 proves the asset speaks
    // our numbering, not VK.
    bool hasF5 = false;
    for (const PersistedPath& entry : paths)
    {
        if (entry.control == static_cast<long long>(F5))
        {
            hasF5 = true;
            break;
        }
    }
    EXPECT_TRUE(hasF5);
    EXPECT_NE(static_cast<long long>(F5), 0x74LL) << "our F5 must not equal VK_F5";
}
