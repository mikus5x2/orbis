#include "orbis_impl_win32.h"

namespace orbis
{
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
	}

	bool Win32Backend::handleMessage(UINT message, WPARAM, LPARAM lParam)
	{
		switch (message)
		{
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
