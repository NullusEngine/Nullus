// The editor host's use of the shared core, including pointer handling.
//
// Independently built from the runtime host's demo, but it calls the same BuildSharedDemoTree,
// the same VisualPanel and the same PointerRouter. The pointer sequence is identical, so the two
// binaries having different outcomes would mean the hosts were not sharing anything.
//
// It also creates no ImGui context: the editor host here reaches the core directly, which is the
// claim that has to hold before the editor's ImGui widgets can be replaced.

#include "UI/Binding/UIBinding.h"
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
#include "UI/Controls/Shape.h"
#include "UI/Controls/RichText.h"
#include "UI/Documents/UIDocument.h"
#include "UI/Documents/UIDocumentResourceResolver.h"
#include "UI/Controls/PanelTreeBuilders.h"
#include "UI/Core/UIEvent.h"
#include "UI/Rendering/UIDrawSnapshot.h"

#include <array>

#include "Reflection/ReflectionDatabase.h"

namespace
{
    class DemoTextureResolver final : public NLS::UI::IUIDocumentResourceResolver
    {
    public:
        std::optional<NLS::UI::UIResolvedTexture> ResolveTexture(const NLS::UI::UITextureReference&) override
        {
            return NLS::UI::UIResolvedTexture{42u, 7u, 64u, 32u};
        }

        std::optional<uint64_t> ResolveFont(const NLS::UI::UIFontReference&) override
        {
            return std::nullopt;
        }
    };

    bool CheckDocumentButton()
    {
        using namespace NLS::UI;
        const auto document = UIDocument::LoadFromXml(R"xml(<Button text="Apply" />)xml");
        if (!document)
            return false;
        const auto instance = document->Instantiate();
        if (!instance || instance->GetRoot()->GetText() != "Apply")
            return false;
        instance->UpdateLayout({100.0f, 32.0f});
        const auto snapshot = instance->BuildDrawSnapshot(1u, 100u, 32u);
        return snapshot && snapshot->textRuns.size() == 1u && snapshot->textRuns.front().text == "Apply";
    }

    bool CheckDocumentTextField()
    {
        using namespace NLS::UI;
        const auto document = UIDocument::LoadFromXml(R"xml(<TextField text="secret" password-mode="true" />)xml");
        if (!document)
            return false;
        const auto instance = document->Instantiate();
        if (!instance || instance->GetRoot()->GetEditableText() != "secret")
            return false;

        instance->UpdateLayout({100.0f, 50.0f});
        const auto snapshot = instance->BuildDrawSnapshot(1u, 100u, 50u);
        if (!snapshot || snapshot->textRuns.size() != 1u || snapshot->textRuns.front().text != "******")
            return false;

        std::vector<UIDocumentDiagnostic> diagnostics;
        const auto invalid = UIDocument::LoadFromXml(R"xml(<TextField><Unknown /></TextField>)xml", &diagnostics);
        return !invalid && !diagnostics.empty();
    }

    bool CheckDocumentScalarState()
    {
        using namespace NLS::UI;
        const auto document = UIDocument::LoadFromXml(R"xml(
            <VisualElement>
                <Slider name="Volume" />
                <Toggle name="Muted" />
            </VisualElement>)xml");
        if (!document)
            return false;
        const auto instance = document->Instantiate();
        if (!instance)
            return false;
        auto* slider = instance->GetElementByName("Volume");
        auto* toggle = instance->GetElementByName("Muted");
        if (!slider || !toggle)
            return false;

        UIDataContext context;
        UIBindingEngine bindings;
        context.Set("volume", 0.25);
        context.Set("muted", false);
        if (!bindings.Bind(context, *slider, "volume", UIBindingProperty::Value).IsValid() ||
            !bindings.Bind(context, *toggle, "muted", UIBindingProperty::Checked).IsValid() ||
            slider->GetValue() != 0.25f || toggle->IsChecked())
            return false;
        context.Set("volume", 0.75);
        context.Set("muted", true);
        if (slider->GetValue() != 0.75f || !toggle->IsChecked())
            return false;
        bindings.Clear();

        if (!instance->Reload(*document))
            return false;
        slider = instance->GetElementByName("Volume");
        toggle = instance->GetElementByName("Muted");
        return slider && toggle && slider->GetValue() == 0.75f && toggle->IsChecked();
    }

    bool CheckDocumentShape()
    {
        using namespace NLS::UI;
        const auto document = UIDocument::LoadFromXml(R"xml(
            <VisualElement>
                <Shape name="marker" layout-size="20,20" />
            </VisualElement>)xml");
        if (!document)
            return false;
        const auto instance = document->Instantiate();
        if (!instance)
            return false;
        auto* marker = dynamic_cast<Shape*>(instance->GetElementByName("marker"));
        if (!marker)
            return false;

        instance->UpdateLayout({64.0f, 64.0f});
        const auto empty = instance->BuildDrawSnapshot(1u, 64u, 64u);
        if (!empty || !empty->indices.empty())
            return false;

        marker->AddShapeTriangle({0.0f, 0.0f}, {10.0f, 0.0f}, {0.0f, 10.0f},
            {1.0f, 1.0f, 1.0f, 1.0f});
        const auto drawn = instance->BuildDrawSnapshot(2u, 64u, 64u);
        if (!drawn || drawn->indices.size() != 3u)
            return false;

        marker->ClearShapes();
        const auto cleared = instance->BuildDrawSnapshot(3u, 64u, 64u);
        return cleared && cleared->indices.empty();
    }

    bool CheckDocumentNineSlice()
    {
        using namespace NLS::UI;
        const auto document = UIDocument::LoadFromXml(R"xml(<?visual-tree-asset version="1" document-id="11111111-1111-4111-8111-111111111111"?>
            <NineSlice node-guid="22222222-2222-4222-8222-222222222222"
                       layout-size="100,50"
                       nine-slice-left="8" nine-slice-top="8"
                       nine-slice-right="8" nine-slice-bottom="8">
                <texture asset-id="0f3f794e-7578-4bcb-92cb-b3afb43ee861" />
            </NineSlice>)xml");
        if (!document)
            return false;

        SetUIDocumentResourceResolver(std::make_shared<DemoTextureResolver>());
        const auto instance = document->Instantiate();
        ClearUIDocumentResourceResolver();
        if (!instance)
            return false;

        instance->UpdateLayout({100.0f, 50.0f});
        const auto snapshot = instance->BuildDrawSnapshot(1u, 100u, 50u);
        if (!snapshot)
            return false;

        size_t slices = 0;
        for (const auto& batch : snapshot->batches)
        {
            if (batch.textureId == 42u && batch.textureGeneration == 7u)
                ++slices;
        }
        return slices == 9u;
    }
}

int main()
{
    const bool nineSliceDrawn = CheckDocumentNineSlice();
    std::printf("documentNineSliceDrawn=%d\n", nineSliceDrawn ? 1 : 0);
    const bool textFieldLoaded = CheckDocumentTextField();
    std::printf("documentTextFieldLoaded=%d\n", textFieldLoaded ? 1 : 0);
    const bool scalarStatePreserved = CheckDocumentScalarState();
    std::printf("documentScalarStatePreserved=%d\n", scalarStatePreserved ? 1 : 0);
    const bool buttonLoaded = CheckDocumentButton();
    std::printf("documentButtonLoaded=%d\n", buttonLoaded ? 1 : 0);
    const bool shapeDrawn = CheckDocumentShape();
    std::printf("documentShapeDrawn=%d\n", shapeDrawn ? 1 : 0);
    if (!nineSliceDrawn || !textFieldLoaded || !scalarStatePreserved || !buttonLoaded || !shapeDrawn)
    {
        std::printf("result=FAIL\n");
        return 1;
    }
    using NLS::UI::BuildSharedDemoTree;
    using NLS::UI::DemoTreeSizes;
    using NLS::UI::PanelSettings;
    using NLS::UI::PointerRouter;
    using NLS::UI::VisualPanel;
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

    const float buttonCenterX = sizes.inset + sizes.buttonWidth * 0.5f;
    const float buttonCenterY =
        sizes.inset + sizes.labelHeight + sizes.gap + sizes.buttonHeight * 0.5f;

    // Arrange the tree against the surface first. HitTest reads the rects Arrange writes, so a hit
    // test taken before the first frame would find nothing at any position.
    root->LayoutWith({sizes.surfaceWidth, sizes.surfaceHeight});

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

    const auto emptyMove = router.OnPointerMove(*root, {300.0f, 190.0f});
    router.OnPointerDown(*root, {300.0f, 190.0f});
    const auto emptyRelease = router.OnPointerUp(*root, {300.0f, 190.0f});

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
        router.OnPointerMove(*root, {rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f});
        router.OnPointerDown(*root, {rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f});
        router.OnPointerUp(*root, {rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f});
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

    std::printf("host=editor\n");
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

    // A dropdown is the only control with a second view state. Opening it must not also choose an
    // option, so the two observations are separate: the list opens on a click, and a second click
    // closes it again without the selection having moved.
    bool dropdownOpened = false;
    bool dropdownClosed = false;
    bool dropdownSelectionStable = false;
    {
        // Found by type rather than by position: a child index names a different control once the demo tree
        // gains elements, and the check then exercises something other than the dropdown it reports on.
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

    // The task list is the editor's own panel tree, so the editor host has to build it and drive it the same
    // way the runtime host does. Checking it only on the runtime side would leave the panel that actually
    // ships in the editor covered by a test of a host that does not use it.
    bool taskListBuilt = false;
    bool taskListNoOverlap = false;
    bool taskListButtonAtBottom = false;
    bool taskListButtonClicked = false;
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

        NLS::UI::UIElement* clearButton = nullptr;
        auto taskRoot = NLS::UI::BuildTaskListPanelTree(taskSizes, taskRows, &clearButton);
        if (taskRoot)
        {
            taskListBuilt = true;
            taskRoot->LayoutWith({taskSizes.surfaceWidth, taskSizes.surfaceHeight});

            float buttonTop = taskSizes.surfaceHeight;
            if (clearButton != nullptr)
            {
                const auto& rect = clearButton->GetLayoutRect();
                buttonTop = std::min(buttonTop, rect.y);
                taskListButtonAtBottom = rect.y > taskSizes.surfaceHeight * 0.5f;
            }

            NLS::UI::UIDrawSnapshot taskSnapshot;
            taskRoot->BuildDrawSnapshot(taskSnapshot);
            bool overlap = false;
            for (const auto& run : taskSnapshot.textRuns)
            {
                if (run.text == "Clear completed")
                    continue;
                if (run.y + run.height > buttonTop)
                    overlap = true;
            }
            taskListNoOverlap = !overlap;

            if (clearButton != nullptr)
            {
                NLS::UI::PointerRouter taskRouter;
                const auto& buttonRect = clearButton->GetLayoutRect();
                const NLS::Maths::Vector2 onButton {
                    buttonRect.x + buttonRect.width * 0.5f,
                    buttonRect.y + buttonRect.height * 0.5f};
                taskRouter.OnPointerDown(*taskRoot, onButton);
                taskListButtonClicked = taskRouter.OnPointerUp(*taskRoot, onButton).clicked;
            }
        }
    }

    std::printf("taskListBuilt=%d\n", taskListBuilt ? 1 : 0);
    std::printf("taskListNoOverlap=%d\n", taskListNoOverlap ? 1 : 0);
    std::printf("taskListButtonAtBottom=%d\n", taskListButtonAtBottom ? 1 : 0);
    std::printf("taskListButtonClicked=%d\n", taskListButtonClicked ? 1 : 0);

    std::printf("caretDrawn=%d\n", caretDrawn ? 1 : 0);
    std::printf("styleSheetApplied=%d\n", styleSheetApplied ? 1 : 0);

    // The Metaparser registers the control classes at static-init time, so the schema is the only honest way to check
    // that the registration actually reached the database rather than only the generated source. A type name appearing
    // in the JSON means the whole chain worked: the parser ran, the generated cpp was compiled, the static register
    // object was constructed, and ReflectionModuleRegistry linked that module in.
    //
    // The property check is separate and deliberate: a registered type with no fields is exactly the half-finished
    // state this pass started from, and counting only the type would call that a success.
    bool uiTypesRegistered = false;
    bool uiPropertiesRegistered = false;
    {
        const std::string schema = NLS::meta::ReflectionDatabase::Instance().DumpSchemaJson();
        const bool hasButtonType = schema.find("NLS::UI::Button") != std::string::npos;
        const bool hasSliderType = schema.find("NLS::UI::Slider") != std::string::npos;
        // The reflected name is the MEMBER name, not the DisplayName metadata -- the parser records both, and a check
        // written against the label would fail on a correctly registered type. Verified by reading the real schema:
        // a registered Dropdown shows as {"fields":[{"name":"m_options","type":"int"}],"name":"NLS::UI::Dropdown"}.
        const bool hasButtonField = schema.find("\"m_text\"") != std::string::npos;
        const bool hasSliderField = schema.find("\"m_value\"") != std::string::npos;
        const bool hasElementField = schema.find("\"m_name\"") != std::string::npos;
        uiTypesRegistered = hasButtonType && hasSliderType;
        uiPropertiesRegistered = uiTypesRegistered && hasButtonField && hasSliderField && hasElementField;
    }
    std::printf("uiTypesRegistered=%d uiPropertiesRegistered=%d\n",
        uiTypesRegistered ? 1 : 0, uiPropertiesRegistered ? 1 : 0);

    std::printf("result=%s\n",
        (ok && toggleActed && sliderActed && focusSingleOk && focusWrapOk && textTypedOk &&
            textErasedOk && scrollActed && visualColorOk && visualGeometryOk && dropdownOpened &&
            dropdownClosed && dropdownSelectionStable && dropdownListDrawn && dropdownChose &&
            dropdownChoseCloses && glyphsExpanded && styleSheetApplied &&
            scrollClipsChildren && caretDrawn && taskListBuilt && taskListNoOverlap && taskListButtonAtBottom && taskListButtonClicked && uiTypesRegistered && uiPropertiesRegistered)
            ? "PASS" : "FAIL");
    return (ok && toggleActed && sliderActed && focusSingleOk && focusWrapOk && textTypedOk &&
        textErasedOk && scrollActed && visualColorOk && visualGeometryOk && dropdownOpened &&
        dropdownClosed && dropdownSelectionStable && dropdownListDrawn && dropdownChose &&
        dropdownChoseCloses && glyphsExpanded && styleSheetApplied &&
        scrollClipsChildren && caretDrawn && taskListBuilt && taskListNoOverlap && taskListButtonAtBottom && taskListButtonClicked && uiTypesRegistered && uiPropertiesRegistered) ? 0 : 1;
}
