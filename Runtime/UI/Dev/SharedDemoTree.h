#pragma once

#include "UI/UIDef.h"

#include <memory>

namespace NLS::UI
{
    class UIElement;
}

namespace NLS::UI
{
    // Builds the same small demo tree for both hosts.
    //
    // The point of this file is that there is exactly one of it. The editor demo and the runtime
    // demo both call it, so the button and the label they show are the same nodes built by the
    // same code, and the layouts they produce are the same layout. A second copy per host would
    // let the two drift, and the first thing to drift would be the geometry the checks assert on.
    //
    // This is demo code and stays demo code. The panel builders that production panels use live in
    // Core/Controls/PanelTreeBuilders.h; they were in this file only because the demo needed them
    // first, which is not a reason for a production panel to depend on a demo.
    struct DemoTreeSizes
    {
        float surfaceWidth = 320.0f;
        float surfaceHeight = 200.0f;
        float inset = 16.0f;
        float labelHeight = 28.0f;
        float buttonWidth = 140.0f;
        float buttonHeight = 40.0f;
        float toggleWidth = 120.0f;
        float toggleHeight = 32.0f;
        float sliderWidth = 200.0f;
        float sliderHeight = 28.0f;
        float fieldWidth = 136.0f;
        float fieldHeight = 28.0f;
        float scrollWidth = 136.0f;
        float scrollHeight = 40.0f;
        float dropdownWidth = 136.0f;
        float dropdownHeight = 28.0f;
        float gap = 12.0f;
    };

    // One label above one button, both coloured so a wrong white texel or a wrong clip shows up
    // as a blank or tinted surface rather than as a subtle difference.
    //
    // Returns null only if the element could not be constructed, so a host that gets null has a
    // real failure to report instead of a tree that quietly draws nothing.
    [[nodiscard]] NLS_UI_API std::unique_ptr<NLS::UI::UIElement> BuildSharedDemoTree(
        const DemoTreeSizes& sizes);
}

