#pragma once

#include <cstdint>

namespace NLS::Windowing
{
// A rectangle in client pixels that must receive ordinary client input when it lies in a
// platform-managed title-bar content area. Coordinates are relative to the extended client origin.
struct TitleBarInteractiveRegion
{
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
};
}
