#include "Core/EditorScreenColorPicker.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace NLS::Editor
{
bool IsScreenColorPickingSupported()
{
#if defined(_WIN32)
    return true;
#else
    return false;
#endif
}

std::optional<NLS::Maths::Color> SampleScreenColorUnderCursor()
{
#if defined(_WIN32)
    POINT cursor {};
    if (GetCursorPos(&cursor) == FALSE)
        return std::nullopt;

    HDC screen = GetDC(nullptr);
    if (screen == nullptr)
        return std::nullopt;
    const COLORREF pixel = GetPixel(screen, cursor.x, cursor.y);
    ReleaseDC(nullptr, screen);
    if (pixel == CLR_INVALID)
        return std::nullopt;

    NLS::Maths::Color color;
    color.r = static_cast<float>(GetRValue(pixel)) / 255.0f;
    color.g = static_cast<float>(GetGValue(pixel)) / 255.0f;
    color.b = static_cast<float>(GetBValue(pixel)) / 255.0f;
    color.a = 1.0f;
    return color;
#else
    return std::nullopt;
#endif
}

bool WasPrimaryMouseButtonClicked()
{
#if defined(_WIN32)
    return (static_cast<unsigned short>(GetAsyncKeyState(VK_LBUTTON)) & 0x0001u) != 0u;
#else
    return false;
#endif
}

bool IsEscapeKeyDown()
{
#if defined(_WIN32)
    return (static_cast<unsigned short>(GetAsyncKeyState(VK_ESCAPE)) & 0x8000u) != 0u;
#else
    return false;
#endif
}
} // namespace NLS::Editor
