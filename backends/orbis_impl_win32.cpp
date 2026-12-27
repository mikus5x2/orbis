#include "orbis_impl_win32.h"

namespace orbis
{
	namespace
	{
		std::uint8_t mouseButtonMask(MouseButton button) noexcept
		{
			switch (button)
			{
			case MouseButton::left: return 1u;
			case MouseButton::right: return 2u;
			case MouseButton::middle: return 4u;
			}
			return 0u;
		}

		constexpr MouseButton kMouseButtons[] = {
			MouseButton::left,
			MouseButton::right,
			MouseButton::middle
		};
	}

	void Win32Backend::enableDpiAwareness() noexcept
	{
		SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	}

	Win32Backend::Win32Backend(Context& context, HWND window)
		: context(&context)
		, hwnd(window)
	{
	}

	Win32Backend::~Win32Backend() = default;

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

		context->setMouseWheel(pendingWheel);
		pendingWheel = 0.0f;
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

	bool Win32Backend::handleMessage(UINT message, WPARAM wParam, LPARAM lParam)
	{
		switch (message)
		{
		case WM_MOUSEMOVE:
			updateMousePosition(lParam);
			return true;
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
			return true;
		}
		case WM_LBUTTONDOWN:
			updateMouseButton(MouseButton::left, true, lParam);
			return true;
		case WM_LBUTTONUP:
			updateMouseButton(MouseButton::left, false, lParam);
			return true;
		case WM_RBUTTONDOWN:
			updateMouseButton(MouseButton::right, true, lParam);
			return true;
		case WM_RBUTTONUP:
			updateMouseButton(MouseButton::right, false, lParam);
			return true;
		case WM_MBUTTONDOWN:
			updateMouseButton(MouseButton::middle, true, lParam);
			return true;
		case WM_MBUTTONUP:
			updateMouseButton(MouseButton::middle, false, lParam);
			return true;
		case WM_CAPTURECHANGED:
			clearMouseButtons();
			return true;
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
