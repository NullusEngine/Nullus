#pragma once

#include "UI/Core/UIElement.h"

namespace NLS::UI
{
    // Public element name for the target model. UIElement remains the storage type during the staged migration so
    // existing translation units and reflection metadata keep compiling; new code should name the concept
    // VisualElement and reach it through this alias until the physical rename lands.
    using VisualElement = UIElement;
}
