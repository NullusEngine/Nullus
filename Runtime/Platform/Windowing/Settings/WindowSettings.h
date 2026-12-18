#pragma once

#include <string>
#include "Windowing/Settings/FullscreenMode.h"

#include "Windowing/Cursor/ECursorShape.h"
#include "Windowing/Cursor/ECursorMode.h"

namespace NLS::Windowing
{
	enum class WindowClientAPI : uint8_t
	{
		OpenGL,
		NoAPI
	};

	/**
	* Contains window settings
	*/
	struct WindowSettings 
	{
		/**
		* A simple constant used to ignore a value setting (Let the program decide for you)
		* @note You can you WindowSettings::DontCare only where it is indicated
		*/
		static constexpr int32_t DontCare = -1;

		/**
		* Title of the window (Displayed in the title bar)
		*/
		std::string title;

		/**
		* Width in pixels of the window
		*/
		uint16_t width;

		/**
		* Height in pixels of the window
		*/
		uint16_t height;

		/**
		* Minimum width of the window.
		* Use WindowSettings::DontCare to disable limit
		*/
		int16_t minimumWidth = DontCare;

		/**
		* Minimum height of the window.
		* Use WindowSettings::DontCare to disable limit
		*/
		int16_t minimumHeight = DontCare;

		/**
		* Maximum width of the window.
		* Use WindowSettings::DontCare to disable limit
		*/
		int16_t maximumWidth = DontCare;

		/**
		* Maximum height of the window.
		* Use WindowSettings::DontCare to disable limit
		*/
		int16_t maximumHeight = DontCare;

		/**
		* Which display mode the window opens in.
		*
		* A FullscreenMode rather than a flag so the three fullscreen shapes are distinguishable: the reference
		* exposes the same enum as PlayerSettings' d3d11FullscreenMode
		* (Runtime/Misc/PlayerSettingsTypes.h:18-26, values match FullscreenMode.h:29-36) and lets a
		* project choose ExclusiveFullscreen, which is the mode that changes the display resolution rather
		* than just covering the monitor. A bool could only ever mean "cover the monitor".
		*
		* Invalid keeps the old opt-out: the program decides.
		*/
		FullscreenMode fullscreenMode = FullscreenMode::Invalid;

		/**
		* Specifies whether the windowed mode window will have window decorations such as a border, a close widget, etc.
		* An undecorated window may still allow the user to generate close events on some platforms. This hint is ignored
		* for full screen windows.
		*/
		bool decorated = true;

		/**
		* specifies whether the windowed mode window will be resizable by the user. The window will still be resizable using
		* the "SetSize(uint16_t, uint16_t)" method of the "Window" class. This hint is ignored for full screen windows
		*/
		bool resizable = true;

		/**
		* Specifies whether the windowed mode window will be given input focus when created. This hint is ignored for
		* full screen and initially hidden windows.
		*/
		bool focused = true;

		/**
		* Specifies whether the windowed mode window will be maximized when created. This hint is ignored for full screen windows.
		*/
		bool maximized = false;

		/**
		* Specifies whether the windowed mode window will be floating above other regular windows, also called topmost or always-on-top.
		* This is intended primarily for debugging purposes and cannot be used to implement proper full screen windows. This hint is
		* ignored for full screen windows.
		*/
		bool floating = false;

		/**
		* Specifies whether the windowed mode window will be initially visible. This hint is ignored for full screen windows.
		*/
		bool visible = true;

		/**
		* Specifies whether the full screen window will automatically iconify and restore
		* the previous video mode on input focus loss. This hint is ignored for windowed mode windows
		*/
		bool autoIconify = true;

		/**
		* Specifies the desired refresh rate for full screen windows. If set to WindowSettings::DontCare, the highest
		* available refresh rate will be used. This hint is ignored for windowed mode windows.
		*/
		int32_t refreshRate = WindowSettings::DontCare;

		/**
		* Specifies the default cursor mode of the window
		*/
		Cursor::ECursorMode cursorMode = Cursor::ECursorMode::NORMAL;

		/**
		* Specifies the default cursor shape of the window
		*/
		Cursor::ECursorShape cursorShape = Cursor::ECursorShape::ARROW;

		/**
		* Defines the number of samples to use (For anti-aliasing)
		*/
		uint32_t samples = 4;

		/**
		* Selects whether the window owns an OpenGL context or is created without a client graphics API.
		*/
		WindowClientAPI clientAPI = WindowClientAPI::OpenGL;

		/**
		* When non-null, the window is created as a child of this native window. Child windows use
		* parent-client coordinates, never own a taskbar entry, and are clipped by the parent. The
		* editor uses this for the per-DockArea GUIView surfaces.
		*/
		void* parentNativeHandle = nullptr;

		/**
		* When non-null, a top-level popup is owned by this native window: it stays above the owner,
		* does not get a taskbar entry, and is not a WS_CHILD. Used by the editor popup layer.
		*/
		void* ownerNativeHandle = nullptr;

		/**
		* True for a child window. `parentNativeHandle` must be set. Decorations and fullscreen are
		* ignored for children.
		*/
		bool child = false;
	};
}
