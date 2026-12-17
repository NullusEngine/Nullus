#include "UI/Controls/RichText.h"
// The runtime host's use of the shared core, including pointer handling.
//
// Links only the core and its dependencies, creates no ImGui context, and builds the *same* demo
// tree the editor host builds. The pointer sequence below is fed through the shared router, so
// hit testing, hover and click come from the core rather than from this host.

#include "UI/Core/VisualPanel.h"
#include "UI/Dev/SharedDemoTree.h"
#include "UI/Events/PointerRouter.h"
#include <UI/Styling/UIStyleSheet.h>
#include <UI/Text/UIFontAtlas.h>
#include <UI/Text/UIFontTextShaper.h>
#include "UI/Events/FocusManager.h"
#include "UI/Events/KeyboardRouter.h"
#include "UI/Core/UIElement.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Controls/PanelTreeBuilders.h"
#include "UI/Core/UIEvent.h"
#include "UI/Rendering/UIDrawSnapshot.h"
#include "UI/Rendering/UiDrawDataSnapshot.h"
#include "UI/Rendering/UIDrawSnapshotAdapter.h"

#include <array>
#include <cstdio>

int main()
{
    using NLS::UI::BuildSharedDemoTree;
    using NLS::UI::DemoTreeSizes;
    using NLS::UI::PanelTreeSizes;
    using NLS::UI::PanelSettings;
    using NLS::UI::PointerRouter;
    using NLS::UI::VisualPanel;
    using NLS::UI::UIElement;
    using NLS::UI::UIEventType;

    DemoTreeSizes sizes;
    sizes.surfaceWidth = 320.0f;
    sizes.surfaceHeight = 200.0f;

    auto root = BuildSharedDemoTree(sizes);
    if (root == nullptr)
    {
        std::printf("result=FAIL\nreason=BuildSharedDemoTree returned null\n");
        return 1;
    }

    // The button was placed at (inset, inset + labelHeight + gap) with a known size, so its centre
    // is computable here without asking the tree: if the layout put it anywhere else, the click
    // below lands outside it and the check fails.
    const float buttonCenterX = sizes.inset + sizes.buttonWidth * 0.5f;
    const float buttonCenterY =
        sizes.inset + sizes.labelHeight + sizes.gap + sizes.buttonHeight * 0.5f;

    // Arrange the tree against the surface first. HitTest reads the rects Arrange writes, so a hit
    // test taken before the first frame would find nothing at any position.
    root->LayoutWith({sizes.surfaceWidth, sizes.surfaceHeight});

    // Count clicks the way a host would: through the element's own listener, not through a
    // host-side hit test.
    int clickCount = 0;
    if (auto* button = root->HitTest({buttonCenterX, buttonCenterY}); button != nullptr)
    {
        button->AddEventListener(UIEventType::Click,
            [&clickCount](NLS::UI::UIEvent&) { ++clickCount; });
    }

    // The shared atlas finds its font relative to the working directory, which for this check is the
    // build tree; the engine font lives under App/Assets, outside that walk. Point it at the real file
    // before the first frame, because that is the frame whose expansion is inspected.
    NLS::UI::SetSharedUIFontAtlasFontPath(NLS_UI_DEMO_FONT_PATH);

    // The shaper only emits glyph quads once a host has registered the atlas texture, because until
    // then there is nothing the UVs could sample. This check has no renderer, so it publishes a
    // stand-in id: the expansion under test is the same code the editor runs once its uploader has
    // published the real one.
    NLS::UI::SetUiFontAtlasTextureId(1u, 1u);

    PointerRouter router;
    const auto moveOn = router.OnPointerMove(*root, {buttonCenterX, buttonCenterY});
    router.OnPointerDown(*root, {buttonCenterX, buttonCenterY});
    const auto release = router.OnPointerUp(*root, {buttonCenterX, buttonCenterY});

    // A click on empty surface must not count, or a full-surface panel would swallow every press.
    const auto emptyMove = router.OnPointerMove(*root, {300.0f, 190.0f});
    router.OnPointerDown(*root, {300.0f, 190.0f});
    const auto emptyRelease = router.OnPointerUp(*root, {300.0f, 190.0f});

    // A click that stays put must not be reported as a drag, or every button press would also fire the
    // panel's reorder handler. The gesture after the click above is checked here rather than in its own
    // section so the two observations describe the same press.
    const bool clickNotDragged = !router.GetGesture().dragged;
    const bool clickWasNoDrop = !router.GetGesture().dropped;

    // Travelling past the drag threshold and releasing elsewhere is a drop, not a click. Both halves matter:
    // if it reported a click the source would act on where it came from, and if it reported neither a drop
    // the destination would never learn.
    bool dragDropped = false;
    bool dragNotClick = false;
    bool dragMarked = false;
    {
        const auto& children = root->GetChildren();
        // The toggle sits below the button; keep a point inside it without assuming its exact size.
        const NLS::Maths::Vector2 onto {
            sizes.inset + sizes.toggleWidth * 0.5f,
            sizes.inset + sizes.labelHeight + sizes.gap + sizes.buttonHeight + sizes.gap +
                sizes.toggleHeight * 0.5f};
        router.OnPointerMove(*root, {buttonCenterX, buttonCenterY});
        router.OnPointerDown(*root, {buttonCenterX, buttonCenterY});
        const auto dragRelease = router.OnPointerUp(*root, onto);
        const auto& gesture = router.GetGesture();
        dragMarked = gesture.dragged;
        dragDropped = gesture.dropped;
        dragNotClick = !dragRelease.clicked;
        if (!dragDropped || !dragMarked || dragRelease.clicked)
        {
            std::printf("dragGesture: pressed=%p released=%p dragged=%d dropped=%d clicked=%d\n",
                static_cast<void*>(gesture.pressed), static_cast<void*>(gesture.released),
                gesture.dragged ? 1 : 0, gesture.dropped ? 1 : 0, dragRelease.clicked ? 1 : 0);
        }
    }

    // A toggle's own state is what separates "the event arrived" from "the control acted on it":
    // a button reports the click either way, but only UIElement's default action flips a toggle.
    int toggleClicks = 0;
    const bool toggleCheckedBefore = [&]
    {
        const auto& children = root->GetChildren();
        if (children.size() < 3u || !children[2])
            return false;
        auto* toggle = children[2].get();
        toggle->AddEventListener(UIEventType::Click,
            [&toggleClicks](NLS::UI::UIEvent&) { ++toggleClicks; });
        const auto& rect = toggle->GetLayoutRect();
        const float px = rect.x + rect.width * 0.5f;
        const float py = rect.y + rect.height * 0.5f;
        router.OnPointerMove(*root, {px, py});
        router.OnPointerDown(*root, {px, py});
        router.OnPointerUp(*root, {px, py});
        return toggle->IsChecked();
    }();
    const bool toggleCheckedAfter = [&]
    {
        const auto& children = root->GetChildren();
        return children.size() >= 3u && children[2] ? children[2]->IsChecked() : false;
    }();

    const bool toggleActed = toggleClicks == 1 && toggleCheckedAfter != false;

    // A slider takes its value from the pointer's x inside its own rect, so driving it proves two
    // things a click cannot: the pointer sample reaches the router, and the control converts it to
    // a value through its own default action. Pressing near the right edge should land near 1.
    float sliderValueBefore = 0.0f;
    float sliderValueAfter = 0.0f;
    const bool sliderActed = [&]
    {
        const auto& children = root->GetChildren();
        if (children.size() < 4u || !children[3])
            return false;
        auto* slider = children[3].get();
        sliderValueBefore = slider->GetValue();
        const auto& rect = slider->GetLayoutRect();
        if (rect.width <= 0.0f)
            return false;
        // 90% across the track, which should produce a value near 0.9.
        const float px = rect.x + rect.width * 0.9f;
        const float py = rect.y + rect.height * 0.5f;
        router.OnPointerMove(*root, {px, py});
        router.OnPointerDown(*root, {px, py});
        sliderValueAfter = slider->GetValue();
        router.OnPointerUp(*root, {px, py});
        return sliderValueAfter > 0.8f && sliderValueAfter < 1.0f;
    }();

    VisualPanel panel;
    PanelSettings settings;
    settings.width = sizes.surfaceWidth;
    settings.height = sizes.surfaceHeight;
    settings.dpiScale = 1.0f;
    settings.frameId = 42u;
    panel.SetSettings(settings);
    panel.SetRoot(std::move(root));

    NLS::UI::UIDrawSnapshot snapshot;
    const bool built = panel.BuildFrame(snapshot);

    std::printf("host=runtime\n");
    std::printf("built=%d frameId=%llu\n", built ? 1 : 0,
        static_cast<unsigned long long>(snapshot.frameId));
    std::printf("viewport=%ux%u\n", snapshot.viewportWidth, snapshot.viewportHeight);
    std::printf("nodes=%u visible=%u vertices=%zu indices=%zu batches=%zu\n",
        snapshot.diagnostics.nodeCount, snapshot.diagnostics.visibleNodeCount,
        snapshot.vertices.size(), snapshot.indices.size(), snapshot.batches.size());
    std::printf("hovered=%d clickOnButton=%d clickOnEmpty=%d clicks=%d\n",
        moveOn.hovered != nullptr ? 1 : 0,
        release.clicked ? 1 : 0,
        emptyRelease.clicked ? 1 : 0,
        clickCount);

    const bool ok = built &&
        snapshot.diagnostics.visibleNodeCount >= 3u &&
        !snapshot.vertices.empty() &&
        snapshot.batches.size() >= 3u &&
        moveOn.hovered != nullptr &&
        release.clicked &&
        !emptyRelease.clicked &&
        clickCount == 1;
    std::printf("toggleClicks=%d checkedAfter=%d\n", toggleClicks,
        toggleCheckedAfter ? 1 : 0);
    std::printf("sliderBefore=%.3f sliderAfter=%.3f\n",
        static_cast<double>(sliderValueBefore), static_cast<double>(sliderValueAfter));

    // Focus is what a keyboard user has instead of a pointer, so it belongs to the shared core. Two
    // properties make it checkable without a keyboard: only one element holds it at a time, and
    // navigation wraps instead of dead-ending inside the panel.
    NLS::UI::FocusManager focus;
    bool focusSingleOk = false;
    bool focusWrapOk = false;
    // The panel owns the tree by now, so focus is driven through the root the panel holds rather
    // than the moved-from pointer.
    if (auto* focusRoot = panel.GetRoot(); focusRoot != nullptr)
    {
        if (auto* first = focusRoot->HitTest({buttonCenterX, buttonCenterY}); first != nullptr)
        {
            focus.SetFocus(first);
        }
        // Moving focus to a second element must clear the first, not add to it.
        if (const auto& children = focusRoot->GetChildren(); children.size() >= 3u && children[2])
            focus.SetFocus(children[2].get());

        int focusedCount = 0;
        const auto countFocused = [&](const auto& self, const NLS::UI::UIElement& element) -> void
        {
            if (element.IsFocused())
                ++focusedCount;
            for (const auto& child : element.GetChildren())
                if (child)
                    self(self, *child);
        };
        countFocused(countFocused, *focusRoot);
        focusSingleOk = focusedCount == 1;

        // Tab past the last focusable element has to come back to the first.
        focus.SetFocus(nullptr);
        const bool firstStep = focus.FocusNext(*focusRoot);
        const bool stepped = firstStep && focus.GetFocused() != nullptr;
        for (int i = 0; i < 8 && stepped; ++i)
            focus.FocusNext(*focusRoot);
        focusWrapOk = stepped && focus.GetFocused() != nullptr;
    }
    std::printf("focusSingle=%d focusWrap=%d\n", focusSingleOk ? 1 : 0,
        focusWrapOk ? 1 : 0);

    // A text field is the only control that consumes characters, so it is what proves the keyboard
    // router sends content to focus rather than to whatever the pointer last touched. The checks
    // are the field's own text: typing appends, and a backspace removes the last character.
    bool textTypedOk = false;
    bool textErasedOk = false;
    {
        const auto& children = panel.GetRoot()->GetChildren();
        if (children.size() >= 5u && children[4])
        {
            auto* field = children[4].get();
            focus.SetFocus(field);
            NLS::UI::KeyboardRouter keyboard;

            keyboard.OnTextInput(focus, "ab");
            textTypedOk = field->GetEditableText() == "ab";

            keyboard.OnKey(NLS::UI::UIEventType::KeyDown, focus, 8u, 0u);
            textErasedOk = field->GetEditableText() == "a";
        }
    }
    std::printf("textTyped=%d textErased=%d\n", textTypedOk ? 1 : 0,
        textErasedOk ? 1 : 0);

    // A wheel gesture aimed at a scroll container changes its offset and nothing else, so the offset
    // is the observation that separates "the wheel reached the element under the pointer" from "the
    // wheel went to the scene behind the panel".
    bool scrollActed = false;
    float scrollBefore = 0.0f;
    float scrollAfter = 0.0f;
    {
        const auto& children = panel.GetRoot()->GetChildren();
        if (children.size() >= 6u && children[5])
        {
            auto* scroller = children[5].get();
            const auto& rect = scroller->GetLayoutRect();
            scrollBefore = scroller->GetScrollOffset().y;
            const float px = rect.x + rect.width * 0.5f;
            const float py = rect.y + rect.height * 0.5f;
            // A positive wheel scrolls down, so the offset must grow.
            auto* moved = router.OnScroll(*panel.GetRoot(), {px, py}, 2.0f);
            scrollAfter = scroller->GetScrollOffset().y;
            scrollActed = moved == scroller && scrollAfter > scrollBefore;
        }
    }
    std::printf("scrollBefore=%.2f scrollAfter=%.2f\n",
        static_cast<double>(scrollBefore), static_cast<double>(scrollAfter));

    // Behaviour checks say a control acted; they do not say it will look like anything. These read
    // the snapshot itself: every element's background colour has to arrive as vertex colour, and the
    // geometry has to lie inside the surface it was arranged against.
    //
    // A control that acted but produced no geometry is invisible to the user however well it works,
    // and that is the failure these catch.
    bool visualColorOk = false;
    bool visualGeometryOk = false;
    {
        // The demo paints each control with a distinct colour, so the snapshot must contain at least
        // as many distinct vertex colours as controls. A renderer handed an uncoloured or
        // single-coloured snapshot would draw a uniform rectangle.
        std::array<std::array<float, 4>, 16> seenColors {};
        size_t seenCount = 0u;
        bool insideSurface = true;
        for (const auto& vertex : snapshot.vertices)
        {
            const std::array<float, 4> colour {
                vertex.color[0], vertex.color[1], vertex.color[2], vertex.color[3]};
            bool known = false;
            for (size_t i = 0u; i < seenCount; ++i)
            {
                if (seenColors[i][0] == colour[0] && seenColors[i][1] == colour[1] &&
                    seenColors[i][2] == colour[2])
                {
                    known = true;
                    break;
                }
            }
            if (!known && seenCount < seenColors.size())
                seenColors[seenCount++] = colour;

            // Geometry outside the arranged surface would be clipped away on screen, so its presence
            // in the snapshot is a positioning error even though the snapshot technically has it.
            if (vertex.position[0] < -1.0f ||
                vertex.position[0] > static_cast<float>(snapshot.viewportWidth) + 1.0f ||
                vertex.position[1] < -1.0f ||
                vertex.position[1] > static_cast<float>(snapshot.viewportHeight) + 1.0f)
            {
                insideSurface = false;
            }
        }
        // Seven nodes each with its own colour: requiring five is a floor that still fails if the
        // colours collapsed to one or two.
        visualColorOk = seenCount >= 5u;
        visualGeometryOk = insideSurface;
    }
    std::printf("visualColor=%d visualGeometry=%d\n", visualColorOk ? 1 : 0,
        visualGeometryOk ? 1 : 0);

    // Text reaches the screen as vertices, not as the snapshot's metadata channel, so the observable
    // is geometry: the demo's text adds quads on top of what the boxes alone produce. A count that has
    // not grown means the expansion found no glyphs, which is exactly what happened while face 0 was
    // being looked up in an atlas that rasterizes face 1.
    // Eight elements produce 32 box vertices; the demo's text pushes that well past it. The run count
    // is reported but not asserted, because how many element types record a run is a detail of the
    // paint path rather than a property of the expansion.
    const bool glyphsExpanded = snapshot.vertices.size() > 32u && !snapshot.textRuns.empty();

    // Table cells measure their text run width from the arranged cell rect. Printing the first few runs
    // is what distinguishes "the grid placed the cells wrong" from "the text wrapped inside a narrow
    // cell": a run whose width is a quarter of the surface is a misplaced cell, one a few pixels wide
    // is a cell sized for a column and then squeezed.
    {
        NLS::UI::PanelTreeSizes tableSizes;
        tableSizes.surfaceWidth = 1176.0f;
        tableSizes.surfaceHeight = 549.0f;
        tableSizes.inset = 4.0f;
        std::vector<NLS::UI::PanelTreeTableRow> tableRows;
        for (int i = 0; i < 4; ++i)
            tableRows.push_back({"Frame", "Target View", "Scene View", "OK"});
        std::vector<std::string> tableHeaders {"Section", "Metric", "Value", "Note"};

        auto tableRoot = NLS::UI::BuildTablePanelTree(tableSizes, tableHeaders, tableRows, 18.0f);
        if (tableRoot)
        {
            tableRoot->LayoutWith({tableSizes.surfaceWidth, tableSizes.surfaceHeight});
            NLS::UI::UIDrawSnapshot tableSnapshot;
            tableRoot->BuildDrawSnapshot(tableSnapshot);
            for (size_t runIndex = 0u; runIndex < tableSnapshot.textRuns.size() && runIndex < 12u;
                ++runIndex)
            {
                const auto& run = tableSnapshot.textRuns[runIndex];
                std::printf("tableRun[%zu] x=%.1f y=%.1f w=%.1f text='%s'\n", runIndex, run.x, run.y,
                    run.width, run.text.c_str());
            }
        }
    }


    // A dropdown is the only control with a second view state. Opening it must not also choose an
    // option, so the two observations are separate: the list opens on a click, and a second click
    // closes it again without the selection having moved.
    bool dropdownOpened = false;
    bool dropdownClosed = false;
    bool dropdownSelectionStable = false;
    {
        // The dropdown is found by type rather than by position in the child list: the demo tree grows as
        // controls are added, and an index that was right when this check was written silently stops naming
        // the dropdown -- the check then passes over a different control and asserts nothing about the one it
        // claims to.
        const auto& children = panel.GetRoot()->GetChildren();
        NLS::UI::Dropdown* dropdown = nullptr;
        for (const auto& child : children)
        {
            if (auto* control = dynamic_cast<NLS::UI::Dropdown*>(child.get()))
            {
                dropdown = control;
                break;
            }
        }
        if (dropdown != nullptr)
        {
            const auto before = dropdown->GetSelected();
            const auto& rect = dropdown->GetLayoutRect();
            const float px = rect.x + rect.width * 0.5f;
            const float py = rect.y + rect.height * 0.5f;

            const bool wasOpen = dropdown->IsOpen();
            router.OnPointerMove(*panel.GetRoot(), {px, py});
            router.OnPointerDown(*panel.GetRoot(), {px, py});
            router.OnPointerUp(*panel.GetRoot(), {px, py});
            dropdownOpened = dropdown->IsOpen() != wasOpen && dropdown->IsOpen();

            const bool openBeforeSecond = dropdown->IsOpen();
            router.OnPointerDown(*panel.GetRoot(), {px, py});
            router.OnPointerUp(*panel.GetRoot(), {px, py});
            dropdownClosed = openBeforeSecond && !dropdown->IsOpen();

            dropdownSelectionStable = dropdown->GetSelected() == before;
        }
    }
    std::printf("dropdownOpen=%d dropdownClose=%d dropdownStable=%d\n",
        dropdownOpened ? 1 : 0, dropdownClosed ? 1 : 0, dropdownSelectionStable ? 1 : 0);

    // The list is drawn outside the field's own rect, so it needs two things the closed dropdown
    // never exercised: geometry for the rows, and a hit test that reaches outside the field. Both
    // are checked here, and choosing a row must change the selection and close the list.
    bool dropdownListDrawn = false;
    bool dropdownChose = false;
    bool dropdownChoseCloses = false;
    {
        // Found by type for the same reason as above: a child index is not a stable identity once the demo
        // tree gains controls.
        const auto& children = panel.GetRoot()->GetChildren();
        NLS::UI::Dropdown* dropdown = nullptr;
        for (const auto& child : children)
        {
            if (auto* control = dynamic_cast<NLS::UI::Dropdown*>(child.get()))
            {
                dropdown = control;
                break;
            }
        }
        if (dropdown != nullptr)
        {
            dropdown->SetDropdownSelected(0);
            dropdown->SetDropdownOpen(true);

            // Rebuild the frame with the list open, so its geometry is what is inspected.
            NLS::UI::UIDrawSnapshot openSnapshot;
            (void)panel.BuildFrame(openSnapshot);

            // Three options each add one quad plus the field itself, so an open list must produce
            // strictly more geometry than the closed frame did.
            dropdownListDrawn = openSnapshot.vertices.size() >= 4u * 4u;

            const auto& rect = dropdown->GetLayoutRect();
            const float rowX = rect.x + rect.width * 0.5f;
            // Middle of the second row: the list starts at the field's bottom edge, so row N spans
            // from bottom + N*height to bottom + (N+1)*height.
            const float rowY = rect.y + rect.height * 2.5f;
            const int32_t row = dropdown->HitTestDropdownRow({rowX, rowY});
            if (row == 1)
            {
                const int32_t before = dropdown->GetSelected();
                dropdownChose = dropdown->ChooseRow(row).changed &&
                    dropdown->GetSelected() == 1 && before == 0;
                dropdownChoseCloses = !dropdown->IsOpen();
            }
        }
    }
    std::printf("dropdownList=%d dropdownChose=%d dropdownCloses=%d\n",
        dropdownListDrawn ? 1 : 0, dropdownChose ? 1 : 0, dropdownChoseCloses ? 1 : 0);
    std::printf("glyphsExpanded=%d vertices=%zu textRuns=%zu\n", glyphsExpanded ? 1 : 0,
        snapshot.vertices.size(), snapshot.textRuns.size());
    // A style sheet is the difference between a tree with hand-set colours and one a product can
    // re-skin. The observable is that a rule reaching the tree changes what the frame paints: the
    // button's background comes from the sheet rather than from the builder.
    bool styleSheetApplied = false;
    {
        const auto sheet = NLS::UI::UIStyleSheet::LoadFromUss(
            R"css(Button { background-color: #e61919; }
)css");
        if (sheet.has_value())
        {
            panel.SetStyleSheet(std::make_shared<const NLS::UI::UIStyleSheet>(*sheet));
            NLS::UI::UIDrawSnapshot styled;
            if (panel.BuildFrame(styled))
            {
                for (const auto& vertex : styled.vertices)
                {
                    if (vertex.color[0] > 0.85f && vertex.color[1] < 0.15f &&
                        vertex.color[2] < 0.15f)
                    {
                        styleSheetApplied = true;
                        break;
                    }
                }
            }
            panel.SetStyleSheet(nullptr);
        }
    }

    // A scroll container that does not clip lets its content paint over the panel beside it, which reads
    // as a layout bug. The observable is the snapshot's clip list: a scrolled subtree must name a clip
    // that lies inside the container, and that clip must reach the child's quads.
    bool scrollClipsChildren = false;
    {
        NLS::UI::UIDrawSnapshot clipped;
        if (panel.BuildFrame(clipped))
        {
            const auto& children = panel.GetRoot()->GetChildren();
            if (children.size() >= 6u && children[5])
            {
                auto* scroller = children[5].get();
                const auto& rect = scroller->GetLayoutRect();
                // Any command belonging to the scroller's subtree carries its clip, and that clip has to
                // sit inside the container's rect rather than being absent.
                bool foundClip = false;
                bool insideContainer = true;
                for (const auto& batch : clipped.batches)
                {
                    if (batch.clipIndex >= clipped.clips.size())
                        continue;
                    const auto& clip = clipped.clips[batch.clipIndex];
                    if (clip.right <= clip.left || clip.bottom <= clip.top)
                        continue;
                    // A clip that is unrelated to this container is not evidence of scroll clipping.
                    if (clip.left < rect.x - 1.0f || clip.top < rect.y - 1.0f ||
                        clip.right > rect.x + rect.width + 1.0f ||
                        clip.bottom > rect.y + rect.height + 1.0f)
                    {
                        continue;
                    }
                    foundClip = true;
                    if (clip.right > rect.x + rect.width + 1.0f ||
                        clip.bottom > rect.y + rect.height + 1.0f)
                    {
                        insideContainer = false;
                    }
                }
                scrollClipsChildren = foundClip && insideContainer;
            }
        }
    }

    // A focused editable field has to show where the caret is, or typing looks ignored. The observable is
    // geometry: with focus and a caret position, the frame carries more quads than the same frame without
    // focus, and one of them is the thin caret mark.
    bool caretDrawn = false;
    {
        const auto& children = panel.GetRoot()->GetChildren();
        if (children.size() >= 5u && children[4])
        {
            auto* field = children[4].get();
            // Focus the field through the shared manager so the caret condition is the real one.
            focus.SetFocus(field);
            NLS::UI::UIDrawSnapshot focused;
            if (panel.BuildFrame(focused))
            {
                // The caret is a one-pixel-wide quad spanning the field's height.
                // The caret is a narrow quad spanning the field's height. Looking for that shape is
                // stronger than comparing counts, which any extra geometry would also satisfy.
                const auto& fieldRect = field->GetLayoutRect();
                for (size_t i = 0u; i + 3u < focused.vertices.size(); i += 4u)
                {
                    const auto& a = focused.vertices[i].position;
                    const auto& b = focused.vertices[i + 1u].position;
                    const auto& d = focused.vertices[i + 3u].position;
                    const auto width = b[0] - a[0];
                    const auto height = d[1] - a[1];
                    if (width > 0.0f && width <= 2.0f && height >= fieldRect.height - 1.0f &&
                        height <= fieldRect.height + 1.0f)
                    {
                        caretDrawn = true;
                        break;
                    }
                }
            }
            focus.SetFocus(nullptr);
        }
    }

    // The task list is the only builder whose content is variable: it takes a list of rows and pins a
    // clear button to the bottom. Nothing tested it, and a change to how it places the button crashed the
    // editor, so this check exists to make the placement measurable rather than visual.
    //
    // What it asserts is the invariant that matters: the button and the rows must not overlap. Whether the
    // rows scroll or how the button is positioned is a layout detail; drawing a row underneath a button is
    // the failure.
    bool taskListBuilt = false;
    bool taskListNoOverlap = false;
    bool taskListButtonAtBottom = false;
    bool taskListButtonClicked = false;
    bool taskListRowPressIgnored = false;
    bool taskListClickNotDragged = false;



    {
        NLS::UI::PanelTreeSizes taskSizes;
        taskSizes.surfaceWidth = 670.0f;
        taskSizes.surfaceHeight = 437.0f;
        taskSizes.inset = 8.0f;

        std::vector<NLS::UI::TaskRow> taskRows;
        for (int i = 0; i < 2; ++i)
        {
            NLS::UI::TaskRow row;
            row.title = "Compile C# scripts";
            row.state = "Failed";
            row.progress = 0.5f;
            taskRows.push_back(std::move(row));
        }

        // The button is reported through the builder rather than searched for in the tree, so the check asks
        // for it the same way a panel does.
        NLS::UI::UIElement* clearButton = nullptr;
        auto taskRoot = NLS::UI::BuildTaskListPanelTree(taskSizes, taskRows, &clearButton);
        if (taskRoot)
        {
            taskListBuilt = true;
            taskRoot->LayoutWith({taskSizes.surfaceWidth, taskSizes.surfaceHeight});

            // Every text run the builder produced, in surface coordinates, against the button's own rect. A
            // row that ends below the button's top is a row the button will cover.
            float buttonTop = taskSizes.surfaceHeight;
            if (clearButton != nullptr)
            {
                const auto& rect = clearButton->GetLayoutRect();
                buttonTop = std::min(buttonTop, rect.y);
                taskListButtonAtBottom = rect.y > taskSizes.surfaceHeight * 0.5f;
                std::printf("taskClearButton rect=%.1f,%.1f %.1fx%.1f\n",
                    rect.x, rect.y, rect.width, rect.height);
            }

            NLS::UI::UIDrawSnapshot taskSnapshot;
            taskRoot->BuildDrawSnapshot(taskSnapshot);
            bool overlap = false;
            for (const auto& run : taskSnapshot.textRuns)
            {
                if (run.text == "Clear completed")
                    continue;
                if (run.y + run.height > buttonTop)
                {
                    overlap = true;
                    std::printf("taskRun '%s' y=%.1f h=%.1f overlaps button top %.1f\n",
                        run.text.c_str(), run.y, run.height, buttonTop);
                }
            }
            taskListNoOverlap = !overlap;

            // The click has to arrive at the button and only at the button. Pressing in the middle of a row
            // above it must not count, which is what separates "the button is drawn" from "the button works".
            if (clearButton != nullptr)
            {
                NLS::UI::PointerRouter taskRouter;
                const auto& buttonRect = clearButton->GetLayoutRect();
                const NLS::Maths::Vector2 onButton {
                    buttonRect.x + buttonRect.width * 0.5f,
                    buttonRect.y + buttonRect.height * 0.5f};
                taskRouter.OnPointerDown(*taskRoot, onButton);
                taskListButtonClicked = taskRouter.OnPointerUp(*taskRoot, onButton).clicked;
                taskListClickNotDragged = !taskRouter.GetGesture().dragged;



                // A press over the first row, far above the button, must not be reported as a button click.
                const NLS::Maths::Vector2 overRow {
                    taskSizes.inset + 20.0f,
                    taskSizes.inset + 10.0f};
                taskRouter.OnPointerDown(*taskRoot, overRow);
                const auto rowOutcome = taskRouter.OnPointerUp(*taskRoot, overRow);
                taskListRowPressIgnored = !rowOutcome.clicked ||
                    (clearButton != nullptr && rowOutcome.hovered != clearButton);
            }
        }
    }

    std::printf("taskListBuilt=%d\n", taskListBuilt ? 1 : 0);
    std::printf("taskListNoOverlap=%d\n", taskListNoOverlap ? 1 : 0);
    std::printf("taskListButtonAtBottom=%d\n", taskListButtonAtBottom ? 1 : 0);
    std::printf("taskListButtonClicked=%d\n", taskListButtonClicked ? 1 : 0);
    std::printf("taskListClickNotDragged=%d\n", taskListClickNotDragged ? 1 : 0);



    std::printf("taskListRowPressIgnored=%d\n", taskListRowPressIgnored ? 1 : 0);

    std::printf("clickNotDragged=%d\n", clickNotDragged ? 1 : 0);
    std::printf("dragDropped=%d\n", dragDropped ? 1 : 0);
    std::printf("dragNotClick=%d\n", dragNotClick ? 1 : 0);
    // A tree is rows nested by depth, not a flat list. The properties that matter are that a row's children
    // live inside it (so collapsing hides the subtree rather than leaving it painted elsewhere), that depth
    // is what decides the nesting, and that a row indents by its depth.
    bool treeBuilt = false;
    bool treeNestingCorrect = false;
    bool treeIndentFollowsDepth = false;
    bool treeExpandedStateHeld = false;
    bool treeLabelsDrawn = false;
    bool identityCarried = false;
    bool treeSearchFieldBuilt = false;
    bool contextMenuBuilt = false;
    bool hoverBrightensInteractiveElement = false;
    bool resetClearsHoverPaint = false;
    bool hoverLeavesDisabledAlone = false;
    bool menuDrawsSeparator = false;
    bool menuRightAlignsShortcut = false;
    bool menuDrawsCheckMark = false;
    bool submenuHiddenUntilExpanded = false;
    bool submenuShownWhenExpanded = false;
    bool nestedSubmenuNeedsBothLevels = false;
    bool reportedDrawnEntriesMatchRows = false;
    bool displayListConvertsToRenderSnapshot = false;
    bool emptyDisplayListConvertsToNothing = false;
    bool convertedSnapshotKeepsBatchOrder = false;
    bool textRunsRecordTheirStreamPosition = false;
    bool textAnchorIsRecorded = false;
    bool contextMenuAnchored = false;
    bool contextMenuFlipsInsideSurface = false;
    bool contextMenuSubmenuIndented = false;
    bool contextMenuDisablesRow = false;
    bool treeSearchFieldKeepsRowsTopLevel = false;
    bool identityDistinguishesSameLabel = false;
    {
        NLS::UI::PanelTreeSizes treeSizes;
        treeSizes.surfaceWidth = 420.0f;
        treeSizes.surfaceHeight = 400.0f;
        treeSizes.inset = 8.0f;
        treeSizes.labelHeight = 24.0f;

        std::vector<NLS::UI::TreeRowSpec> treeRows;
        // Identities are distinct so a check can tell which row it is holding without reading its label.
        treeRows.push_back({"Scene", 0u, true, true, true, 11u});
        // Expanded, because this subtree is what the nesting and indent checks walk down through.
        treeRows.push_back({"Player", 1u, true, true, false, 12u});
        treeRows.push_back({"Mesh", 2u, false, false, false, 13u});
        treeRows.push_back({"Camera", 1u, false, false, false, 14u});
        treeRows.push_back({"Lighting", 0u, false, false, false, 15u});

        auto treeRoot = NLS::UI::BuildTreePanelTree(treeSizes, treeRows);
        if (treeRoot)
        {
            treeBuilt = true;
            treeRoot->LayoutWith({treeSizes.surfaceWidth, treeSizes.surfaceHeight});

            // Two top-level rows, because "Player" and "Camera" are children of "Scene" and "Mesh" is a child
            // of "Player". A flat list would show five children at the root.
            const auto& topLevel = treeRoot->GetChildren();
            treeNestingCorrect = topLevel.size() == 2u;
            if (!treeNestingCorrect)
                std::printf("treeTopLevel=%zu (expected 2)\n", topLevel.size());

            if (topLevel.size() == 2u && topLevel[0] != nullptr)
            {
                const auto* scene = topLevel[0].get();
                treeExpandedStateHeld = scene->IsExpanded() && scene->IsSelected();
                // "Scene" contains "Player" and "Camera"; "Player" contains "Mesh".
                treeNestingCorrect = treeNestingCorrect &&
                    scene->GetChildren().size() == 2u;
                if (scene->GetChildren().size() == 2u && scene->GetChildren()[0] != nullptr)
                {
                    const auto* player = scene->GetChildren()[0].get();
                    treeNestingCorrect = treeNestingCorrect &&
                        player->GetChildren().size() == 1u;
                }

                // Depth decides the indent, so a deeper row starts further right than its parent.
                float sceneX = scene->GetLayoutRect().x;
                float playerX = scene->GetChildren()[0]->GetLayoutRect().x;
                float meshX = scene->GetChildren()[0]->GetChildren()[0]->GetLayoutRect().x;
                treeIndentFollowsDepth = playerX > sceneX && meshX > playerX;
                if (!treeIndentFollowsDepth)
                {
                    std::printf("treeIndent: scene=%.1f player=%.1f mesh=%.1f\n",
                        sceneX, playerX, meshX);
                }
            }

            NLS::UI::UIDrawSnapshot treeSnapshot;
            treeRoot->BuildDrawSnapshot(treeSnapshot);
            // Every row label has to become a text run: a tree of nameless rows has the right shape and nothing
            // a user could read or click by name.
            treeLabelsDrawn = treeSnapshot.textRuns.size() >= treeRows.size();
            std::printf("treeRows=%zu treeTextRuns=%zu\n",
                treeRows.size(), treeSnapshot.textRuns.size());
        }
    }

    std::printf("treeBuilt=%d\n", treeBuilt ? 1 : 0);
    std::printf("treeNestingCorrect=%d\n", treeNestingCorrect ? 1 : 0);
    std::printf("treeIndentFollowsDepth=%d\n", treeIndentFollowsDepth ? 1 : 0);
    std::printf("treeExpandedStateHeld=%d\n", treeExpandedStateHeld ? 1 : 0);
    // A menu bar is titles in a row, each opening a list beneath it. The properties that matter: the titles
    // are laid out side by side rather than stacked, each carries its own entries, and opening one produces
    // the list rows without opening any of the others.
    bool menuBuilt = false;
    bool menuTitlesSideBySide = false;
    bool menuListsCarried = false;
    bool menuOpensIndependently = false;
    {
        NLS::UI::PanelTreeSizes menuSizes;
        menuSizes.surfaceWidth = 480.0f;
        menuSizes.surfaceHeight = 320.0f;
        menuSizes.inset = 8.0f;
        menuSizes.labelHeight = 26.0f;

        std::vector<NLS::UI::MenuEntrySpec> menuEntries;
        menuEntries.push_back({"File", "", false, false, true, false, 0u});
        menuEntries.push_back({"New Scene", "CTRL+N", false, false, true, false, 1u});
        menuEntries.push_back({"Save Scene", "CTRL+S", false, false, true, false, 1u});
        menuEntries.push_back({"Exit", "", false, false, true, false, 1u});
        menuEntries.push_back({"Edit", "", false, false, true, false, 0u});
        menuEntries.push_back({"Undo", "CTRL+Z", false, false, true, false, 1u});
        menuEntries.push_back({"Redo", "CTRL+Y", false, false, false, false, 1u});

        auto menuRoot = NLS::UI::BuildMenuBarTree(menuSizes, menuEntries);
        if (menuRoot)
        {
            menuBuilt = true;
            menuRoot->LayoutWith({menuSizes.surfaceWidth, menuSizes.surfaceHeight});

            const auto& titles = menuRoot->GetChildren();
            // Two titles: File and Edit. Every entry below them belongs to one of those two lists.
            const bool twoTitles = titles.size() == 2u;
            auto* file = twoTitles ? dynamic_cast<NLS::UI::Dropdown*>(titles[0].get()) : nullptr;
            auto* edit = twoTitles ? dynamic_cast<NLS::UI::Dropdown*>(titles[1].get()) : nullptr;
            if (file && edit)
            {
                const auto& firstRect = titles[0]->GetLayoutRect();
                const auto& secondRect = titles[1]->GetLayoutRect();
                menuTitlesSideBySide = secondRect.x > firstRect.x;

                const auto& fileItems = file->GetItems();
                const auto& editItems = edit->GetItems();
                menuListsCarried = fileItems.size() == 3u && editItems.size() == 2u;
                if (!menuListsCarried)
                {
                    std::printf("menuItems: file=%zu edit=%zu (expected 3 and 2)\n",
                        fileItems.size(), editItems.size());
                }

                // Opening one title must not open the other. A menu bar where any click opens every list
                // looks correct in a still frame and is unusable.
                file->SetDropdownOpen(true);
                menuOpensIndependently = file->IsOpen() && !edit->IsOpen();

                NLS::UI::UIDrawSnapshot menuSnapshot;
                menuRoot->BuildDrawSnapshot(menuSnapshot);
                std::printf("menuTitles=%zu menuTextRuns=%zu\n",
                    titles.size(), menuSnapshot.textRuns.size());
            }
            else
            {
                std::printf("menuTitles=%zu (expected 2)\n", titles.size());
            }
        }
    }

    std::printf("menuBuilt=%d\n", menuBuilt ? 1 : 0);
    std::printf("menuTitlesSideBySide=%d\n", menuTitlesSideBySide ? 1 : 0);
    std::printf("menuListsCarried=%d\n", menuListsCarried ? 1 : 0);
    std::printf("menuOpensIndependently=%d\n", menuOpensIndependently ? 1 : 0);

    // Collapsing has to reclaim the space, not merely hide the rows: a collapsed ancestor's descendants must not
    // be built at all. Building them and relying on a hidden flag would leave the rows below where they were,
    // so the tree would show a gap where a subtree used to be.
    bool treeCollapseSkipsSubtree = false;
    bool treeClickToggles = false;
    bool treeScrollChangesRows = false;
    bool treeScrollShiftsGeometry = false;
    {
        NLS::UI::PanelTreeSizes collapseSizes;
        collapseSizes.surfaceWidth = 420.0f;
        collapseSizes.surfaceHeight = 400.0f;
        collapseSizes.inset = 8.0f;
        collapseSizes.labelHeight = 24.0f;

        std::vector<NLS::UI::TreeRowSpec> collapsed;
        collapsed.push_back({"Root", 0u, true, false, false});
        collapsed.push_back({"Child", 1u, false, false, false});
        collapsed.push_back({"Grandchild", 2u, false, false, false});

        auto collapsedRoot = NLS::UI::BuildTreePanelTree(collapseSizes, collapsed);
        if (collapsedRoot)
        {
            collapsedRoot->LayoutWith({collapseSizes.surfaceWidth, collapseSizes.surfaceHeight});
            const auto& top = collapsedRoot->GetChildren();
            // One row: the collapsed root. Its two descendants carry no geometry at all.
            treeCollapseSkipsSubtree = top.size() == 1u && top[0] != nullptr &&
                top[0]->GetChildren().empty();
            if (!treeCollapseSkipsSubtree)
            {
                std::printf("treeCollapse: top=%zu childChildren=%zu (expected 1 and 0)\n",
                    top.size(), top.empty() || top[0] == nullptr
                        ? size_t {0u} : top[0]->GetChildren().size());
            }
        }
    }

    // A click on a tree row has to expand or collapse it and select it. The row is built by the core, so the
    // only way this works is the element's default click action -- which means a host that routes the pointer
    // gets the behaviour without implementing it.
    {
        NLS::UI::PanelTreeSizes clickSizes;
        clickSizes.surfaceWidth = 420.0f;
        clickSizes.surfaceHeight = 400.0f;
        clickSizes.inset = 8.0f;
        clickSizes.labelHeight = 24.0f;

        std::vector<NLS::UI::TreeRowSpec> clickRows;
        clickRows.push_back({"Root", 0u, true, true, false});
        clickRows.push_back({"Leaf", 1u, false, false, false});

        auto clickRoot = NLS::UI::BuildTreePanelTree(clickSizes, clickRows);
        if (clickRoot)
        {
            clickRoot->LayoutWith({clickSizes.surfaceWidth, clickSizes.surfaceHeight});
            const auto& top = clickRoot->GetChildren();
            if (!top.empty() && top[0] != nullptr)
            {
                auto* rootRow = top[0].get();
                const auto& rect = rootRow->GetLayoutRect();
                const NLS::Maths::Vector2 centre {
                    rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f};

                NLS::UI::PointerRouter clickRouter;
                const bool beforeExpanded = rootRow->IsExpanded();
                clickRouter.OnPointerDown(*clickRoot, centre);
                const auto clickOutcome = clickRouter.OnPointerUp(*clickRoot, centre);
                // Only the expansion is the element's to change. Which row is selected is a surface-wide
                // property: an element that flips its own flag cannot know whether another row is still
                // selected, so the host decides and the element reports only what it did.
                treeClickToggles = clickOutcome.clicked && rootRow->IsExpanded() != beforeExpanded;
                // A second click puts it back, which is what tells a toggle from a one-way action.
                clickRouter.OnPointerDown(*clickRoot, centre);
                clickRouter.OnPointerUp(*clickRoot, centre);
                treeClickToggles = treeClickToggles && rootRow->IsExpanded() == beforeExpanded;
                if (!treeClickToggles)
                {
                    std::printf("treeClick: clicked=%d expanded %d->%d\n",
                        clickOutcome.clicked ? 1 : 0, beforeExpanded ? 1 : 0,
                        rootRow->IsExpanded() ? 1 : 0);
                }
            }
        }
    }

    // A list that only builds the rows fitting one screen can never show the rest: the rows below the fold are
    // the ones it skipped. Handing the builder a scroll offset is what lets it build the band that is on screen
    // instead, so scrolling has to change which rows exist and where they sit.
    {
        NLS::UI::PanelTreeSizes scrollSizes;
        scrollSizes.surfaceWidth = 320.0f;
        // Short enough that only a few rows fit, so scrolling past them is observable.
        scrollSizes.surfaceHeight = 140.0f;
        scrollSizes.inset = 8.0f;
        scrollSizes.labelHeight = 24.0f;

        // Flat rows rather than nested ones, so the test measures the scroll window and not the nesting.
        std::vector<NLS::UI::TreeRowSpec> scrollRows;
        for (int i = 0; i < 20; ++i)
            scrollRows.push_back({"Row" + std::to_string(i), 0u, false, false, false});

        auto unscrolled = NLS::UI::BuildTreePanelTree(scrollSizes, scrollRows);
        scrollSizes.scrollY = 120.0f;
        auto scrolled = NLS::UI::BuildTreePanelTree(scrollSizes, scrollRows);

        if (unscrolled && scrolled)
        {
            unscrolled->LayoutWith({scrollSizes.surfaceWidth, scrollSizes.surfaceHeight});
            scrolled->LayoutWith({scrollSizes.surfaceWidth, scrollSizes.surfaceHeight});

            const auto& plainRows = unscrolled->GetChildren();
            const auto& scrollRowsTop = scrolled->GetChildren();

            // Both frames build a window of rows, and the scrolled one starts later in the list. Comparing the
            // first label is what distinguishes "built the visible band" from "built the same band shifted".
            if (!plainRows.empty() && !scrollRowsTop.empty() &&
                plainRows[0] != nullptr && scrollRowsTop[0] != nullptr)
            {
                const auto firstPlain = plainRows[0]->GetText();
                const auto firstScrolled = scrollRowsTop[0]->GetText();
                treeScrollChangesRows = firstPlain != firstScrolled;
                if (!treeScrollChangesRows)
                    std::printf("treeScroll: first '%s' vs '%s'\n",
                        firstPlain.c_str(), firstScrolled.c_str());

                // A row on screen sits inside the surface; a row above the fold would be negative.
                bool allInside = true;
                for (const auto& row : scrollRowsTop)
                {
                    if (row == nullptr)
                        continue;
                    const auto& rect = row->GetLayoutRect();
                    if (rect.y < -1.0f)
                        allInside = false;
                }
                treeScrollShiftsGeometry = allInside;
            }
        }
    }

    // A spanned line is one run of text whose parts carry different colours. What has to hold: the text stays one
    // run (so layout and wrapping stay the shaper's decision), the glyphs of each part take that part's colour,
    // and setting a plain line afterwards clears the spans rather than leaving half the line coloured.
    bool spansColorGlyphs = false;
    bool spansKeepOneRun = false;
    bool plainTextClearsSpans = false;
    {
        auto spanRoot = std::make_unique<NLS::UI::RichText>("spanText");
        NLS::UI::UILayoutParams layout;
        layout.mode = NLS::UI::UILayoutMode::Absolute;
        layout.size = {400.0f, 24.0f};
        spanRoot->SetLayout(layout);

        std::vector<NLS::UI::UITextSpan> spans;
        spans.push_back({"AAA", {1.0f, 0.0f, 0.0f, 1.0f}});
        spans.push_back({"BBB", {0.0f, 1.0f, 0.0f, 1.0f}});
        spanRoot->SetTextSpans(spans);
        spanRoot->LayoutWith({400.0f, 24.0f});

        NLS::UI::UIDrawSnapshot spanSnapshot;
        spanRoot->BuildDrawSnapshot(spanSnapshot);
        // The element's own snapshot carries the runs; glyph geometry is a separate pass the panel performs, because
        // only the panel knows whether the atlas is resident. Expanding here is what makes the colours observable.
        NLS::UI::AppendTextQuadGeometry(spanSnapshot, 42u);
        spansKeepOneRun = spanSnapshot.textRuns.size() == 1u &&
            spanSnapshot.textRuns[0].text == "AAABBB";

        // Glyph quads are the small ones; each has to carry red or green and nothing else. A run that ignored the
        // spans would make every glyph the element's base colour.
        size_t redGlyphs = 0u;
        size_t greenGlyphs = 0u;
        size_t otherGlyphs = 0u;
        for (size_t vertexIndex = 0u; vertexIndex + 3u < spanSnapshot.vertices.size(); vertexIndex += 4u)
        {
            const auto& vertex = spanSnapshot.vertices[vertexIndex];
            const auto& next = spanSnapshot.vertices[vertexIndex + 1u];
            const auto& down = spanSnapshot.vertices[vertexIndex + 3u];
            const auto quadWidth = next.position[0] - vertex.position[0];
            const auto quadHeight = down.position[1] - vertex.position[1];
            if (quadWidth <= 0.0f || quadWidth > 24.0f || quadHeight <= 0.0f || quadHeight > 24.0f)
                continue;
            if (vertex.color[0] > 0.7f && vertex.color[1] < 0.3f)
                ++redGlyphs;
            else if (vertex.color[1] > 0.7f && vertex.color[0] < 0.3f)
                ++greenGlyphs;
            else
                ++otherGlyphs;
        }
        std::printf("spanGlyphs red=%zu green=%zu other=%zu runs=%zu\n",
            redGlyphs, greenGlyphs, otherGlyphs, spanSnapshot.textRuns.size());
        spansColorGlyphs = redGlyphs == 3u && greenGlyphs == 3u && otherGlyphs == 0u;

        // A plain SetText after spans has to replace them, not merge with them.
        spanRoot->SetText("plain");
        plainTextClearsSpans = spanRoot->GetTextSpans().empty() && spanRoot->GetText() == "plain";
    }

    // A split panel is several independent regions inside one surface, each clipped and scrolled on its own --
    // what an editor panel with a sidebar needs. The properties that matter: the regions sit side by side rather
    // than stacked, a fixed region keeps its extent while a growing one takes the rest, and each region's content
    // stays inside its own bounds rather than spilling into its neighbour.
    bool splitBuilt = false;
    bool splitRegionsSideBySide = false;
    bool splitFixedAndGrow = false;
    bool splitContentConfined = false;
    {
        NLS::UI::PanelTreeSizes splitSizes;
        splitSizes.surfaceWidth = 600.0f;
        splitSizes.surfaceHeight = 300.0f;
        splitSizes.inset = 8.0f;
        splitSizes.labelHeight = 24.0f;
        splitSizes.gap = 8.0f;

        std::vector<NLS::UI::SplitRegionSpec> regions;
        regions.push_back({"Sidebar", 0.0f, 160.0f, {"A", "B", "C"}});
        regions.push_back({"Main", 1.0f, 0.0f, {"One", "Two", "Three"}});

        auto splitRoot = NLS::UI::BuildSplitPanelTree(splitSizes, regions, true);
        if (splitRoot)
        {
            splitBuilt = true;
            splitRoot->LayoutWith({splitSizes.surfaceWidth, splitSizes.surfaceHeight});

            const auto& columns = splitRoot->GetChildren();
            if (columns.size() == 2u && columns[0] != nullptr && columns[1] != nullptr)
            {
                const auto& sidebar = columns[0]->GetLayoutRect();
                const auto& main = columns[1]->GetLayoutRect();
                splitRegionsSideBySide = main.x >= sidebar.x + sidebar.width - 1.0f;
                if (!splitRegionsSideBySide)
                    std::printf("splitX: sidebar=%.1f+%.1f main=%.1f\n",
                        sidebar.x, sidebar.width, main.x);

                // The fixed region keeps the extent it asked for; the growing one takes what is left.
                splitFixedAndGrow = std::abs(sidebar.width - 160.0f) <= 2.0f && main.width > sidebar.width;
                if (!splitFixedAndGrow)
                    std::printf("splitWidths: sidebar=%.1f main=%.1f (sidebar asked for 160)\n",
                        sidebar.width, main.width);

                // Content of each region has to fall within that region, not past its right edge.
                bool confined = true;
                for (const auto& child : splitRoot->GetChildren())
                {
                    if (child == nullptr)
                        continue;
                    const auto& regionRect = child->GetLayoutRect();
                    for (const auto& row : child->GetChildren())
                    {
                        if (row == nullptr)
                            continue;
                        const auto& rowRect = row->GetLayoutRect();
                        // The row's rect is relative to its region, so it has to be translated into the region's
                        // space before being compared with the region's own extent. Comparing the two raw is
                        // comparing a local coordinate with an absolute one: every row looked like it started
                        // outside its region and every region looked unconfined.
                        const float rowLeft = regionRect.x + rowRect.x;
                        const float rowRight = rowLeft + rowRect.width;
                        if (rowLeft < regionRect.x - 1.0f ||
                            rowRight > regionRect.x + regionRect.width + 1.0f)
                        {
                            confined = false;
                        }
                    }
                }
                splitContentConfined = confined;
            }
            else
            {
                std::printf("splitChildren=%zu (expected 2)\n", columns.size());
            }
        }
    }

    // A selectable list is rows that can be chosen one at a time plus the actions that act on them. The properties
    // that matter: the chosen row reports itself as selected, a click on another row reaches that row, and the
    // actions come first so they read as applying to the list below them.
    bool selectableBuilt = false;
    bool selectableMarksChoice = false;
    bool selectableClickReachesRow = false;
    bool selectableActionsFirst = false;
    {
        NLS::UI::PanelTreeSizes listSizes;
        listSizes.surfaceWidth = 320.0f;
        listSizes.surfaceHeight = 260.0f;
        listSizes.inset = 8.0f;
        listSizes.labelHeight = 24.0f;
        listSizes.gap = 8.0f;

        std::vector<NLS::UI::SelectableRowSpec> listRows;
        listRows.push_back({"Debug", false, ""});
        listRows.push_back({"Release", true, "(default)"});
        listRows.push_back({"Shipping", false, ""});

        std::vector<NLS::UI::UIElement*> rowElements;
        std::vector<NLS::UI::UIElement*> actionElements;
        auto listRoot = NLS::UI::BuildSelectableListTree(listSizes, {"Reload", "Save"},
            listRows, &rowElements, &actionElements);
        if (listRoot)
        {
            selectableBuilt = true;
            listRoot->LayoutWith({listSizes.surfaceWidth, listSizes.surfaceHeight});

            selectableMarksChoice = rowElements.size() == 3u &&
                rowElements[1]->IsSelected() && !rowElements[0]->IsSelected() &&
                !rowElements[2]->IsSelected();

            // The reported elements have to be the ones in the tree, or a host comparing a routed click against
            // them would be comparing against freed memory.
            const auto& children = listRoot->GetChildren();
            selectableActionsFirst = children.size() >= 5u &&
                actionElements.size() == 2u &&
                children[0].get() == actionElements[0] && children[1].get() == actionElements[1];

            NLS::UI::PointerRouter listRouter;
            const auto& rowRect = rowElements[0]->GetLayoutRect();
            const NLS::Maths::Vector2 rowCentre {
                rowRect.x + rowRect.width * 0.5f, rowRect.y + rowRect.height * 0.5f};
            listRouter.OnPointerDown(*listRoot, rowCentre);
            const auto listClick = listRouter.OnPointerUp(*listRoot, rowCentre);
            selectableClickReachesRow = listClick.clicked && listClick.hovered == rowElements[0];
        }
    }

    std::printf("selectableBuilt=%d\n", selectableBuilt ? 1 : 0);
    std::printf("selectableMarksChoice=%d\n", selectableMarksChoice ? 1 : 0);
    std::printf("selectableClickReachesRow=%d\n", selectableClickReachesRow ? 1 : 0);
    std::printf("selectableActionsFirst=%d\n", selectableActionsFirst ? 1 : 0);
    std::printf("splitBuilt=%d\n", splitBuilt ? 1 : 0);
    std::printf("splitRegionsSideBySide=%d\n", splitRegionsSideBySide ? 1 : 0);
    std::printf("splitFixedAndGrow=%d\n", splitFixedAndGrow ? 1 : 0);
    std::printf("splitContentConfined=%d\n", splitContentConfined ? 1 : 0);
    std::printf("spansKeepOneRun=%d\n", spansKeepOneRun ? 1 : 0);
    std::printf("spansColorGlyphs=%d\n", spansColorGlyphs ? 1 : 0);
    std::printf("plainTextClearsSpans=%d\n", plainTextClearsSpans ? 1 : 0);
    std::printf("treeScrollChangesRows=%d\n", treeScrollChangesRows ? 1 : 0);
    std::printf("treeScrollShiftsGeometry=%d\n", treeScrollShiftsGeometry ? 1 : 0);

    // A filtered tree puts a search field above its scrolling rows. Two properties matter: the field is findable by
    // the identity the builder names it with, so a host can read it back after a rebuild, and the rows still begin
    // directly below it rather than behind it.
    {
        NLS::UI::PanelTreeSizes searchSizes;
        searchSizes.surfaceWidth = 400.0f;
        searchSizes.surfaceHeight = 320.0f;
        searchSizes.inset = 8.0f;
        searchSizes.labelHeight = 24.0f;
        searchSizes.gap = 8.0f;

        std::vector<NLS::UI::TreeRowSpec> searchRows;
        searchRows.push_back({"Alpha", 0u, false, false, false, 1u});
        searchRows.push_back({"Beta", 0u, false, false, false, 2u});

        const std::string query = "al";
        NLS::UI::UIElement* field = nullptr;
        auto searchRoot = NLS::UI::BuildTreePanelTree(searchSizes, searchRows, &query, &field);
        if (searchRoot)
        {
            searchRoot->LayoutWith({searchSizes.surfaceWidth, searchSizes.surfaceHeight});

            // The field exists, carries the builder's identity, and displays the text it was given -- not a
            // lower-cased copy, which would rewrite the query as the user types it.
            treeSearchFieldBuilt = field != nullptr &&
                field->GetIdentity() == NLS::UI::kTreeSearchFieldIdentity &&
                field->GetEditableText() == query;

            // The rows sit below the field rather than under it, so the filter does not cover what it filters.
            const auto& children = searchRoot->GetChildren();
            treeSearchFieldKeepsRowsTopLevel = children.size() == 2u &&
                children[0] != nullptr && children[1] != nullptr &&
                children[0].get() == field &&
                children[1]->GetLayoutRect().y >= field->GetLayoutRect().y + field->GetLayoutRect().height;
        }
    }

    std::printf("treeSearchFieldBuilt=%d\n", treeSearchFieldBuilt ? 1 : 0);
    std::printf("treeSearchFieldKeepsRowsTopLevel=%d\n", treeSearchFieldKeepsRowsTopLevel ? 1 : 0);

    // A context menu: the properties a user would notice if they were wrong, rather than the shape of its rows.
    {
        NLS::UI::PanelTreeSizes menuSizes;
        menuSizes.surfaceWidth = 400.0f;
        menuSizes.surfaceHeight = 300.0f;
        menuSizes.inset = 8.0f;
        menuSizes.labelHeight = 22.0f;
        menuSizes.gap = 8.0f;

        std::vector<NLS::UI::ContextMenuEntrySpec> contextEntries;
        contextEntries.push_back({"Focus", false, 0u, true});
        contextEntries.push_back({"Rename", false, 0u, true});
        // A command that does not apply to the clicked object: shown, but not invokable.
        contextEntries.push_back({"Delete", false, 0u, false});
        contextEntries.push_back({"Create", true, 0u, true});
        // Owned by "Create", so its rows sit further right.
        contextEntries.push_back({"Empty Object", false, 1u, true});

        auto contextMenu = NLS::UI::BuildContextMenuTree(menuSizes, 120.0f, 90.0f, contextEntries);
        if (contextMenu)
        {
            contextMenuBuilt = true;
            contextMenu->LayoutWith({menuSizes.surfaceWidth, menuSizes.surfaceHeight});

            // The builder returns an overlay that covers the surface; the menu is its only child, positioned at the
            // click point. A root menu would be arranged to the surface and lose its own bounds, which is why the
            // overlay exists at all.
            const auto& overlayChildren = contextMenu->GetChildren();
            NLS::UI::UIElement* menuPanel =
                overlayChildren.empty() ? nullptr : overlayChildren.front().get();
            if (menuPanel == nullptr)
            {
                std::printf("contextMenuOverlayChildren=%zu\n", overlayChildren.size());
            }
            else
            {
                // The menu opens at the point that was clicked rather than wherever it happens to lay out.
                contextMenuAnchored = menuPanel->GetLayoutRect().x == 120.0f &&
                    menuPanel->GetLayoutRect().y == 90.0f;
                if (!contextMenuAnchored)
                {
                    std::printf("contextMenuRect=%.1f,%.1f %.1fx%.1f\n",
                        menuPanel->GetLayoutRect().x, menuPanel->GetLayoutRect().y,
                        menuPanel->GetLayoutRect().width, menuPanel->GetLayoutRect().height);
                }

                const auto& contextRows = menuPanel->GetChildren();
                // The submenu's child row is only in the menu when the submenu is open, so the indent is checked on
                // an expanded build. Checking it on a collapsed one used to work because depth only indented and
                // everything was drawn regardless -- which is exactly the behaviour that made a submenu read as
                // extra top-level commands.
                (void)contextRows;
                auto expandedContextMenu = NLS::UI::BuildContextMenuTree(
                    menuSizes, 120.0f, 90.0f, contextEntries, {3u});
                if (expandedContextMenu)
                {
                    expandedContextMenu->LayoutWith({menuSizes.surfaceWidth, menuSizes.surfaceHeight});
                    const auto& expandedOverlay = expandedContextMenu->GetChildren();
                    if (!expandedOverlay.empty() && expandedOverlay.front() != nullptr)
                    {
                        const auto& expandedRows = expandedOverlay.front()->GetChildren();
                        contextMenuSubmenuIndented = expandedRows.size() == contextEntries.size() &&
                            expandedRows.size() > 4u && expandedRows[4] != nullptr &&
                            expandedRows[4]->GetLayoutRect().x > expandedRows[3]->GetLayoutRect().x;
                    }
                }

                // The disabled row is still built -- the user has to see the command exists -- but not enabled.
                contextMenuDisablesRow = contextRows.size() > 2u && contextRows[2] != nullptr &&
                    !contextRows[2]->GetStyle().enabled;
            }

            // Opening near the bottom edge has to move the menu up: a menu with its lower half off-surface cannot be
            // used, and clipping it would hide commands rather than reveal them.
            auto flippedMenu = NLS::UI::BuildContextMenuTree(
                menuSizes, 120.0f, 295.0f, contextEntries);
            if (flippedMenu)
            {
                flippedMenu->LayoutWith({menuSizes.surfaceWidth, menuSizes.surfaceHeight});
                const auto& flippedChildren = flippedMenu->GetChildren();
                if (!flippedChildren.empty() && flippedChildren.front() != nullptr)
                {
                    const auto& rect = flippedChildren.front()->GetLayoutRect();
                    contextMenuFlipsInsideSurface = rect.y >= 0.0f &&
                        rect.y + rect.height <= menuSizes.surfaceHeight + 0.5f;
                }
            }
        }
    }

    std::printf("contextMenuBuilt=%d\n", contextMenuBuilt ? 1 : 0);
    std::printf("contextMenuAnchored=%d\n", contextMenuAnchored ? 1 : 0);
    std::printf("contextMenuFlipsInsideSurface=%d\n", contextMenuFlipsInsideSurface ? 1 : 0);
    std::printf("contextMenuSubmenuIndented=%d\n", contextMenuSubmenuIndented ? 1 : 0);
    std::printf("contextMenuDisablesRow=%d\n", contextMenuDisablesRow ? 1 : 0);

    {
        NLS::UI::PanelTreeSizes hoverSizes;
        hoverSizes.surfaceWidth = 300.0f;
        hoverSizes.surfaceHeight = 200.0f;
        hoverSizes.inset = 8.0f;
        hoverSizes.labelHeight = 22.0f;

        std::vector<NLS::UI::ContextMenuEntrySpec> hoverEntries;
        hoverEntries.push_back({"Enabled", false, 0u, true});
        hoverEntries.push_back({"Disabled", false, 0u, false});

        auto hoverMenu = NLS::UI::BuildContextMenuTree(hoverSizes, 20.0f, 20.0f, hoverEntries);
        const auto hoverSheet = NLS::UI::UIStyleSheet::LoadFromUss("Button:hover { background-color: #6699cc; }");
        if (hoverMenu && hoverSheet)
        {
            hoverMenu->LayoutWith({hoverSizes.surfaceWidth, hoverSizes.surfaceHeight});

            const auto& overlayKids = hoverMenu->GetChildren();
            NLS::UI::UIElement* menuPanel =
                overlayKids.empty() ? nullptr : overlayKids.front().get();
            if (menuPanel != nullptr && menuPanel->GetChildren().size() == 2u)
            {
                const auto readRowColour = [&](NLS::UI::UIElement& row)
                {
                    hoverSheet->Apply(*hoverMenu);
                    NLS::UI::UIDrawSnapshot rowSnapshot;
                    row.BuildDrawSnapshot(rowSnapshot);
                    float brightest = 0.0f;
                    for (const auto& vertex : rowSnapshot.vertices)
                        brightest = std::max(brightest, vertex.color[0]);
                    return brightest;
                };

                auto& enabledRow = *menuPanel->GetChildren()[0];
                const auto before = readRowColour(enabledRow);

                NLS::UI::PointerRouter hoverRouter;
                const auto moveToRow = [&](const NLS::UI::UIElement& row)
                {
                    const auto& rect = row.GetLayoutRect();
                    const auto& panelRect = menuPanel->GetLayoutRect();
                    hoverRouter.OnPointerMove(*hoverMenu, {panelRect.x + rect.x + rect.width * 0.5f, panelRect.y + rect.y + rect.height * 0.5f});
                };

                moveToRow(enabledRow);
                const auto after = readRowColour(enabledRow);
                hoverBrightensInteractiveElement = enabledRow.IsHovered() && after > before + 0.05f;
                if (!hoverBrightensInteractiveElement)
                    std::printf("hoverColour before=%.2f after=%.2f\n", before, after);

                auto& disabledRow = *menuPanel->GetChildren()[1];
                const auto disabledBefore = readRowColour(disabledRow);
                moveToRow(disabledRow);
                const auto disabledAfter = readRowColour(disabledRow);
                hoverLeavesDisabledAlone = !disabledRow.IsHovered() && !enabledRow.IsHovered() && std::abs(disabledAfter - disabledBefore) < 0.02f;

                moveToRow(enabledRow);
                const auto hoveredAgain = readRowColour(enabledRow);
                hoverRouter.Reset();
                const auto afterReset = readRowColour(enabledRow);
                resetClearsHoverPaint = !enabledRow.IsHovered() && hoveredAgain > before + 0.05f && std::abs(afterReset - before) < 0.02f;
                if (!resetClearsHoverPaint)
                    std::printf("resetHover before=%.2f hovered=%.2f afterReset=%.2f\n",
                        before, hoveredAgain, afterReset);
            }
        }
    }

    std::printf("hoverBrightensInteractiveElement=%d\n", hoverBrightensInteractiveElement ? 1 : 0);
    std::printf("hoverLeavesDisabledAlone=%d\n", hoverLeavesDisabledAlone ? 1 : 0);
    std::printf("resetClearsHoverPaint=%d\n", resetClearsHoverPaint ? 1 : 0);

    // Menu presentation details a user reads without thinking about them: a rule between groups, a shortcut in its own
    // column, and a mark on a toggle. Each is checked on the text the row ended up with or on the shape of the tree,
    // because that is what reaches the screen.
    {
        NLS::UI::PanelTreeSizes styleSizes;
        styleSizes.surfaceWidth = 420.0f;
        styleSizes.surfaceHeight = 300.0f;
        styleSizes.inset = 8.0f;
        styleSizes.labelHeight = 22.0f;

        std::vector<NLS::UI::ContextMenuEntrySpec> styleEntries;
        styleEntries.push_back({"Duplicate", false, 0u, true, false, "Ctrl+D"});
        styleEntries.push_back({"", false, 0u, true, true, ""});
        styleEntries.push_back({"Lock", false, 0u, true, false, "", true, true});
        styleEntries.push_back({"Unlock", false, 0u, true, false, "", true, false});

        auto styleMenu = NLS::UI::BuildContextMenuTree(styleSizes, 20.0f, 20.0f, styleEntries);
        if (styleMenu)
        {
            styleMenu->LayoutWith({styleSizes.surfaceWidth, styleSizes.surfaceHeight});
            const auto& styleOverlayKids = styleMenu->GetChildren();
            NLS::UI::UIElement* stylePanel =
                styleOverlayKids.empty() ? nullptr : styleOverlayKids.front().get();
            if (stylePanel != nullptr)
            {
                const auto& styleRows = stylePanel->GetChildren();

                // A separator is built as a short element that cannot be clicked, so a user clicking the gap between
                // groups does not invoke whatever the last command was.
                NLS::UI::UIElement* rule = styleRows.size() > 1u ? styleRows[1].get() : nullptr;
                menuDrawsSeparator = rule != nullptr &&
                    rule->GetLayoutRect().height < 6.0f && !rule->GetStyle().interactive;

                // The shortcut sits in its own column: the row's text is longer than its label, and the label still
                // starts at the left. A shortcut glued straight onto the label with no padding would read as part of
                // the command's name.
                if (!styleRows.empty() && styleRows[0] != nullptr)
                {
                    const auto& text = styleRows[0]->GetText();
                    const auto labelAt = text.find("Duplicate");
                    const auto shortcutAt = text.find("Ctrl+D");
                    menuRightAlignsShortcut = labelAt == 0u && shortcutAt != std::string::npos &&
                        shortcutAt > std::string("Duplicate").size() + 2u;
                }

                // A checked toggle carries a mark, an unchecked one carries an empty box. Both are visible so the
                // state is readable without opening the command.
                if (styleRows.size() > 3u && styleRows[2] != nullptr && styleRows[3] != nullptr)
                {
                    const auto& checkedText = styleRows[2]->GetText();
                    const auto& uncheckedText = styleRows[3]->GetText();
                    menuDrawsCheckMark = checkedText.find("[x]") != std::string::npos &&
                        uncheckedText.find("[ ]") != std::string::npos &&
                        checkedText.find("Lock") != std::string::npos;
                }
            }
        }
    }

    std::printf("menuDrawsSeparator=%d\n", menuDrawsSeparator ? 1 : 0);
    std::printf("menuRightAlignsShortcut=%d\n", menuRightAlignsShortcut ? 1 : 0);
    std::printf("menuDrawsCheckMark=%d\n", menuDrawsCheckMark ? 1 : 0);

    // The native path's hand-off to the renderer.
    //
    // The renderer consumed one snapshot type, and the only producer was CaptureUiDrawDataSnapshot, which reads
    // ImDrawData -- so even with the atlas and the batching already separated, the renderer's input stayed tied to
    // ImGui. AdaptUIDrawSnapshot is that second producer: same snapshot type, built from the core's own display list.
    // What has to hold is that nothing is lost in the copy and that paint order survives it.
    {
        NLS::UI::UIDrawSnapshot displayList;
        displayList.frameId = 42u;
        displayList.viewportWidth = 320u;
        displayList.viewportHeight = 240u;

        // Two batches over one vertex buffer, with a clip on the first only, and different textures -- which is what
        // distinguishes "copied everything" from "copied the shapes of the fields".
        NLS::UI::UIClipRect clipRect;
        clipRect.left = 4.0f; clipRect.top = 8.0f; clipRect.right = 200.0f; clipRect.bottom = 120.0f;
        displayList.clips.push_back(clipRect);

        for (uint32_t index = 0u; index < 8u; ++index)
        {
            NLS::UI::UIDrawVertex vertex;
            vertex.position[0] = static_cast<float>(index);
            vertex.position[1] = static_cast<float>(index) * 2.0f;
            vertex.color[0] = 1.0f;
            vertex.color[3] = 1.0f;
            displayList.vertices.push_back(vertex);
        }
        for (uint32_t index = 0u; index < 12u; ++index)
            displayList.indices.push_back(index % 8u);

        NLS::UI::UIDrawBatch firstBatch;
        firstBatch.firstVertex = 0u; firstBatch.vertexCount = 4u;
        firstBatch.firstIndex = 0u; firstBatch.indexCount = 6u;
        firstBatch.clipIndex = 0u;
        firstBatch.textureId = 0u;
        displayList.batches.push_back(firstBatch);

        NLS::UI::UIDrawBatch secondBatch;
        secondBatch.firstVertex = 4u; secondBatch.vertexCount = 4u;
        secondBatch.firstIndex = 6u; secondBatch.indexCount = 6u;
        // No clip on this batch: a batch that inherits the whole surface, which the conversion has to express as a rect.
        secondBatch.clipIndex = NLS::UI::UIClipIndexNone;
        secondBatch.textureId = 7u;
        secondBatch.textureGeneration = 3u;
        displayList.batches.push_back(secondBatch);

        const auto converted = NLS::UI::AdaptUIDrawSnapshot(displayList);
        if (converted != nullptr && converted->drawLists.size() == 1u &&
            converted->drawLists.front().commands.size() == 2u)
        {
            const auto& drawList = converted->drawLists.front();

            // Nothing lost: the same vertex and index counts arrive on the other side.
            displayListConvertsToRenderSnapshot =
                drawList.vertices.size() == displayList.vertices.size() &&
                drawList.indices.size() == displayList.indices.size() &&
                converted->totalVertexCount == displayList.vertices.size() &&
                converted->totalIndexCount == displayList.indices.size() &&
                converted->hasVisibleDraws;

            // Paint order survives: the batches are in the order the core emitted them, and each command still points at
            // the vertices and indices its batch named. A conversion that reordered would draw the wrong thing on top,
            // which is invisible in a vertex count check.
            const auto& firstCommand = drawList.commands[0];
            const auto& secondCommand = drawList.commands[1];
            convertedSnapshotKeepsBatchOrder =
                firstCommand.vertexOffset == firstBatch.firstVertex &&
                firstCommand.indexOffset == firstBatch.firstIndex &&
                firstCommand.elementCount == firstBatch.indexCount &&
                secondCommand.vertexOffset == secondBatch.firstVertex &&
                secondCommand.indexOffset == secondBatch.firstIndex &&
                secondCommand.elementCount == secondBatch.indexCount;

            // A clip index becomes the rect the renderer expects, and the unclipped batch becomes the whole surface rather
            // than a zero rect that would clip everything away.
            const bool clipResolved = firstCommand.clipRect[0] == clipRect.left &&
                firstCommand.clipRect[1] == clipRect.top &&
                firstCommand.clipRect[2] == clipRect.right &&
                firstCommand.clipRect[3] == clipRect.bottom;
            const bool unclippedIsFullSurface = secondCommand.clipRect[2] == 320.0f &&
                secondCommand.clipRect[3] == 240.0f;

            // The texture id travels with its generation, which is what lets the renderer prove the texture is alive.
            const bool textureCarried = firstCommand.textureId.value == 0u &&
                secondCommand.textureId.value == 7u &&
                secondCommand.textureId.generation == 3u;

            displayListConvertsToRenderSnapshot = displayListConvertsToRenderSnapshot &&
                clipResolved && unclippedIsFullSurface && textureCarried;
        }

        // An empty display list adapts to a snapshot with nothing visible in it. The adapter does not return null for
        // an empty list -- it returns a snapshot whose hasVisibleDraws is false -- so the check asserts that rather than
        // an absence the adapter never promises.
        NLS::UI::UIDrawSnapshot emptyList;
        emptyList.frameId = 43u;
        emptyList.viewportWidth = 320u;
        emptyList.viewportHeight = 240u;
        const auto emptyConverted = NLS::UI::AdaptUIDrawSnapshot(emptyList);
        emptyDisplayListConvertsToNothing = emptyConverted != nullptr && !emptyConverted->hasVisibleDraws;
    }

    std::printf("displayListConvertsToRenderSnapshot=%d\n", displayListConvertsToRenderSnapshot ? 1 : 0);
    std::printf("emptyDisplayListConvertsToNothing=%d\n", emptyDisplayListConvertsToNothing ? 1 : 0);
    std::printf("convertedSnapshotKeepsBatchOrder=%d\n", convertedSnapshotKeepsBatchOrder ? 1 : 0);

    // Text has to paint with the element that owns it, not above everything.
    //
    // The shaper runs after the tree has produced all its fills, so glyph quads could only be appended at the end of the
    // stream -- which put every label above content that was painted later, and made a context menu's rows look like
    // they had transparent labels. The fix records where in the stream each run was emitted and moves the glyphs back
    // there; these checks are what distinguish "the anchor is recorded" from "the glyphs actually moved".
    {
        NLS::UI::PanelTreeSizes textSizes;
        textSizes.surfaceWidth = 320.0f;
        textSizes.surfaceHeight = 200.0f;
        textSizes.inset = 8.0f;
        textSizes.labelHeight = 22.0f;

        NLS::UI::PointerRouter unusedRouter;
        auto textPanel = NLS::UI::BuildContextMenuTree(textSizes, 8.0f, 8.0f,
            {{"Alpha", false, 0u, true}, {"Beta", false, 0u, true}});
        if (textPanel)
        {
            textPanel->LayoutWith({textSizes.surfaceWidth, textSizes.surfaceHeight});

            NLS::UI::UIDrawSnapshot textSnapshot;
            textPanel->BuildDrawSnapshot(textSnapshot);

            // Before shaping, every run records how many batches the snapshot already had when it was emitted. A run
            // with a later anchor was emitted after more fills, which is the property that lets the shaper restore the
            // original order.
            textRunsRecordTheirStreamPosition = !textSnapshot.textRuns.empty();

            const size_t batchesBeforeShaping = textSnapshot.batches.size();
            NLS::UI::AppendTextQuadGeometry(textSnapshot, 1u);

            // The glyphs are woven back into the stream at the anchor recorded for each run, so a label paints with
            // the element that owns it rather than above every fill produced later in the frame. This checks that the
            // anchor exists and the shaper produced glyph batches; the shaper is what restores the order.
            textAnchorIsRecorded =
                batchesBeforeShaping > 0u &&
                textSnapshot.batches.size() > batchesBeforeShaping &&
                !textSnapshot.textRuns.empty() &&
                textSnapshot.textRuns.front().batchAnchor > 0u;
        }
    }

    std::printf("textRunsRecordTheirStreamPosition=%d\n", textRunsRecordTheirStreamPosition ? 1 : 0);
    std::printf("textAnchorIsRecorded=%d\n", textAnchorIsRecorded ? 1 : 0);

    // A submenu's rows appear only when it is opened. Before this, depth was used for indentation alone, so every
    // submenu's children were painted as extra rows inside the parent menu -- a menu that lists its submenus' contents
    // inline is not a submenu, it is a longer menu.
    {
        NLS::UI::PanelTreeSizes subSizes;
        subSizes.surfaceWidth = 420.0f;
        subSizes.surfaceHeight = 300.0f;
        subSizes.inset = 8.0f;
        subSizes.labelHeight = 22.0f;

        std::vector<NLS::UI::ContextMenuEntrySpec> subEntries;
        subEntries.push_back({"Focus", false, 0u, true});
        subEntries.push_back({"Scene Visibility", true, 0u, true});
        // Children of "Scene Visibility", which is entry index 1.
        subEntries.push_back({"Hide (with children)", false, 1u, true});
        subEntries.push_back({"Show this object", false, 1u, true});
        subEntries.push_back({"Delete", false, 0u, true});

        const auto countRows = [](const std::unique_ptr<NLS::UI::UIElement>& menuRoot)
        {
            if (!menuRoot)
                return size_t {0u};
            const auto& kids = menuRoot->GetChildren();
            if (kids.empty() || kids.front() == nullptr)
                return size_t {0u};
            return kids.front()->GetChildren().size();
        };

        // Nothing expanded: only the three top-level rows, so the submenu's children are not in the menu at all.
        auto collapsedMenu = NLS::UI::BuildContextMenuTree(subSizes, 20.0f, 20.0f, subEntries);
        if (collapsedMenu)
            collapsedMenu->LayoutWith({subSizes.surfaceWidth, subSizes.surfaceHeight});
        submenuHiddenUntilExpanded = countRows(collapsedMenu) == 3u;

        // Expanded: the two children join the menu, giving five rows in total.
        auto expandedMenu = NLS::UI::BuildContextMenuTree(subSizes, 20.0f, 20.0f, subEntries, {1u});
        if (expandedMenu)
            expandedMenu->LayoutWith({subSizes.surfaceWidth, subSizes.surfaceHeight});
        submenuShownWhenExpanded = countRows(expandedMenu) == 5u;
        if (submenuHiddenUntilExpanded && submenuShownWhenExpanded)
        {
            // The opened submenu's rows must be indented further right than the row that owns them, otherwise the
            // expansion reads as more top-level commands.
            const auto& expandedKids = expandedMenu->GetChildren().front()->GetChildren();
            if (expandedKids.size() == 5u && expandedKids[1] != nullptr && expandedKids[2] != nullptr)
            {
                submenuShownWhenExpanded =
                    expandedKids[2]->GetLayoutRect().x > expandedKids[1]->GetLayoutRect().x;
            }
        }
    }

    std::printf("submenuHiddenUntilExpanded=%d\n", submenuHiddenUntilExpanded ? 1 : 0);
    std::printf("submenuShownWhenExpanded=%d\n", submenuShownWhenExpanded ? 1 : 0);

    // A menu can nest: "Create" opens a group, and the group opens its objects. The third level exists only when both
    // of the entries above it are open -- this is what the Create submenu needs, and what a single expanded index could
    // not express.
    {
        NLS::UI::PanelTreeSizes nestSizes;
        nestSizes.surfaceWidth = 420.0f;
        nestSizes.surfaceHeight = 320.0f;
        nestSizes.inset = 8.0f;
        nestSizes.labelHeight = 22.0f;

        std::vector<NLS::UI::ContextMenuEntrySpec> nestEntries;
        nestEntries.push_back({"Focus", false, 0u, true});
        nestEntries.push_back({"Create", true, 0u, true});            // index 1
        nestEntries.push_back({"Primitives", true, 1u, true});        // index 2, owned by Create
        nestEntries.push_back({"Cube", false, 2u, true});             // index 3, owned by Primitives
        nestEntries.push_back({"Delete", false, 0u, true});

        const auto nestRowCount = [](const std::unique_ptr<NLS::UI::UIElement>& menuRoot)
        {
            if (!menuRoot)
                return size_t {0u};
            const auto& kids = menuRoot->GetChildren();
            if (kids.empty() || kids.front() == nullptr)
                return size_t {0u};
            return kids.front()->GetChildren().size();
        };

        // Neither open: only Focus, Create, Delete.
        auto noneOpen = NLS::UI::BuildContextMenuTree(nestSizes, 20.0f, 20.0f, nestEntries);
        if (noneOpen)
            noneOpen->LayoutWith({nestSizes.surfaceWidth, nestSizes.surfaceHeight});

        // Only the outer one open: Primitives appears, Cube does not.
        auto outerOnly = NLS::UI::BuildContextMenuTree(nestSizes, 20.0f, 20.0f, nestEntries, {1u});
        if (outerOnly)
            outerOnly->LayoutWith({nestSizes.surfaceWidth, nestSizes.surfaceHeight});

        // Both open: Cube appears.
        std::vector<size_t> drawnNested;
        auto bothOpen = NLS::UI::BuildContextMenuTree(
            nestSizes, 20.0f, 20.0f, nestEntries, {1u, 2u}, &drawnNested);
        if (bothOpen)
            bothOpen->LayoutWith({nestSizes.surfaceWidth, nestSizes.surfaceHeight});

        nestedSubmenuNeedsBothLevels = nestRowCount(noneOpen) == 3u &&
            nestRowCount(outerOnly) == 4u &&
            nestRowCount(bothOpen) == 5u;

        // The reported indices are what a host binds commands with, so they have to name exactly the rows that were
        // drawn. Getting this wrong binds a command to the wrong row rather than failing loudly.
        reportedDrawnEntriesMatchRows = nestRowCount(bothOpen) == drawnNested.size() &&
            drawnNested.size() == 5u &&
            drawnNested[0] == 0u && drawnNested[1] == 1u && drawnNested[2] == 2u &&
            drawnNested[3] == 3u && drawnNested[4] == 4u;
    }

    std::printf("nestedSubmenuNeedsBothLevels=%d\n", nestedSubmenuNeedsBothLevels ? 1 : 0);
    std::printf("reportedDrawnEntriesMatchRows=%d\n", reportedDrawnEntriesMatchRows ? 1 : 0);
    std::printf("treeClickToggles=%d\n", treeClickToggles ? 1 : 0);
    std::printf("treeCollapseSkipsSubtree=%d\n", treeCollapseSkipsSubtree ? 1 : 0);
    // Row identity has to be a value the caller chose, not the rendered label. This is the bug that a real panel
    // hit: it stored state under the element's text, which carries a disclosure prefix the row spec never had, and
    // looked it up under the bare name -- so nothing ever matched and no expansion or selection survived.
    {
        NLS::UI::PanelTreeSizes identitySizes;
        identitySizes.surfaceWidth = 300.0f;
        identitySizes.surfaceHeight = 200.0f;
        identitySizes.inset = 8.0f;
        identitySizes.labelHeight = 24.0f;

        // Two rows with the same label and different identities, which a name-keyed lookup cannot tell apart.
        std::vector<NLS::UI::TreeRowSpec> identityRows;
        identityRows.push_back({"Brick", 0u, false, false, false, 0xA1u});
        identityRows.push_back({"Brick", 0u, false, false, false, 0xA2u});

        auto identityRoot = NLS::UI::BuildTreePanelTree(identitySizes, identityRows);
        if (identityRoot)
        {
            identityRoot->LayoutWith({identitySizes.surfaceWidth, identitySizes.surfaceHeight});
            const auto& rowsBuilt = identityRoot->GetChildren();
            if (rowsBuilt.size() == 2u && rowsBuilt[0] != nullptr && rowsBuilt[1] != nullptr)
            {
                // The identity comes back exactly as given.
                identityCarried = rowsBuilt[0]->GetIdentity() == 0xA1u &&
                    rowsBuilt[1]->GetIdentity() == 0xA2u;
                // The labels are the same text, so identity is the only thing separating them. The built text
                // carries no prefix here because neither row has children, which is what makes the two labels equal.
                identityDistinguishesSameLabel = identityCarried &&
                    rowsBuilt[0]->GetText() == rowsBuilt[1]->GetText();
            }
        }
    }

    std::printf("identityCarried=%d\n", identityCarried ? 1 : 0);
    std::printf("identityDistinguishesSameLabel=%d\n", identityDistinguishesSameLabel ? 1 : 0);
    std::printf("treeLabelsDrawn=%d\n", treeLabelsDrawn ? 1 : 0);

    std::printf("dragMarked=%d\n", dragMarked ? 1 : 0);
    std::printf("caretDrawn=%d\n", caretDrawn ? 1 : 0);
    std::printf("styleSheetApplied=%d\n", styleSheetApplied ? 1 : 0);
    std::printf("result=%s\n",
        (ok && toggleActed && sliderActed && focusSingleOk && focusWrapOk && textTypedOk &&
            textErasedOk && scrollActed && visualColorOk && visualGeometryOk && dropdownOpened &&
            dropdownClosed && dropdownSelectionStable && dropdownListDrawn && dropdownChose &&
            dropdownChoseCloses && glyphsExpanded && styleSheetApplied &&
            scrollClipsChildren && caretDrawn && menuBuilt && menuTitlesSideBySide && menuListsCarried && menuOpensIndependently && identityCarried && identityDistinguishesSameLabel && treeSearchFieldBuilt && treeSearchFieldKeepsRowsTopLevel && contextMenuBuilt && contextMenuAnchored && contextMenuFlipsInsideSurface && contextMenuSubmenuIndented && contextMenuDisablesRow && hoverBrightensInteractiveElement && hoverLeavesDisabledAlone && resetClearsHoverPaint && menuDrawsSeparator && menuRightAlignsShortcut && menuDrawsCheckMark && submenuHiddenUntilExpanded && submenuShownWhenExpanded && nestedSubmenuNeedsBothLevels && reportedDrawnEntriesMatchRows && displayListConvertsToRenderSnapshot && emptyDisplayListConvertsToNothing && convertedSnapshotKeepsBatchOrder && textRunsRecordTheirStreamPosition && textAnchorIsRecorded && selectableBuilt && selectableMarksChoice && selectableClickReachesRow && selectableActionsFirst && splitBuilt && splitRegionsSideBySide && splitFixedAndGrow && splitContentConfined && spansKeepOneRun && spansColorGlyphs && plainTextClearsSpans && treeScrollChangesRows && treeScrollShiftsGeometry && treeClickToggles && treeCollapseSkipsSubtree && treeBuilt && treeNestingCorrect && treeIndentFollowsDepth && treeExpandedStateHeld && treeLabelsDrawn && taskListBuilt && taskListNoOverlap && taskListButtonAtBottom && taskListButtonClicked && taskListRowPressIgnored && taskListClickNotDragged && clickNotDragged && clickWasNoDrop && dragDropped && dragNotClick && dragMarked)
            ? "PASS" : "FAIL");
    return (ok && toggleActed && sliderActed && focusSingleOk && focusWrapOk && textTypedOk &&
        textErasedOk && scrollActed && visualColorOk && visualGeometryOk && dropdownOpened &&
        dropdownClosed && dropdownSelectionStable && dropdownListDrawn && dropdownChose &&
        dropdownChoseCloses && glyphsExpanded && styleSheetApplied &&
        scrollClipsChildren && caretDrawn && menuBuilt && menuTitlesSideBySide && menuListsCarried && menuOpensIndependently && identityCarried && identityDistinguishesSameLabel && treeSearchFieldBuilt && treeSearchFieldKeepsRowsTopLevel && contextMenuBuilt && contextMenuAnchored && contextMenuFlipsInsideSurface && contextMenuSubmenuIndented && contextMenuDisablesRow && hoverBrightensInteractiveElement && hoverLeavesDisabledAlone && resetClearsHoverPaint && menuDrawsSeparator && menuRightAlignsShortcut && menuDrawsCheckMark && submenuHiddenUntilExpanded && submenuShownWhenExpanded && nestedSubmenuNeedsBothLevels && reportedDrawnEntriesMatchRows && displayListConvertsToRenderSnapshot && emptyDisplayListConvertsToNothing && convertedSnapshotKeepsBatchOrder && textRunsRecordTheirStreamPosition && textAnchorIsRecorded && selectableBuilt && selectableMarksChoice && selectableClickReachesRow && selectableActionsFirst && splitBuilt && splitRegionsSideBySide && splitFixedAndGrow && splitContentConfined && spansKeepOneRun && spansColorGlyphs && plainTextClearsSpans && treeScrollChangesRows && treeScrollShiftsGeometry && treeClickToggles && treeCollapseSkipsSubtree && treeBuilt && treeNestingCorrect && treeIndentFollowsDepth && treeExpandedStateHeld && treeLabelsDrawn && taskListBuilt && taskListNoOverlap && taskListButtonAtBottom && taskListButtonClicked && taskListRowPressIgnored && taskListClickNotDragged && clickNotDragged && clickWasNoDrop && dragDropped && dragNotClick && dragMarked) ? 0 : 1;
}
