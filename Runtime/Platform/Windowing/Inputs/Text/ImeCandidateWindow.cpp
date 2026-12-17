#include "ImeCandidateWindow.h"

#include <algorithm>

#ifdef _WIN32
#include <Windows.h>
#include <Imm.h>
#endif

namespace NLS::Platform
{
void ImeCandidateWindow::SetWindow(void* nativeWindowHandle)
{
    m_window = nativeWindowHandle;
}

void ImeCandidateWindow::SetCandidateRect(const NLS::Maths::Rect& clientRect)
{
#ifdef _WIN32
    HWND window = static_cast<HWND>(m_window);
    if (!window)
        return;
    HIMC context = ImmGetContext(window);
    if (!context)
        return;
    POINT topLeft{ static_cast<LONG>(clientRect.x), static_cast<LONG>(clientRect.y) };
    CANDIDATEFORM form{};
    form.dwIndex = 0u;
    form.dwStyle = CFS_EXCLUDE;
    form.ptCurrentPos = topLeft;
    form.rcArea = { topLeft.x, topLeft.y,
        topLeft.x + static_cast<LONG>((std::max)(1.0f, clientRect.width)),
        topLeft.y + static_cast<LONG>((std::max)(1.0f, clientRect.height)) };
    ImmSetCandidateWindow(context, &form);
    ImmReleaseContext(window, context);
#else
    (void)clientRect;
#endif
}

void ImeCandidateWindow::Hide()
{
#ifdef _WIN32
    HWND window = static_cast<HWND>(m_window);
    if (!window)
        return;
    HIMC context = ImmGetContext(window);
    if (!context)
        return;
    ImmNotifyIME(context, NI_CLOSECANDIDATE, 0u, 0u);
    ImmReleaseContext(window, context);
#endif
}
}