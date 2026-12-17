#pragma once
#include "PlatformDef.h"
#include "Windowing/Settings/Resolution.h"

namespace NLS::Platform
{
/**
 * Screen orientation.
 *
 * The enumerators carry a k prefix (kScreenOrientationUnknown, kPortrait, ...) and an explicit ordering,
 * because a caller mapping a stored value to an orientation depends on both. The spelling and
 * order are the contract, so a caller reading the documentation sees the
 * same meanings, and a reordering would silently change what a stored number means.
 *
 * A desktop screen is never portrait or landscape, so the truthful desktop value is Unknown. The enum
 * exists so code written against the reference shape compiles and answers consistently rather than
 * carrying a mobile-only concept into a desktop build unreviewed.
 */
enum class ScreenOrientation
{
    Unknown,
    Portrait,
    PortraitUpsideDown,
    LandscapeLeft,
    LandscapeRight,
    AutoRotation,
};

/**
 * Screen state the reference manager exposes that Window does not already answer.
 *
 * This is a batch of accessors rather than a class with state, because every answer here is either a fact
 * the platform layer can query or a value the reference only stores. Keeping them as free functions
 * matches how the rest of Runtime/Platform is organised (SystemInfo, SystemCalls).
 */
namespace ScreenState
{
/**
 * The desktop mode of the display `nativeDisplayHandle` refers to (null means whatever the caller
 * considers current), i.e. the resolution the OS is running, not the one the application asked for.
 *
 * The windowed implementation asks the setup helper for the monitor's display mode
 * (ScreenManagerWin.cpp:585-590). The distinction matters for software upscaling: the classic
 * ScreenManager::GetSystemResolution (ScreenManager.cpp:248-251) just returns GetCurrentResolution,
 * which for a windowed application is the wrong answer -- the desktop can be 2560x1600 while the window
 * is 1280x720.
 *
 * Returns an invalid Resolution (zero width/height) when the display cannot be queried; Resolution::IsValid
 * is the documented way to check.
 */
NLS_PLATFORM_API NLS::Windowing::Resolution GetSystemResolution(void* nativeDisplayHandle);

/**
 * True when more than one display is attached and active.
 *
 * There are real per-platform implementations (DisplayManagerWin.cpp, ScreenManagerWin.cpp,
 * ScreenManagerLinux.cpp, ScreenManagerMetro.cpp). This answers the question the name asks -- whether
 * multi-display output is possible right now -- by counting the displays the platform layer enumerates.
 * Note this is the OS condition, not a renderer setting: whether the engine actually renders to several
 * displays is a separate decision The reference keeps elsewhere.
 */
NLS_PLATFORM_API bool IsMultiDisplayEnabled();

/**
 * The screen sleep timeout in seconds, or -1 for "never sleep".
 *
 * The real implementations are Android, iPhone and Metro; on Windows it inherits the default
 * kNeverSleep = -1 (ScreenManager.h:76). A desktop application does not stop the display sleeping through
 * a manager call, so -1 is the answer that matches desktop behaviour.
 */
NLS_PLATFORM_API int GetScreenTimeout();

/**
 * Records a requested sleep timeout.
 *
 * Accepted and ignored on desktop, deliberately: the platform capability for this is
 * SetThreadExecutionState, which affects the whole machine and is a product decision rather than a
 * property of the window. The setter exists so code written against the reference shape compiles and so a
 * platform that CAN honour it has somewhere to do so.
 */
NLS_PLATFORM_API void SetScreenTimeout(int seconds);

/**
 * The current orientation. Always ScreenOrientation::Unknown on desktop: The reference implements orientation for
 * Android, iPhone and Metro only (ScreenManagerAndroid.cpp, ScreenManageriPhone.cpp, Sensors.cpp).
 */
NLS_PLATFORM_API ScreenOrientation GetScreenOrientation();

/**
 * Records a requested orientation. No-op on desktop, for the same reason as SetScreenTimeout.
 */
NLS_PLATFORM_API void RequestOrientation(ScreenOrientation orientation);

/**
 * Whether the renderer may use layered (overlay) rendering. The default is `true`
 * (ScreenManager.h:181-182) and its whole PlatformDependent tree contains NO override, so true is what
 * parity means here -- there is no platform behaviour to port.
 */
NLS_PLATFORM_API bool GetAllowLayeredRendering();

/**
 * Records a layered-rendering preference. Stores the value for GetAllowLayeredRendering to report; does
 * not change how anything renders, because there is no desktop implementation to align with.
 */
NLS_PLATFORM_API void SetAllowLayeredRendering(bool allow);

/**
 * Whether the output is stereoscopic. Desktop The reference returns the header default `false`
 * (ScreenManager.h:222); its only override is the Metro AppCallbacks path.
 */
NLS_PLATFORM_API bool IsStereoscopic();

/**
 * Validation hook run after a present, before a requested resolution is applied.
 *
 * The only implementation is ScreenManagerWin.cpp:438+, where it validates a PENDING MODE CHANGE and
 * can ask for one more frame. Nullus applies mode changes synchronously through Window::SetDisplayMode
 * and keeps no pending-change flag, so there is nothing to validate and `true` is correct for this design.
 * It is not a forgotten TODO: a hook that returned false would make every resolution request fail.
 */
NLS_PLATFORM_API bool UpdateResolutionAfterPresent();
} // namespace ScreenState
} // namespace NLS::Platform
