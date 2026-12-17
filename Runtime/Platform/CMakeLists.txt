# Platform-specific source directories. The glob below walks the whole Platform tree, so the
# translation units belonging to another platform must be excluded or they fail on their own system
# headers (Windows.h, X11/Xlib.h). Guarding each .cpp with `#if defined(...)` would compile empty
# objects instead; excluding the directories keeps each build honest about what it contains.
set(_nls_platform_exclude_dirs "")
if(NOT WIN32)
  list(APPEND _nls_platform_exclude_dirs
    "Windowing/Backends/Win32"
    "Windowing/Cursor/Win32"
    "Windowing/Inputs/Win32")
endif()
if(NOT UNIX OR APPLE)
  # X11 sources are Linux-only. Windows has the Win32 backends and macOS has neither X11 nor Win32,
  # so both must exclude this tree; leaving it in fails the target on a missing <X11/Xlib.h>.
  list(APPEND _nls_platform_exclude_dirs
    "Windowing/Backends/X11"
    "Windowing/Cursor/X11"
    "Windowing/Inputs/X11"
    # The Linux joystick poller includes <linux/joystick.h>, which exists only on Linux.
    "Windowing/Inputs/Linux")
endif()
if(NOT APPLE)
  # The Cocoa backend is Objective-C++ and includes <AppKit/AppKit.h>; it only compiles on Apple
  # platforms, where the ObjC++ language and the framework SDK exist. The Cocoa key mapping is plain
  # C++ but is only meaningful there, and keeping both directories together keeps the pairing obvious.
  list(APPEND _nls_platform_exclude_dirs
    "Windowing/Backends/Cocoa"
    "Windowing/Cursor/Cocoa"
    "Windowing/Inputs/Cocoa")
endif()

nls_add_runtime_target(
  NAME NLS_Platform
  SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}
  EXCLUDE_DIRS ${_nls_platform_exclude_dirs}
  LIBS
    NLS_Input
    NLS_Base
    NLS_Math
  )
if(MSVC)
  # Keep Debug symbols in object files rather than sharing the compiler PDB.
  target_compile_options(NLS_Platform PRIVATE "$<$<CONFIG:Debug>:/Z7>")
endif()
target_compile_definitions(NLS_Platform PRIVATE
  NLS_EDITOR_ICON_ASSET_ROOT="${NLS_ROOT_DIR}/App/Assets/Editor/Icons")
# S2: no windowing-library link dependency on any platform.
if(WIN32)
  # imm32 carries the IME text path. iphlpapi carries GetAdaptersAddresses, which
  # SystemInfo::GetMacAddress walks -- it is not in kernel32, so leaving it unlinked is a
  # LNK2019 rather than a silent failure.
  target_link_libraries(NLS_Platform PRIVATE dwmapi imm32 iphlpapi version)
elseif(APPLE)
  # AppKit for the window, QuartzCore for the layer the Metal backend attaches to, IOKit for HID
  # input and CoreFoundation for the CF types that path uses.
  target_link_libraries(NLS_Platform PRIVATE
    "-framework AppKit"
    "-framework QuartzCore"
    "-framework IOKit"
    "-framework CoreFoundation")
elseif(UNIX)
  # The Linux window backend talks to the X server directly: libX11 for windows/events and libXrandr
  # for the refresh rate. Without these the Platform target would have unresolved XOpenDisplay and
  # friends, which is the point where a missing dev package turns into a link error rather than a
  # configure-time message.
  find_package(X11 QUIET)
  if(NOT X11_FOUND)
    message(FATAL_ERROR
      "NLS_Platform needs X11 on Linux (window backend). Install libx11-dev/libxrandr-dev "
      "or configure with only the targets that do not need a window.")
  endif()
  target_link_libraries(NLS_Platform PRIVATE X11::X11)
  find_library(NLS_XRANDR_LIBRARY NAMES Xrandr)
  if(NOT NLS_XRANDR_LIBRARY)
    message(FATAL_ERROR "NLS_Platform needs libXrandr on Linux (refresh rate query). Install libxrandr-dev.")
  endif()
  target_link_libraries(NLS_Platform PRIVATE "${NLS_XRANDR_LIBRARY}")
endif()
