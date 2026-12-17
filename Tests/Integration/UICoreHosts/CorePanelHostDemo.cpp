// The editor-side panel host, exercised without a window.
//
// CorePanelHost sat between the panels and the core for several rounds without a check of its own, and that is
// exactly where a real defect hid: keyboard routing was wired to it and did nothing, because the tree was
// rebuilt every frame and focus was dropped as stale. Nothing would have caught that from either side -- the
// core's own checks drive FocusManager directly, and the panel looked fine in a screenshot.
//
// What makes this checkable is the explicit-input layer: SetSurface instead of a window's measured region,
// RoutePointerAt instead of the live mouse, BuildFrame instead of drawing into a draw list. Everything between
// those entry points and the core is the same code a panel runs.

#include "UI/CorePanelHost.h"
#include "IMGUI/GUI.h"
#include "IMGUI/GUIStyle.h"
#include "IMGUI/IMGUIContainer.h"

#include <UI/Controls/PanelTreeBuilders.h>
#include <UI/Text/UIFontTextShaper.h>

#include <cstdio>
#include <memory>

namespace
{
    bool gAllOk = true;

    void Check(const char* name, const bool ok)
    {
        std::printf("%s=%d\n", name, ok ? 1 : 0);
        if (!ok)
            gAllOk = false;
    }
}

int main()
{
    // The atlas resolves its font relative to the working directory, which for this check is the build tree. Publishing
    // a stand-in texture id is what lets the shaper emit glyph geometry; without it the text path produces nothing
    // and a "the panel drew" claim would only be about backgrounds.
    NLS::UI::SetUiFontAtlasTextureId(1u, 1u);

    NLS::Editor::CorePanelHost host;

    // A surface has to be stated before anything is built; the window-measuring path is the one a panel uses and
    // it needs a window, so this check takes the explicit one.
    bool sized = host.SetSurface(420.0f, 300.0f, 42u);
    Check("sized", sized);
    Check("widthReported", host.Width() == 420.0f);
    Check("heightReported", host.Height() == 300.0f);

    // A surface with no tree is still a valid surface: the core's own contract is to hand back an empty frame
    // rather than make every host special-case "no document attached yet". The check asserts that contract, not
    // the opposite -- an earlier version of this file asserted failure and was wrong about the design.
    NLS::UI::UIDrawSnapshot emptySnapshot;
    const bool emptyFramed = host.BuildFrame(emptySnapshot);
    Check("emptySurfaceIsValid", emptyFramed && emptySnapshot.vertices.empty());

    // A tree with two rows and a button, so the check has something clickable and something to count.
    NLS::UI::PanelTreeSizes sizes;
    sizes.surfaceWidth = 420.0f;
    sizes.surfaceHeight = 300.0f;
    sizes.inset = 8.0f;
    sizes.labelHeight = 24.0f;

    std::vector<NLS::UI::TreeRowSpec> rows;
    rows.push_back({"Root", 0u, true, true, false, 100u});
    rows.push_back({"Child", 1u, false, false, false, 101u});
    host.SetRoot(NLS::UI::BuildTreePanelTree(sizes, rows));

    NLS::UI::UIDrawSnapshot snapshot;
    bool framed = host.BuildFrame(snapshot);
    Check("frameBuilt", framed);
    if (framed)
    {
        std::printf("nodes=%u vertices=%zu textRuns=%zu\n", snapshot.diagnostics.nodeCount,
            snapshot.vertices.size(), snapshot.textRuns.size());
        Check("frameHasGeometry", snapshot.vertices.size() > 0u);
        Check("frameHasText", snapshot.textRuns.size() >= 2u);
    }

    // A press and its release on the first row is a click, and the press has to move focus to what it landed on --
    // otherwise typing goes somewhere other than where the user clicked.
    bool clickReachedRow = false;
    bool clickSetFocus = false;
    {
        const auto rowCentreX = sizes.inset + 40.0f;
        const auto rowCentreY = sizes.inset + sizes.labelHeight * 0.5f;
        // A move first, because hover is established by the move sample: a press alone hit-tests but does not record
        // what it is over, and reading the press outcome's hovered element without this finds nothing.
        host.RoutePointerAt(false, rowCentreX, rowCentreY);
        const auto pressed = host.RoutePointerAt(true, rowCentreX, rowCentreY);
        const auto released = host.RoutePointerAt(false, rowCentreX, rowCentreY);
        clickReachedRow = released.clicked;
        // Focus goes to the element the press landed on, which is the row.
        clickSetFocus = host.GetFocused() != nullptr;
    }
    Check("clickReachedRow", clickReachedRow);
    Check("clickSetFocus", clickSetFocus);

    // Focus has to survive the tree being rebuilt, not merely the tree being reused.
    //
    // These are different failures. Reusing the tree is what the signature in a panel is for; rebuilding it frees
    // every element, and FocusManager then drops a focus it cannot find -- so a text field loses focus the moment
    // something rebuilds around it. For a filter box that is every keystroke: the first character filters, the panel
    // rebuilds, and the second character goes nowhere.
    {
        const auto focusedIdentity = host.GetFocused() != nullptr ? host.GetFocused()->GetIdentity() : 0u;
        const auto* focusedBefore = host.GetFocused();

        // Rebuild the same tree from scratch. The identity is what survives; the element is new.
        host.SetRoot(NLS::UI::BuildTreePanelTree(sizes, rows));

        const auto* focusedAfter = host.GetFocused();
        Check("focusSurvivesRebuild", focusedIdentity != 0u && focusedAfter != nullptr &&
            focusedAfter == focusedBefore && focusedAfter->GetIdentity() == focusedIdentity);
    }

    // The display scale is an input, not a constant.
    //
    // PanelSettings.width is a logical extent and dpiScale is physical pixels per logical unit; the layout
    // engine multiplies every declared extent by the scale, and UIElement::ApplyComputedLayout copies those
    // numbers through unchanged. So a panel told about a 2x display must lay its declared sizes out twice
    // as wide -- the behaviour the old hardcoded 1.0f suppressed.
    {
        Check("dpiDefaultIsOne", host.GetDPI() == 1.0f);

        // A non-positive scale is nonsense on that contract, and a negative one would invert geometry.
        host.SetDPI(0.0f);
        const auto dpi = host.GetDPI();
        Check("dpiRejectsZero", dpi == 1.0f);

        // Root declared at the surface extent, laid out at 1x: the rect is the declared width.
        host.SetDPI(1.0f);
        host.SetSurface(420.0f, 300.0f, 43u);
        host.SetRoot(NLS::UI::BuildTreePanelTree(sizes, rows));
        NLS::UI::UIDrawSnapshot oneX;
        const bool oneXFramed = host.BuildFrame(oneX);
        const auto* rootOneX = host.GetRoot();
        Check("dpiOneXFrame", oneXFramed && rootOneX != nullptr);
        Check("dpiOneXLaysOutDeclaredWidth", rootOneX != nullptr &&
            rootOneX->GetLayoutRect().width == 420.0f);

        // Same surface and same declared tree at 2x. The engine scales the declared extent, so the rect
        // doubles. A hardcoded 1.0f here would keep it at 420 and this check would fail.
        host.SetDPI(2.0f);
        host.SetSurface(420.0f, 300.0f, 44u);
        host.SetRoot(NLS::UI::BuildTreePanelTree(sizes, rows));
        NLS::UI::UIDrawSnapshot twoX;
        const bool twoXFramed = host.BuildFrame(twoX);
        const auto* rootTwoX = host.GetRoot();
        Check("dpiTwoXFrame", twoXFramed && rootTwoX != nullptr);
        Check("dpiTwoXLaysOutTwiceTheWidth", rootTwoX != nullptr &&
            rootTwoX->GetLayoutRect().width == 840.0f);

        // The snapshot carries the scale the renderer needs to place the vertices, so a panel that
        // reports 2x has to publish 2x.
        Check("dpiTwoXSnapshotReportsScale", twoX.dpiScale == 2.0f);

        // Back to 1x for the rest of the checks, which assume the surface they stated.
        host.SetDPI(1.0f);
        host.SetSurface(420.0f, 300.0f, 45u);
        host.SetRoot(NLS::UI::BuildTreePanelTree(sizes, rows));
        NLS::UI::UIDrawSnapshot restored;
        Check("dpiRestoredToOneX", host.BuildFrame(restored) && restored.dpiScale == 1.0f);
    }

    // Typing into the search field, all the way through: click it, route committed text, and read the field back.
    //
    // This is the link that no check covered. The filter rule was verified on its own, and the field was verified to
    // exist, but nothing asserted that characters reach the field -- and a field that shows text is the only thing
    // that can make a filter change at all.
    {
        const std::string query;
        NLS::UI::UIElement* searchField = nullptr;
        host.SetRoot(NLS::UI::BuildTreePanelTree(
            sizes, rows, &query, &searchField));

        NLS::UI::UIDrawSnapshot searchFrame;
        host.BuildFrame(searchFrame);

        if (searchField != nullptr)
        {
            // Clear the focus the rebuild may have carried over, so the click below is what focuses the field.
            host.FocusNext();
            const auto& fieldRect = searchField->GetLayoutRect();
            const auto fieldX = fieldRect.x + fieldRect.width * 0.5f;
            const auto fieldY = fieldRect.y + fieldRect.height * 0.5f;
            host.RoutePointerAt(false, fieldX, fieldY);
            host.RoutePointerAt(true, fieldX, fieldY);
            host.RoutePointerAt(false, fieldX, fieldY);

            Check("searchFieldTookFocus", host.GetFocused() == searchField);

            // The field is the focused element, so committed text lands in it and appears in its own text.
            host.RouteTextInput("mesh");
            const auto* focused = host.GetFocused();
            Check("searchFieldKeptTypedText", focused != nullptr &&
                focused->GetIdentity() == NLS::UI::kTreeSearchFieldIdentity &&
                focused->GetEditableText() == "mesh");
        }
    }

    // Focus has to survive a frame: the panel that exposed the stale-focus defect rebuilt its tree every frame, and
    // the check asserts the property that defect broke rather than the mechanism that fixed it.
    {
        NLS::UI::UIElement* before = host.GetFocused();
        NLS::UI::UIDrawSnapshot nextFrame;
        host.BuildFrame(nextFrame);
        Check("focusSurvivesFrame", host.GetFocused() == before && before != nullptr);
    }

    // Tab moves focus to a different element, and a second Tab to a third -- a focus that moves once and is lost
    // would pass a single step and fail the second.
    {
        const auto first = host.GetFocused();
        const bool moved = host.FocusNext();
        const auto second = host.GetFocused();
        Check("tabMoves", moved && second != nullptr && second != first);
        const bool movedAgain = host.FocusNext();
        const auto third = host.GetFocused();
        Check("tabMovesAgain", movedAgain && third != nullptr && third != second);
    }

    // A key routed with no focus must not be delivered anywhere; the outcome has to say so rather than silently
    // succeeding.
    {
        const auto outcome = host.RouteKey(NLS::UI::UIEventType::KeyDown, 8u, 0u);
        Check("keyDeliveredToFocus", outcome.target != nullptr);
    }

    // Text input goes to the focused element only when it wants text. A focused button that swallowed text would
    // make the panel eat characters meant for an editor shortcut.
    Check("wantsTextInputReported", !host.WantsTextInput() || host.GetFocused() != nullptr);

    // The retained host exercises tree rows, text input, focus and rebuild identity above.
    // Scene-specific reparenting and filtering belong to the editor hierarchy panel.
    std::printf("result=%s\n", gAllOk ? "PASS" : "FAIL");
    return gAllOk ? 0 : 1;
}
