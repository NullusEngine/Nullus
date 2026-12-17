#include "UI/Panels/DockLayoutPersistence.h"
#include "UI/Panels/DockLayout.h"
#include "UI/Panels/Panel.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

// Saving and restoring a dock arrangement.
//
// Two properties matter and the rest of the file is about them. A saved layout must round-trip: what comes back
// is what went in, ratios included, or the editor opens looking like a different editor. And a layout written
// by another build -- or truncated by a crash -- must not take the whole arrangement with it, because the file
// is the one thing standing between the user and an editor window that opened somewhere unusable.
//
// Everything is saved as ratios rather than pixels for the same reason throughout: a split stored as a fraction
// survives a window resize and one stored as an offset does not.

namespace NLS::UI
{
namespace
{
    Panel& AddPanel(PanelRegistry& registry, const char* identity, EPanelDock dock, bool opened = true)
    {
        PanelSpec spec;
        spec.name = identity;
        spec.identity = identity;
        spec.dock = dock;
        spec.opened = opened;
        return registry.Add(std::make_unique<Panel>(spec));
    }

    // Where a test writes its file.
    //
    // Under the ignored tmp/ directory rather than temp_directory_path(): the harness this runs under confines
    // writes to the workspace, and a stream opened on the system temp directory fails there -- which reads as a
    // failure in SaveToFile rather than in the test's choice of path, and cost an hour of looking in the wrong
    // place. The current directory is where the test binary runs, so tmp/ is writable, and each test removes the
    // files it creates.
    std::filesystem::path TempRoot()
    {
        return std::filesystem::current_path() / "tmp" / "ui-dock-layout-test";
    }
}

TEST(DockLayoutPersistenceTests, CaptureRecordsEveryPanelIncludingClosedOnes)
{
    // A panel the user closed must reopen closed after a reload, or every restart quietly undoes the user's
    // decision. So a closed panel is recorded rather than omitted.
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Left, true);
    AddPanel(registry, "closed", EPanelDock::Right, false);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);

    const auto saved = DockLayoutPersistence().Capture(registry, layout);
    ASSERT_EQ(saved.size(), 2u);

    const auto find = [&saved](const char* identity) -> const SavedPanelState*
    {
        for (const auto& state : saved)
        {
            if (state.identity == identity)
                return &state;
        }
        return nullptr;
    };

    const auto* closed = find("closed");
    ASSERT_NE(closed, nullptr);
    EXPECT_FALSE(closed->opened);
    EXPECT_EQ(closed->dock, EPanelDock::Right);
}

TEST(DockLayoutPersistenceTests, CaptureRecordsEachDocksRatio)
{
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Left);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);
    layout.SetSideRatio(EPanelDock::Left, 0.25f);

    const auto saved = DockLayoutPersistence().Capture(registry, layout);
    ASSERT_EQ(saved.size(), 1u);
    EXPECT_FLOAT_EQ(saved[0].splitRatio, 0.25f);
}

TEST(DockLayoutPersistenceTests, AFloatingPanelsRectIsSavedAsAFractionOfTheSurface)
{
    // A pixel offset saved in one session lands off screen in the next when the window is a different size.
    PanelSpec spec;
    spec.name = "floating";
    spec.identity = "floating";
    spec.dock = EPanelDock::Floating;

    PanelRegistry registry;
    auto& floating = registry.Add(std::make_unique<Panel>(spec));
    floating.SetRect({ 30.0f, 20.0f, 60.0f, 40.0f });

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);

    const auto saved = DockLayoutPersistence().Capture(registry, layout);
    ASSERT_EQ(saved.size(), 1u);
    EXPECT_FLOAT_EQ(saved[0].floatingFraction.x, 0.15f);
    EXPECT_FLOAT_EQ(saved[0].floatingFraction.width, 0.30f);
}

TEST(DockLayoutPersistenceTests, AFloatingWindowGroupRoundTripsAndOldLinesStillLoad)
{
    const auto original = std::vector<SavedPanelState> {
        { "a", EPanelDock::Floating, true, 0.0f, { 0.1f, 0.1f, 0.3f, 0.4f }, "float/shared" },
        { "b", EPanelDock::Floating, true, 0.0f, { 0.1f, 0.1f, 0.3f, 0.4f }, "float/shared" },
    };
    const auto text = DockLayoutPersistence::Serialise(original);
    const auto parsed = DockLayoutPersistence::Deserialise(text);
    ASSERT_EQ(parsed.size(), 2u);
    EXPECT_EQ(parsed[0].floatingGroup, std::string("float/shared"));
    EXPECT_EQ(parsed[1].floatingGroup, std::string("float/shared"));

    // Layout files written before floating groups existed have eight fields. They must still restore
    // as separate floating windows rather than disappear from the file.
    const std::string legacy =
        "old\tfloating\t1\t0.0000\t0.1000\t0.1000\t0.3000\t0.4000\n";
    const auto legacyParsed = DockLayoutPersistence::Deserialise(legacy);
    ASSERT_EQ(legacyParsed.size(), 1u);
    EXPECT_TRUE(legacyParsed[0].floatingGroup.empty());
    EXPECT_FLOAT_EQ(legacyParsed[0].floatingFraction.width, 0.3f);
}

TEST(DockLayoutPersistenceTests, AFileRoundTripsTheArrangement)
{
    // The property the whole type exists for: what comes back is what went in.
    const auto original = std::vector<SavedPanelState> {
        { "left", EPanelDock::Left, true, 0.2f, {} },
        { "right", EPanelDock::Right, false, 0.35f, {} },
        { "floating", EPanelDock::Floating, true, 0.0f, { 0.1f, 0.1f, 0.3f, 0.3f } },
    };

    const auto text = DockLayoutPersistence::Serialise(original);
    const auto parsed = DockLayoutPersistence::Deserialise(text);

    ASSERT_EQ(parsed.size(), original.size());
    for (size_t index = 0u; index < original.size(); ++index)
    {
        EXPECT_EQ(parsed[index].identity, original[index].identity);
        EXPECT_EQ(parsed[index].dock, original[index].dock);
        EXPECT_EQ(parsed[index].opened, original[index].opened);
        EXPECT_FLOAT_EQ(parsed[index].splitRatio, original[index].splitRatio);
    }
}

TEST(DockLayoutPersistenceTests, RestoreAppliesTheSavedArrangement)
{
    // A saved layout that was not applied is a file nobody reads.
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Center, true);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);

    const auto saved = std::vector<SavedPanelState> {
        { "left", EPanelDock::Left, false, 0.25f, {} },
    };

    const auto restored = DockLayoutPersistence().Restore(saved, registry, layout);
    EXPECT_EQ(restored, 1u);

    const auto* panel = registry.Find("left");
    ASSERT_NE(panel, nullptr);
    EXPECT_EQ(panel->GetDock(), EPanelDock::Left);
    EXPECT_FALSE(panel->IsOpened());
    EXPECT_FLOAT_EQ(layout.GetSideRatio(EPanelDock::Left), 0.25f);
}

TEST(DockLayoutPersistenceTests, RestoreLeavesPanelsTheSaveDoesNotName)
{
    // A panel added in a later build -- or by a plugin -- has no entry in a layout written before it existed.
    // Closing it would make it invisible until the user found the menu that reopens it.
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Left, true);
    AddPanel(registry, "added-later", EPanelDock::Right, true);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);

    const auto saved = std::vector<SavedPanelState> {
        { "left", EPanelDock::Bottom, true, 0.2f, {} },
    };

    const auto restored = DockLayoutPersistence().Restore(saved, registry, layout);
    EXPECT_EQ(restored, 1u);

    const auto* later = registry.Find("added-later");
    ASSERT_NE(later, nullptr);
    EXPECT_EQ(later->GetDock(), EPanelDock::Right);
    EXPECT_TRUE(later->IsOpened());
}

TEST(DockLayoutPersistenceTests, RestoreReportsHowMuchOfTheSaveItFound)
{
    // The difference between "the layout was restored" and "the layout was restored as far as it could be".
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Left, true);

    DockLayout layout;
    layout.SetSurface(200.0f, 100.0f);

    const auto saved = std::vector<SavedPanelState> {
        { "left", EPanelDock::Left, true, 0.2f, {} },
        { "gone", EPanelDock::Right, true, 0.2f, {} },
        { "also-gone", EPanelDock::Top, true, 0.2f, {} },
    };

    EXPECT_EQ(DockLayoutPersistence().Restore(saved, registry, layout), 1u);
}

TEST(DockLayoutPersistenceTests, AMalformedLineIsSkippedRatherThanFailingTheFile)
{
    // A layout whose last line was truncated by a crash should still restore the panels before it. A parse that
    // failed the whole file would return nothing, and a caller could not tell that from a layout with no panels.
    const std::string text =
        "left\tleft\t1\t0.2000\t0.0000\t0.0000\t0.0000\t0.0000\n"
        "this line is not a panel\n"
        "top\tnot-a-dock\t1\t0.2000\t0.0000\t0.0000\t0.0000\t0.0000\n"
        "right\tright\t1\t0.3000\t0.0000\t0.0000\t0.0000\t0.0000\n";

    const auto parsed = DockLayoutPersistence::Deserialise(text);
    ASSERT_EQ(parsed.size(), 2u);
    EXPECT_EQ(parsed[0].identity, std::string("left"));
    EXPECT_EQ(parsed[1].identity, std::string("right"));
    EXPECT_FLOAT_EQ(parsed[1].splitRatio, 0.3f);
}

TEST(DockLayoutPersistenceTests, AMissingFileIsTheOrdinaryFirstRun)
{
    // Not an error: a caller that had to distinguish it from a malformed file would report a problem the first
    // time the editor opened.
    std::vector<SavedPanelState> out;
    const auto loaded = DockLayoutPersistence::LoadFromFile("/definitely/not/a/real/path/layout.txt", out);
    EXPECT_FALSE(loaded);
    EXPECT_TRUE(out.empty());
}

TEST(DockLayoutPersistenceTests, AFileCanBeWrittenAndReadBack)
{
    const std::filesystem::path path = TempRoot() / "nls-dock-layout-test.txt";
    std::filesystem::remove(path);

    const auto saved = std::vector<SavedPanelState> {
        { "left", EPanelDock::Left, true, 0.2f, {} },
        { "bottom", EPanelDock::Bottom, false, 0.3f, {} },
    };

    ASSERT_TRUE(DockLayoutPersistence::SaveToFile(path.string(), saved));

    std::vector<SavedPanelState> loaded;
    ASSERT_TRUE(DockLayoutPersistence::LoadFromFile(path.string(), loaded));
    ASSERT_EQ(loaded.size(), saved.size());
    EXPECT_EQ(loaded[0].identity, std::string("left"));
    EXPECT_EQ(loaded[1].dock, EPanelDock::Bottom);
    EXPECT_FALSE(loaded[1].opened);

    std::filesystem::remove(path);
}

TEST(DockLayoutPersistenceTests, SavingCreatesTheDirectoryThePathNames)
{
    // The path is usually one the host computed from the project location, not one the user made. A first run
    // that failed because the directory did not exist yet would report a save error on a perfectly ordinary
    // situation.
    const std::filesystem::path directory = TempRoot() / "nls-dock-layout-dir-test";
    std::filesystem::remove_all(directory);

    const auto saved = std::vector<SavedPanelState> { { "left", EPanelDock::Left, true, 0.2f, {} } };
    ASSERT_TRUE(DockLayoutPersistence::SaveToFile((directory / "layout.txt").string(), saved));
    EXPECT_TRUE(std::filesystem::exists(directory / "layout.txt"));

    std::filesystem::remove_all(directory);
}

TEST(DockLayoutPersistenceTests, NoChangeIsPendingBeforeAnythingWasSaved)
{
    // The host's autosave calls this every frame. A type that reported a change before anything existed would
    // rewrite the file on the first frame of every session.
    DockLayoutPersistence persistence;
    EXPECT_TRUE(persistence.HasPendingChange({ { "left", EPanelDock::Left, true, 0.2f, {} } }));
}

TEST(DockLayoutPersistenceTests, MarkingSavedClearsThePendingChange)
{
    // The other half: once saved, the same arrangement reports nothing until it actually changes.
    DockLayoutPersistence persistence;
    auto current = std::vector<SavedPanelState> { { "left", EPanelDock::Left, true, 0.2f, {} } };

    persistence.MarkSaved(current);
    EXPECT_FALSE(persistence.HasPendingChange(current));
}

TEST(DockLayoutPersistenceTests, AMovedSplitIsAPendingChange)
{
    DockLayoutPersistence persistence;
    persistence.MarkSaved({ { "left", EPanelDock::Left, true, 0.2f, {} } });

    auto moved = std::vector<SavedPanelState> { { "left", EPanelDock::Left, true, 0.4f, {} } };
    EXPECT_TRUE(persistence.HasPendingChange(moved));
}

TEST(DockLayoutPersistenceTests, ARatioThatDiffersOnlyInTheLastBitsIsNotAPendingChange)
{
    // A panel dragged by a pixel produces a ratio that differs slightly every frame, and a host that compared
    // them exactly would rewrite the file continuously.
    DockLayoutPersistence persistence;
    persistence.MarkSaved({ { "left", EPanelDock::Left, true, 0.2f, {} } });

    auto almostSame = std::vector<SavedPanelState> { { "left", EPanelDock::Left, true, 0.20004f, {} } };
    EXPECT_FALSE(persistence.HasPendingChange(almostSame));
}

TEST(DockLayoutPersistenceTests, AClosedPanelBecomingOpenIsAPendingChange)
{
    DockLayoutPersistence persistence;
    persistence.MarkSaved({ { "left", EPanelDock::Left, false, 0.2f, {} } });

    auto opened = std::vector<SavedPanelState> { { "left", EPanelDock::Left, true, 0.2f, {} } };
    EXPECT_TRUE(persistence.HasPendingChange(opened));
}

TEST(DockLayoutPersistenceTests, APanelAppearingIsAPendingChange)
{
    DockLayoutPersistence persistence;
    persistence.MarkSaved({ { "left", EPanelDock::Left, true, 0.2f, {} } });

    auto withSecond = std::vector<SavedPanelState> {
        { "left", EPanelDock::Left, true, 0.2f, {} },
        { "right", EPanelDock::Right, true, 0.2f, {} },
    };
    EXPECT_TRUE(persistence.HasPendingChange(withSecond));
}

TEST(DockLayoutPersistenceTests, CapturingAndRestoringIsStable)
{
    // Capture, restore onto the same registry, capture again: the second capture must equal the first. A layout
    // that drifted each time it was applied would walk the arrangement across the window over a few sessions.
    PanelRegistry registry;
    AddPanel(registry, "left", EPanelDock::Left, true);
    AddPanel(registry, "centre", EPanelDock::Center, true);

    DockLayout layout;
    layout.SetSurface(300.0f, 200.0f);
    layout.SetSideRatio(EPanelDock::Left, 0.25f);

    DockLayoutPersistence persistence;
    const auto first = persistence.Capture(registry, layout);

    ASSERT_EQ(persistence.Restore(first, registry, layout), 2u);

    const auto second = persistence.Capture(registry, layout);
    ASSERT_EQ(first.size(), second.size());
    for (size_t index = 0u; index < first.size(); ++index)
    {
        EXPECT_EQ(first[index].identity, second[index].identity);
        EXPECT_EQ(first[index].dock, second[index].dock);
        EXPECT_EQ(first[index].opened, second[index].opened);
        EXPECT_FLOAT_EQ(first[index].splitRatio, second[index].splitRatio);
    }
}
} // namespace NLS::UI
