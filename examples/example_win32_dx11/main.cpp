#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

namespace
{
	LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		switch (message)
		{
		case WM_DESTROY:
			PostQuitMessage(0);
			return 0;
		default:
			return DefWindowProcW(window, message, wParam, lParam);
		}
	}

	HWND CreateMainWindow(HINSTANCE instance)
	{
		WNDCLASSEXW windowClass{};
		windowClass.cbSize = sizeof(windowClass);
		windowClass.lpfnWndProc = WindowProc;
		windowClass.hInstance = instance;
		windowClass.lpszClassName = L"Orbis Example";
		windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);

		if (!RegisterClassExW(&windowClass))
			return nullptr;

		RECT rect{ 0, 0, 1366, 768 };
		AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0);

		return CreateWindowExW(
			0,
			windowClass.lpszClassName,
			L"Orbis DirectX11 Example",
			WS_OVERLAPPEDWINDOW,
			CW_USEDEFAULT,
			CW_USEDEFAULT,
			rect.right - rect.left,
			rect.bottom - rect.top,
			nullptr,
			nullptr,
			instance,
			nullptr);
	}
}

int main()
{
	HINSTANCE instance = GetModuleHandleW(nullptr);
	HWND window = CreateMainWindow(instance);
	if (!window)
		return 1;

	ShowWindow(window, SW_SHOWDEFAULT);
	UpdateWindow(window);

	MSG message{};
	BOOL result = 0;
	while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) // nothing to draw = cpu on idle
	{
		TranslateMessage(&message);
		DispatchMessageW(&message);
	}

	return result == -1 ? 1 : static_cast<int>(message.wParam);
}