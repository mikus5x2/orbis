#include "orbis_impl_win32.h"

#include <cstring>

namespace orbis
{
	namespace
	{
		std::wstring widen(std::string_view text)
		{
			if (text.empty())
				return std::wstring(1, L'\0');

			const int length = MultiByteToWideChar(
				CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			if (length <= 0)
				return {};

			std::wstring result(static_cast<std::size_t>(length) + 1, L'\0');
			MultiByteToWideChar(
				CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
			return result;
		}

		std::string narrow(const wchar_t* text)
		{
			if (!text || !*text)
				return {};

			const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
			if (length <= 1)
				return {};

			std::string result(static_cast<std::size_t>(length), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), length, nullptr, nullptr);
			result.resize(static_cast<std::size_t>(length - 1));
			return result;
		}

		constexpr float kOffscreenMousePosition = -100000.0f;

		constexpr MouseButton kMouseButtons[] = {
			MouseButton::left,
			MouseButton::right,
			MouseButton::middle
		};

		bool keyFromVirtualKey(WPARAM virtualKey, Key& key) noexcept
		{
			switch (virtualKey)
			{
			case 'A': key = Key::a; return true;
			case 'B': key = Key::b; return true;
			case 'C': key = Key::c; return true;
			case 'D': key = Key::d; return true;
			case 'E': key = Key::e; return true;
			case 'F': key = Key::f; return true;
			case 'G': key = Key::g; return true;
			case 'H': key = Key::h; return true;
			case 'I': key = Key::i; return true;
			case 'J': key = Key::j; return true;
			case 'K': key = Key::k; return true;
			case 'L': key = Key::l; return true;
			case 'M': key = Key::m; return true;
			case 'N': key = Key::n; return true;
			case 'O': key = Key::o; return true;
			case 'P': key = Key::p; return true;
			case 'Q': key = Key::q; return true;
			case 'R': key = Key::r; return true;
			case 'S': key = Key::s; return true;
			case 'T': key = Key::t; return true;
			case 'U': key = Key::u; return true;
			case 'V': key = Key::v; return true;
			case 'W': key = Key::w; return true;
			case 'X': key = Key::x; return true;
			case 'Y': key = Key::y; return true;
			case 'Z': key = Key::z; return true;
			case '0': key = Key::digit0; return true;
			case '1': key = Key::digit1; return true;
			case '2': key = Key::digit2; return true;
			case '3': key = Key::digit3; return true;
			case '4': key = Key::digit4; return true;
			case '5': key = Key::digit5; return true;
			case '6': key = Key::digit6; return true;
			case '7': key = Key::digit7; return true;
			case '8': key = Key::digit8; return true;
			case '9': key = Key::digit9; return true;
			case VK_F1: key = Key::f1; return true;
			case VK_F2: key = Key::f2; return true;
			case VK_F3: key = Key::f3; return true;
			case VK_F4: key = Key::f4; return true;
			case VK_F5: key = Key::f5; return true;
			case VK_F6: key = Key::f6; return true;
			case VK_F7: key = Key::f7; return true;
			case VK_F8: key = Key::f8; return true;
			case VK_F9: key = Key::f9; return true;
			case VK_F10: key = Key::f10; return true;
			case VK_F11: key = Key::f11; return true;
			case VK_F12: key = Key::f12; return true;
			case VK_ESCAPE: key = Key::escape; return true;
			case VK_TAB: key = Key::tab; return true;
			case VK_CAPITAL: key = Key::capsLock; return true;
			case VK_SPACE: key = Key::space; return true;
			case VK_RETURN: key = Key::enter; return true;
			case VK_BACK: key = Key::backspace; return true;
			case VK_INSERT: key = Key::insert; return true;
			case VK_DELETE: key = Key::deleteKey; return true;
			case VK_HOME: key = Key::home; return true;
			case VK_END: key = Key::end; return true;
			case VK_PRIOR: key = Key::pageUp; return true;
			case VK_NEXT: key = Key::pageDown; return true;
			case VK_UP: key = Key::up; return true;
			case VK_DOWN: key = Key::down; return true;
			case VK_LEFT: key = Key::left; return true;
			case VK_RIGHT: key = Key::right; return true;
			case VK_LSHIFT: key = Key::leftShift; return true;
			case VK_RSHIFT: key = Key::rightShift; return true;
			case VK_LCONTROL: key = Key::leftControl; return true;
			case VK_RCONTROL: key = Key::rightControl; return true;
			case VK_LMENU: key = Key::leftAlt; return true;
			case VK_RMENU: key = Key::rightAlt; return true;
			case VK_LWIN: key = Key::leftSuper; return true;
			case VK_RWIN: key = Key::rightSuper; return true;
			case VK_OEM_MINUS: key = Key::minus; return true;
			case VK_OEM_PLUS: key = Key::equal; return true;
			case VK_OEM_4: key = Key::leftBracket; return true;
			case VK_OEM_6: key = Key::rightBracket; return true;
			case VK_OEM_5: key = Key::backslash; return true;
			case VK_OEM_1: key = Key::semicolon; return true;
			case VK_OEM_7: key = Key::apostrophe; return true;
			case VK_OEM_3: key = Key::grave; return true;
			case VK_OEM_COMMA: key = Key::comma; return true;
			case VK_OEM_PERIOD: key = Key::period; return true;
			case VK_OEM_2: key = Key::slash; return true;
			case VK_SNAPSHOT: key = Key::printScreen; return true;
			case VK_SCROLL: key = Key::scrollLock; return true;
			case VK_PAUSE: key = Key::pause; return true;
			case VK_APPS: key = Key::menu; return true;
			case VK_NUMLOCK: key = Key::numLock; return true;
			case VK_NUMPAD0: key = Key::numpad0; return true;
			case VK_NUMPAD1: key = Key::numpad1; return true;
			case VK_NUMPAD2: key = Key::numpad2; return true;
			case VK_NUMPAD3: key = Key::numpad3; return true;
			case VK_NUMPAD4: key = Key::numpad4; return true;
			case VK_NUMPAD5: key = Key::numpad5; return true;
			case VK_NUMPAD6: key = Key::numpad6; return true;
			case VK_NUMPAD7: key = Key::numpad7; return true;
			case VK_NUMPAD8: key = Key::numpad8; return true;
			case VK_NUMPAD9: key = Key::numpad9; return true;
			case VK_MULTIPLY: key = Key::numpadMultiply; return true;
			case VK_ADD: key = Key::numpadAdd; return true;
			case VK_SUBTRACT: key = Key::numpadSubtract; return true;
			case VK_DECIMAL: key = Key::numpadDecimal; return true;
			case VK_DIVIDE: key = Key::numpadDivide; return true;
			default: return false;
			}
		}

		LPCWSTR cursorId(Cursor cursor) noexcept
		{
			switch (cursor)
			{
			case Cursor::arrow: return IDC_ARROW;
			case Cursor::text: return IDC_IBEAM;
			case Cursor::hand: return IDC_HAND;
			case Cursor::crosshair: return IDC_CROSS;
			case Cursor::resizeHorizontal: return IDC_SIZEWE;
			case Cursor::resizeVertical: return IDC_SIZENS;
			case Cursor::resizeAll: return IDC_SIZEALL;
			case Cursor::resizeDiagonal: return IDC_SIZENWSE;
			case Cursor::notAllowed: return IDC_NO;
			case Cursor::wait: return IDC_WAIT;
			}
			return IDC_ARROW;
		}

		WPARAM normalizeVirtualKey(WPARAM virtualKey, LPARAM lParam) noexcept
		{
			switch (virtualKey)
			{
			case VK_SHIFT:
			{
				const UINT scanCode = static_cast<UINT>((lParam >> 16) & 0xFF);
				const UINT mapped = MapVirtualKeyW(scanCode, MAPVK_VSC_TO_VK_EX);
				return mapped != 0 ? static_cast<WPARAM>(mapped) : static_cast<WPARAM>(VK_LSHIFT);
			}
			case VK_CONTROL:
				return (lParam & (LPARAM{ 1 } << 24)) != 0 ? static_cast<WPARAM>(VK_RCONTROL) : static_cast<WPARAM>(VK_LCONTROL);
			case VK_MENU:
				return (lParam & (LPARAM{ 1 } << 24)) != 0 ? static_cast<WPARAM>(VK_RMENU) : static_cast<WPARAM>(VK_LMENU);
			default:
				return virtualKey;
			}
		}
	}

	void Win32Backend::enableDpiAwareness() noexcept
	{
		SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	}

	Win32Backend::Win32Backend(Context& context, HWND window)
		: context(&context)
		, hwnd(window)
	{
		context.setClipboardCallbacks([this] { return clipboardText(); },
			[this](std::string_view text) { return setClipboardText(text); });
	}

	Win32Backend::~Win32Backend()
	{
		context->setClipboardCallbacks({}, {});
	}

	std::string Win32Backend::clipboardText() const
	{
		if (!OpenClipboard(hwnd))
			return {};

		std::string text;
		if (HANDLE handle = GetClipboardData(CF_UNICODETEXT))
		{
			const auto* wide = static_cast<const wchar_t*>(GlobalLock(static_cast<HGLOBAL>(handle)));
			if (wide)
			{
				text = narrow(wide);
				GlobalUnlock(static_cast<HGLOBAL>(handle));
			}
		}

		CloseClipboard();
		return text;
	}

	bool Win32Backend::setClipboardText(std::string_view text) const
	{
		const std::wstring wide = widen(text);
		if (wide.empty() || !OpenClipboard(hwnd))
			return false;

		bool success = false;
		if (EmptyClipboard())
		{
			const std::size_t bytes = wide.size() * sizeof(wchar_t);
			HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
			if (memory)
			{
				void* data = GlobalLock(memory);
				if (data)
				{
					std::memcpy(data, wide.c_str(), bytes);
					GlobalUnlock(memory);
					if (SetClipboardData(CF_UNICODETEXT, memory))
						success = true;
					else
						GlobalFree(memory);
				}
				else
				{
					GlobalFree(memory);
				}
			}
		}

		CloseClipboard();
		return success;
	}

	void Win32Backend::setOverlayMode(bool enabled)
	{
		if (!hwnd)
			return;

		const LONG_PTR current = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
		const LONG_PTR flags = static_cast<LONG_PTR>(WS_EX_LAYERED | WS_EX_TRANSPARENT);
		const LONG_PTR updated = enabled ? (current | flags) : (current & ~flags);
		if (updated != current)
			SetWindowLongPtrW(hwnd, GWL_EXSTYLE, updated);
		if (enabled)
			SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
		if (updated != current)
		{
			SetWindowPos(
				hwnd,
				nullptr,
				0,
				0,
				0,
				0,
				SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
		}
	}

	void Win32Backend::newFrame()
	{
		RECT rect{};
		if (!hwnd || !GetClientRect(hwnd, &rect))
			return;

		context->setDisplaySize({
			static_cast<float>(rect.right - rect.left),
			static_cast<float>(rect.bottom - rect.top)
		});

		const UINT dpi = GetDpiForWindow(hwnd);
		if (dpi != 0)
			context->setScale(static_cast<float>(dpi) / 96.0f);

		setKeyState(Key::leftShift, (GetKeyState(VK_LSHIFT) & 0x8000) != 0);
		setKeyState(Key::rightShift, (GetKeyState(VK_RSHIFT) & 0x8000) != 0);

		POINT cursor{};
		RECT client{};
		if (GetCursorPos(&cursor) && ScreenToClient(hwnd, &cursor) && GetClientRect(hwnd, &client)
			&& cursor.x >= client.left && cursor.x < client.right
			&& cursor.y >= client.top && cursor.y < client.bottom)
		{
			applyCursor(context->mouseCursor());
		}

		context->setMouseWheel(pendingWheel);
		pendingWheel = 0.0f;
	}

	void Win32Backend::applyCursor(Cursor cursor) const
	{
		SetCursor(LoadCursorW(nullptr, cursorId(cursor)));
	}

	void Win32Backend::updateMousePosition(LPARAM lParam)
	{
		updateMousePosition(
			static_cast<std::int16_t>(LOWORD(lParam)),
			static_cast<std::int16_t>(HIWORD(lParam)));
	}

	void Win32Backend::updateMousePosition(std::int16_t x, std::int16_t y)
	{
		if (!context)
			return;

		const float scale = context->scale();
		context->setMousePosition({
			static_cast<float>(x) / scale,
			static_cast<float>(y) / scale
		});
	}

	void Win32Backend::updateMouseButton(MouseButton button, bool down, LPARAM lParam)
	{
		updateMousePosition(lParam);
		if (!context)
			return;

		const std::uint8_t mask = mouseButtonMask(button);
		if (down)
		{
			if (hwnd && GetCapture() != hwnd)
				SetCapture(hwnd);
			mouseButtons |= mask;
			context->setMouseButtonDown(button, true);
		}
		else
		{
			mouseButtons &= static_cast<std::uint8_t>(~mask);
			context->setMouseButtonDown(button, false);
			if (mouseButtons == 0 && hwnd && GetCapture() == hwnd)
				ReleaseCapture();
		}
	}

	void Win32Backend::clearMouseButtons()
	{
		if (mouseButtons == 0)
			return;

		if (context)
		{
			for (MouseButton button : kMouseButtons)
			{
				if (mouseButtons & mouseButtonMask(button))
					context->setMouseButtonDown(button, false);
			}
		}

		mouseButtons = 0;
	}

	void Win32Backend::setKeyState(Key key, bool down)
	{
		const auto index = static_cast<std::size_t>(key);
		if (index >= keysDown.size())
			return;

		if (down)
		{
			if (keysDown[index] == 0)
			{
				keysDown[index] = 1;
				if (context)
					context->setKeyDown(key, true);
			}
		}
		else if (keysDown[index] != 0)
		{
			keysDown[index] = 0;
			if (context)
				context->setKeyDown(key, false);
		}
	}

	void Win32Backend::updateKey(WPARAM virtualKey, LPARAM lParam, bool down)
	{
		if (!context)
			return;

		Key key{};
		if (!keyFromVirtualKey(normalizeVirtualKey(virtualKey, lParam), key))
			return;

		setKeyState(key, down);
	}

	void Win32Backend::clearKeys()
	{
		for (std::size_t i = 0; i < keysDown.size(); ++i)
		{
			if (keysDown[i] == 0)
				continue;

			keysDown[i] = 0;
			if (context)
				context->setKeyDown(static_cast<Key>(i), false);
		}
	}

	void Win32Backend::handleTextInput(WPARAM wParam)
	{
		if (!context)
			return;

		const auto codeUnit = static_cast<std::uint16_t>(wParam);
		if (pendingHighSurrogate != 0)
		{
			const std::uint16_t high = pendingHighSurrogate;
			pendingHighSurrogate = 0;
			if (codeUnit >= 0xDC00u && codeUnit <= 0xDFFFu)
			{
				const std::uint32_t codepoint = 0x10000u
					+ ((static_cast<std::uint32_t>(high) - 0xD800u) << 10)
					+ (static_cast<std::uint32_t>(codeUnit) - 0xDC00u);
				context->addTextInput(codepoint);
				return;
			}
		}

		if (codeUnit >= 0xD800u && codeUnit <= 0xDBFFu)
		{
			pendingHighSurrogate = codeUnit;
			return;
		}

		if (codeUnit < 0x20u || codeUnit == 0x7Fu || (codeUnit >= 0xDC00u && codeUnit <= 0xDFFFu))
			return;

		context->addTextInput(codeUnit);
	}

	bool Win32Backend::handleMessage(UINT message, WPARAM wParam, LPARAM lParam)
	{
		switch (message)
		{
		case WM_MOUSEMOVE:
			if (!trackingMouse && hwnd)
			{
				TRACKMOUSEEVENT track{};
				track.cbSize = sizeof(track);
				track.dwFlags = TME_LEAVE;
				track.hwndTrack = hwnd;
				trackingMouse = TrackMouseEvent(&track) != FALSE;
			}
			updateMousePosition(lParam);
			return false;
		case WM_MOUSELEAVE:
			trackingMouse = false;
			if (mouseButtons == 0 && context)
				context->setMousePosition({ kOffscreenMousePosition, kOffscreenMousePosition });
			return false;
		case WM_MOUSEWHEEL:
		{
			if (hwnd)
			{
				POINT point{
					static_cast<std::int16_t>(LOWORD(lParam)),
					static_cast<std::int16_t>(HIWORD(lParam))
				};
				if (ScreenToClient(hwnd, &point))
					updateMousePosition(static_cast<std::int16_t>(point.x), static_cast<std::int16_t>(point.y));
			}

			const auto delta = static_cast<std::int16_t>(HIWORD(wParam));
			pendingWheel += static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
			return false;
		}
		case WM_LBUTTONDOWN:
		case WM_LBUTTONDBLCLK:
			updateMouseButton(MouseButton::left, true, lParam);
			return false;
		case WM_LBUTTONUP:
			updateMouseButton(MouseButton::left, false, lParam);
			return false;
		case WM_RBUTTONDOWN:
		case WM_RBUTTONDBLCLK:
			updateMouseButton(MouseButton::right, true, lParam);
			return false;
		case WM_RBUTTONUP:
			updateMouseButton(MouseButton::right, false, lParam);
			return false;
		case WM_MBUTTONDOWN:
		case WM_MBUTTONDBLCLK:
			updateMouseButton(MouseButton::middle, true, lParam);
			return false;
		case WM_MBUTTONUP:
			updateMouseButton(MouseButton::middle, false, lParam);
			return false;
		case WM_CAPTURECHANGED:
		{
			const bool hadButtons = mouseButtons != 0;
			clearMouseButtons();
			if (hadButtons && context)
				context->setActiveId(0);
			return false;
		}
		case WM_KEYDOWN:
			updateKey(wParam, lParam, true);
			return false;
		case WM_KEYUP:
			updateKey(wParam, lParam, false);
			return false;
		case WM_SYSKEYDOWN:
			updateKey(wParam, lParam, true);
			return false;
		case WM_SYSKEYUP:
			updateKey(wParam, lParam, false);
			return false;
		case WM_CHAR:
			handleTextInput(wParam);
			return false;
		case WM_KILLFOCUS:
			clearKeys();
			clearMouseButtons();
			pendingHighSurrogate = 0;
			trackingMouse = false;
			if (context)
			{
				context->setActiveId(0);
				context->setFocusedId(0);
			}
			return false;
		case WM_SETCURSOR:
			if (LOWORD(lParam) == HTCLIENT)
			{
				applyCursor(context ? context->mouseCursor() : Cursor::arrow);
				return true;
			}
			return false;
		case WM_DPICHANGED:
		{
			const auto* suggested = reinterpret_cast<const RECT*>(lParam);
			SetWindowPos(
				hwnd,
				nullptr,
				suggested->left,
				suggested->top,
				suggested->right - suggested->left,
				suggested->bottom - suggested->top,
				SWP_NOZORDER | SWP_NOACTIVATE);
			return true;
		}
		default:
			return false;
		}
	}
}
