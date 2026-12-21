#include "UI/Dev/SharedDemoTree.h"
#include "UI/Core/UIElement.h"
#include "UI/Documents/UIElementFactory.h"
#include "UI/Controls/Dropdown.h"
#include "UI/Controls/ScrollView.h"

namespace NLS::UI
{
    namespace
    {
        using NLS::Maths::Color;
        using NLS::UI::UIElement;
        using NLS::UI::UIElementType;
        using NLS::UI::UILayoutParams;
        using NLS::UI::UILayoutMode;
        using NLS::UI::UIStyle;
        using NLS::UI::UIStackDirection;
        using NLS::Maths::Vector2;

        // Every element in the demo gets an explicit background so that a frame which mis-samples
        // its texel, or clips the wrong way, is visibly wrong. A transparent demo would pass a
        // screenshot check while proving nothing.
        std::unique_ptr<UIElement> MakeElement(
            const UIElementType type,
            const std::string& name,
            const NLS::Maths::Vector2 size,
            const NLS::Maths::Vector2 offset,
            const NLS::Maths::Color background)
        {
            // Through the factory, so a demo asking for a Button gets a Button. Building it by tag produced an element
            // that carried the tag and none of the control's behaviour, which is exactly what the demo was meant to
            // exercise -- a demo of a button that cannot be pressed proves nothing about buttons.
            auto element = CreateElement(type, name);
            UILayoutParams layout;
            // Absolute placement: the demo is a fixed arrangement, and an absolute child keeps the
            // two nodes at the positions this file chose instead of letting the stack pass decide
            // them. The surface root stays absolute as well so its own rect is the whole surface.
            layout.mode = UILayoutMode::Absolute;
            layout.size = size;
            layout.offsetMin = offset;
            layout.anchorMin = {0.0f, 0.0f};
            layout.anchorMax = {0.0f, 0.0f};
            element->SetLayout(layout);
            // Keep the interactive flag the constructor derived from the element type: SetStyle
            // replaces the whole style, so assigning a fresh one would clear it and the element
            // would no longer be hit-testable.
            UIStyle style = element->GetStyle();
            style.backgroundColor = background;
            element->SetStyle(style);
            return element;
        }
    }

    // ---- Demo tree ----

    std::unique_ptr<UIElement> BuildSharedDemoTree(const DemoTreeSizes& sizes)
    {
        // The surface root is fully opaque so the frame has a defined background: a host that
        // renders this tree sees the same surface the other host sees.
        auto root = MakeElement(UIElementType::Panel, "demoSurface",
            {sizes.surfaceWidth, sizes.surfaceHeight}, {0.0f, 0.0f},
            {0.12f, 0.13f, 0.16f, 1.0f});
        if (root == nullptr)
            return nullptr;

        const float contentWidth = sizes.surfaceWidth - sizes.inset * 2.0f;

        // A label: a distinct colour so it is unmistakably the text band of the demo.
        auto label = MakeElement(UIElementType::Text, "demoLabel",
            {contentWidth, sizes.labelHeight}, {sizes.inset, sizes.inset},
            {0.20f, 0.55f, 0.85f, 1.0f});
        if (label == nullptr)
            return nullptr;
        label->SetText("Shared Core demo");

        // The button, offset below the label by the gap.
        auto button = MakeElement(UIElementType::Button, "demoButton",
            {sizes.buttonWidth, sizes.buttonHeight},
            {sizes.inset, sizes.inset + sizes.labelHeight + sizes.gap},
            {0.85f, 0.45f, 0.20f, 1.0f});
        if (button == nullptr)
            return nullptr;
        button->SetInteractive(true);
        button->SetText("Button");

        // A toggle is included because it is the only control whose own state changes as a
        // result of a click. A button reports the click either way, so it cannot distinguish
        // "the event arrived" from "the control acted"; the toggle can.
        auto toggle = MakeElement(UIElementType::Toggle, "demoToggle",
            {sizes.toggleWidth, sizes.toggleHeight},
            {sizes.inset, sizes.inset + sizes.labelHeight + sizes.gap * 2.0f + sizes.buttonHeight},
            {0.30f, 0.75f, 0.45f, 1.0f});
        if (toggle == nullptr)
            return nullptr;
        toggle->SetText("Toggle");

        // A slider responds to pointer position rather than to a click, so it is the control that
        // proves the router forwards the pointer sample itself. A click-only control would still
        // pass if the router delivered nothing but a click.
        auto slider = MakeElement(UIElementType::Slider, "demoSlider",
            {sizes.sliderWidth, sizes.sliderHeight},
            {sizes.inset, sizes.inset + sizes.labelHeight + sizes.gap * 3.0f +
                sizes.buttonHeight + sizes.toggleHeight},
            {0.55f, 0.45f, 0.85f, 1.0f});
        if (slider == nullptr)
            return nullptr;
        slider->SetText("Slider");

        // A text field is the only control that consumes text, so it is what proves the keyboard
        // router sends content to focus rather than to whatever the pointer last touched.
        auto field = MakeElement(UIElementType::TextField, "demoTextField",
            {sizes.fieldWidth, sizes.fieldHeight},
            // The third column: the first column runs to the button width, the second holds the
            // scroller, so the field takes what is left rather than another row below them.
            {sizes.inset + sizes.buttonWidth + sizes.gap,
                sizes.inset + sizes.scrollHeight + sizes.gap},
            {0.20f, 0.22f, 0.28f, 1.0f});
        if (field == nullptr)
            return nullptr;

        // A scroll container proves the wheel reaches the element under the pointer: its offset is
        // the only observable that a wheel gesture can change, and it changes nothing else.
        auto scroller = MakeElement(UIElementType::ScrollView, "demoScroll",
            {sizes.scrollWidth, sizes.scrollHeight},
            // Beside the control column, inside the surface: a scroller placed past the right edge
            // is clipped on screen even though it still hit tests inside its own rect.
            // Beside the control column, inside the surface: a scroller placed past the right edge
            // is clipped on screen even though it still hit tests inside its own rect.
            {sizes.inset + sizes.buttonWidth + sizes.gap, sizes.inset},
            {0.16f, 0.16f, 0.20f, 1.0f});
        auto* scrollView = dynamic_cast<ScrollView*>(scroller.get());
        if (!scrollView)
            return nullptr;
        ScrollViewOptions options;
        options.region.size = scroller->GetLayout().size;
        options.region.offset = scroller->GetLayout().offsetMin;
        options.region.backgroundColor = scroller->GetStyle().backgroundColor;
        options.region.border = false;
        options.region.padding = {};
        scrollView->Synchronize(options);
        scrollView->SetContentExtent({sizes.scrollWidth, sizes.scrollHeight * 2.0f});

        root->AddChild(std::move(label));
        root->AddChild(std::move(button));
        root->AddChild(std::move(toggle));
        root->AddChild(std::move(slider));
        root->AddChild(std::move(field));
        // A dropdown is the only control with a second view state: it can be closed or open. Its
        // expansion is what the router's click has to toggle without also choosing an option, and
        // that distinction is what the check below asserts.
        auto dropdown = MakeElement(UIElementType::Dropdown, "demoDropdown",
            {sizes.dropdownWidth, sizes.dropdownHeight},
            {sizes.inset, sizes.inset + sizes.labelHeight},
            {0.35f, 0.30f, 0.45f, 1.0f});
        if (dropdown == nullptr)
            return nullptr;

        // The options are the control's own now, so the demo asks the instance the factory built rather than calling
        // SetDropdownItems on a base element that would have carried the state in a payload the control never read.
        if (auto* dropdownControl = dynamic_cast<Dropdown*>(dropdown.get()))
        {
            dropdownControl->SetDropdownItems({ "Low", "Medium", "High" });
            dropdownControl->SetDropdownSelected(0);
        }

        root->AddChild(std::move(scroller));

        // A small tree, below the scroller. It is the demo's only nesting control, so a frame in which the rows
        // are stacked instead of indented, or carry no labels, is visibly wrong -- which is the property a demo
        // exists to have. The overlay in the editor renders this tree every frame the demo is enabled.
        {
            const float treeTop = sizes.inset + sizes.scrollHeight + sizes.gap * 2.0f;
            const float treeRowHeight = 22.0f;
            const std::array<const char*, 3> treeLabels {"Scene", "Player", "Camera"};
            float treeRowY = treeTop;
            for (size_t rowIndex = 0u; rowIndex < treeLabels.size(); ++rowIndex)
            {
                // The first row is the parent and the other two are its children, which is the simplest shape
                // that shows indentation at all.
                //
                // A child's offset is relative to its parent's content box, not to the surface: the child rows
                // start at the parent's own top and step down by one row, rather than carrying the surface y
                // they would have had if they were top-level.
                const float ownY = rowIndex == 0u ? treeRowY : (treeRowY - treeTop);
                const float ownX = rowIndex == 0u ? 0.0f : 16.0f;
                auto treeRow = MakeElement(UIElementType::TreeNode,
                    "demoTreeRow" + std::to_string(rowIndex),
                    {sizes.scrollWidth, treeRowHeight},
                    {sizes.inset + ownX, ownY},
                    {0.0f, 0.0f, 0.0f, 0.0f});
                if (treeRow == nullptr)
                    return nullptr;
                treeRow->SetText(treeLabels[rowIndex]);
                treeRow->SetExpanded(rowIndex == 0u);
                treeRow->SetSelected(rowIndex == 0u);
                {
                    UIStyle style = treeRow->GetStyle();
                    style.color = rowIndex == 0u
                        ? NLS::Maths::Color {0.86f, 0.90f, 1.0f, 1.0f}
                        : NLS::Maths::Color {0.76f, 0.78f, 0.82f, 1.0f};
                    treeRow->SetStyle(style);
                }
                if (rowIndex == 0u)
                    root->AddChild(std::move(treeRow));
                else
                    root->GetChildren().back()->AddChild(std::move(treeRow));
                treeRowY += treeRowHeight;
            }
        }

        root->AddChild(std::move(dropdown));
        return root;
    }
}
