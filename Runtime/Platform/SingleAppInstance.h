#pragma once
#include "PlatformDef.h"

namespace NLS::Platform
{
/**
 * A process-wide singleton guard, so a second launch can be detected before it does any work.
 *
 * The counterpart in this codebase is SingleAppInstance (PlatformDependent/Win/SingleAppInstance.cpp). This port keeps
 * the part that matters and drops the part that would be a separate design:
 *
 *   kept -- a named mutex, whose name includes the DESKTOP's name, so two users or two desktops do not
 *           refuse each other's instances. the documented reason is "We limit instances to the desktop".
 *   dropped -- the window-message channel The reference uses to hand the second launch's arguments to the first.
 *           That is cross-process IPC, not a guard, and nothing in Nullus needs it yet.
 *
 * Usage: construct early, before asset loading or window creation, and treat "not the first instance"
 * as a clean exit rather than an error.
 *
 * Note this is APPLICATION-level. The Editor additionally holds a PER-PROJECT lock
 * (EditorDebugEndpoint::HasInstanceLock) which is what stops the same project being opened twice.
 */
class NLS_PLATFORM_API SingleAppInstance
{
public:
    /**
     * Create the guard. `identity` names the application -- two applications with different identities
     * do not exclude each other, which is why the editor and the standalone game use different ones.
     */
    explicit SingleAppInstance(const char* identity);
    ~SingleAppInstance();

    SingleAppInstance(const SingleAppInstance&) = delete;
    SingleAppInstance& operator=(const SingleAppInstance&) = delete;

    /**
     * True when this process is the first instance for this identity on this desktop.
     *
     * Call once: the answer is fixed at construction. A false answer means another instance holds the
     * mutex, and the caller should exit rather than continue into a second window.
     */
    [[nodiscard]] bool IsFirstInstance() const { return m_isFirstInstance; }

    /** The mutex name actually used, for diagnostics. Empty if the guard could not be created. */
    [[nodiscard]] const std::string& GetMutexName() const { return m_mutexName; }

private:
    void* m_mutex = nullptr;
    bool m_isFirstInstance = true;
    std::string m_mutexName;
};
} // namespace NLS::Platform
