#pragma once

#include "PlatformDef.h"
#include <Math/Rect.h>

namespace NLS::Platform
{
    // Places the native IME candidate window for a field caret. The UI layer does not know window handles; the host
    // installs a UIImeBridge that forwards the caret rectangle into this object.
    class NLS_PLATFORM_API ImeCandidateWindow final
    {
    public:
        void SetWindow(void* nativeWindowHandle);
        void SetCandidateRect(const NLS::Maths::Rect& clientRect);
        void Hide();

    private:
        void* m_window = nullptr;
    };
}
