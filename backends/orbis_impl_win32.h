#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <array>
#include <string>
#include "../orbis.h"

namespace orbis
{
	class Win32Backend
	{
	public:
		static void enableDpiAwareness() noexcept;

		Win32Backend(Context& context, HWND window);
		~Win32Backend();

		Win32Backend(const Win32Backend&) = delete;
		Win32Backend& operator=(const Win32Backend&) = delete;

		void newFrame();
		bool handleMessage(UINT message, WPARAM wParam, LPARAM lParam);
		std::string clipboardText() const;
		bool setClipboardText(std::string_view text) const;
		void setOverlayMode(bool enabled);

	private:
		void updateMousePosition(LPARAM lParam);
		void updateMousePosition(std::int16_t x, std::int16_t y);
		void updateMouseButton(MouseButton button, bool down, LPARAM lParam);
		void clearMouseButtons();
		void updateKey(WPARAM virtualKey, LPARAM lParam, bool down);
		void setKeyState(Key key, bool down);
		void clearKeys();
		void handleTextInput(WPARAM wParam);
		void applyCursor(Cursor cursor) const;

		Context* context = nullptr;
		HWND hwnd = nullptr;
		std::uint8_t mouseButtons = 0;
		float pendingWheel = 0.0f;
		std::array<std::uint8_t, 256> keysDown{};
		std::uint16_t pendingHighSurrogate = 0;
		bool trackingMouse = false;
	};
}
