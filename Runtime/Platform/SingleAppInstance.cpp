#include "Platform/SingleAppInstance.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace NLS::Platform
{
SingleAppInstance::SingleAppInstance(const char* identity)
{
#if defined(_WIN32)
    if (identity == nullptr || identity[0] == '\0')
        return;

    // the naming scheme: prefix + "-SingleInstanceMutex-" + the desktop's name. The desktop name is what
    // keeps fast-user-switching and separate desktops from excluding each other, which is the documented
    // intent: instances are limited to a desktop.
    m_mutexName = std::string(identity) + "-SingleInstanceMutex-";

    HDESK desktop = GetThreadDesktop(GetCurrentThreadId());
    DWORD needed = 0;
    // First call with a null buffer is the documented way to ask for the size; it fails with
    // ERROR_INSUFFICIENT_BUFFER when there is something to read.
    if (desktop != nullptr &&
        GetUserObjectInformationA(desktop, UOI_NAME, nullptr, 0, &needed) == 0 &&
        GetLastError() == ERROR_INSUFFICIENT_BUFFER && needed > 0)
    {
        std::string desktopName(needed, '\0');
        if (GetUserObjectInformationA(desktop, UOI_NAME, desktopName.data(), needed, &needed) != 0)
        {
            // The buffer is sized in characters and may carry a trailing null; trim it so the mutex
            // name cannot depend on padding.
            while (!desktopName.empty() && desktopName.back() == '\0')
                desktopName.pop_back();
            m_mutexName += desktopName;
        }
    }

    m_mutex = static_cast<void*>(CreateMutexA(nullptr, FALSE, m_mutexName.c_str()));
    if (m_mutex == nullptr)
    {
        // Cannot create the guard: treat this as "first instance" so a failure of the guard never
        // prevents the application from running. Reporting a false negative here would lock users out.
        m_mutexName.clear();
        m_isFirstInstance = true;
        return;
    }

    // CreateMutex sets ERROR_ALREADY_EXISTS when another process holds it. GetLastError must be read
    // immediately: it is per-thread state and any intervening API call would overwrite it.
    m_isFirstInstance = GetLastError() != ERROR_ALREADY_EXISTS;
#endif
    // Other platforms keep m_isFirstInstance == true: no guard is better than a wrong refusal, and
    // porting the same scheme per platform is work for whoever needs it there.
}

SingleAppInstance::~SingleAppInstance()
{
#if defined(_WIN32)
    if (m_mutex != nullptr)
        CloseHandle(static_cast<HANDLE>(m_mutex));
    m_mutex = nullptr;
#endif
}
} // namespace NLS::Platform
