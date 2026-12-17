#pragma once

#include <unordered_map>
#include "PlatformDef.h"
#include <Eventing/Event.h>

#include "Windowing/Context/EDeviceError.h"
#include "Windowing/Settings/DeviceSettings.h"
#include "Windowing/Cursor/ECursorShape.h"
#include "Math/Vector2.h"
#include "Math/Vector4.h"
#ifdef _WIN32
// S1: the native cursor handle type used by GetCursorInstance on Windows.
#include "Windowing/Cursor/Win32/Win32Cursor.h"
#elif defined(__linux__)
// The X11 cursor handle type used by GetCursorInstance on Linux, mirroring the Windows include.
#include "Windowing/Cursor/X11/X11Cursor.h"
#elif defined(__APPLE__)
// The Cocoa cursor handle type: AppKit owns its cursors, so the handle is a tagged pointer.
#include "Windowing/Cursor/Cocoa/CocoaCursor.h"
#endif

namespace NLS::Context
{
	/**
	* Device 代表窗口上下文。 创建窗口需要创建设备
	*/
	class NLS_PLATFORM_API Device
	{
	public:
				Event<> InputPollStartedEvent;
				Event<> InputPollCompletedEvent;
		/**
		* 将此事件绑定一个侦听器以接收设备错误
		*/
		static Event<EDeviceError, std::string> ErrorEvent;

		/**
		* 构造函数负责初始化平台设备状态
		*/
		Device(const NLS::Windowing::DeviceSettings& p_deviceSettings);

		/**
		* 析构函数负责释放平台资源
		*/
		~Device();

		/**
		* 返回主显示器的大小（以像素为单位）
		*/
		NLS::Maths::Vector2 GetMonitorSize() const;

		/**
		* 返回主显示器工作区，格式为 x, y, width, height。
		*/
		NLS::Maths::Vector4 GetMonitorWorkarea() const;

		/**
		* 返回与给定形状对应的原生光标句柄
		* @param p_cursorShape
		*/
		NLS::Platform::CursorHandle GetCursorInstance(Cursor::ECursorShape p_cursorShape) const;

		/**
		* 如果当前启用了垂直同步，则返回 true
		*/
		bool HasVsync() const;

		/**
		* 启用或禁用垂直同步
		* @note 必须在创建并将窗口定义为当前上下文后调用此方法
		* @param p_value (True to enable vsync)
		*/
		void SetVsync(bool p_value);

		/**
		* 阻塞等待下一个事件，或在超时后返回。
		*
		* 这是「事件驱动等待」（对齐计划阶段 6）的平台原语。参考实现的 player 主循环只在应用**不活跃**
		* 时用 GetMessage 阻塞，活跃时用 PeekMessage 轮询（WinMain.cpp:1002-1006）——所以「空闲时阻塞」
		* 与持续出帧并不冲突：活跃窗口根本不会走到阻塞分支。
		*
		* @param p_timeoutMilliseconds 最长等待毫秒数；0 等价于一次非阻塞的 PollEvents。
		* @return 是否**真正阻塞等待**了（而不是退化成睡眠或轮询）。
		* @note 返回 false 表示本平台/后端不支持事件驱动等待，调用方应继续用定时节奏，不能当作
		*       「没有事件」。把不支持伪装成一次睡眠会让阶段 6 无法验证。
		*/
		bool WaitForEvents(uint32_t p_timeoutMilliseconds);

		/**
		* 使用创建的窗口启用输入和事件管理
		* @note 应该每帧调用
		*/
		void PollEvents() const;

		/**
		* 返回自设备启动以来经过的时间
		*/
		float GetElapsedTime() const;

	private:
		void BindErrorCallback();
		void CreateCursors();
		void DestroyCursors();

	private:
		bool m_vsync = true;
		bool m_isAlive = false;
		std::unordered_map<Cursor::ECursorShape, NLS::Platform::CursorHandle> m_cursors;
	};
}
