#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <cstdio>
#include <d3d11.h>
#include <wrl/client.h>
#include "../../orbis.h"
#include "../../backends/orbis_impl_win32.h"
#include "../../backends/orbis_impl_dx11.h"

#pragma comment(lib, "d3d11.lib")

using Microsoft::WRL::ComPtr;

namespace
{
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> deviceContext;
	ComPtr<IDXGISwapChain> swapChain;
	ComPtr<ID3D11RenderTargetView> renderTarget;
	orbis::Win32Backend* platformBackend = nullptr;

	bool createRenderTarget()
	{
		ComPtr<ID3D11Texture2D> backBuffer;
		if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))))
			return false;

		return SUCCEEDED(device->CreateRenderTargetView(backBuffer.Get(), nullptr, &renderTarget));
	}

	bool createDevice(HWND window)
	{
		DXGI_SWAP_CHAIN_DESC desc{};
		desc.BufferCount = 2;
		desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		desc.OutputWindow = window;
		desc.SampleDesc.Count = 1;
		desc.Windowed = TRUE;
		desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

		UINT flags = 0;
#ifdef _DEBUG
		flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

		const HRESULT result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
			flags, nullptr, 0, D3D11_SDK_VERSION, &desc, &swapChain, &device, nullptr, &deviceContext);

		return SUCCEEDED(result) && createRenderTarget();
	}

	void resize(UINT width, UINT height)
	{
		if (!swapChain || width == 0 || height == 0)
			return;

		deviceContext->OMSetRenderTargets(0, nullptr, nullptr);
		renderTarget.Reset();

		if (FAILED(swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0)) || !createRenderTarget())
			PostQuitMessage(1);
	}

	LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		if (platformBackend && platformBackend->handleMessage(message, wParam, lParam))
			return 0;

		switch (message)
		{
		case WM_SIZE:
			if (wParam != SIZE_MINIMIZED)
				resize(LOWORD(lParam), HIWORD(lParam));
			return 0;
		case WM_DESTROY:
			PostQuitMessage(0);
			return 0;
		default:
			return DefWindowProcW(window, message, wParam, lParam);
		}
	}

	HWND createWindow()
	{
		WNDCLASSEXW windowClass{};
		windowClass.cbSize = sizeof(windowClass);
		windowClass.style = CS_DBLCLKS;
		windowClass.lpfnWndProc = windowProc;
		windowClass.hInstance = GetModuleHandleW(nullptr);
		windowClass.lpszClassName = L"OrbisExample";
		windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		RegisterClassExW(&windowClass);

		RECT rect{ 0, 0, 1366, 768 };
		AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0);

		return CreateWindowExW(0, windowClass.lpszClassName, L"Orbis DirectX11 Example", WS_OVERLAPPEDWINDOW,
			CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
			nullptr, nullptr, windowClass.hInstance, nullptr);
	}

	bool loadFont(orbis::Context& ui, orbis::D3D11Backend& renderer, orbis::Texture& texture)
	{
		const auto atlas = orbis::loadFontAtlas({ { "C:\\Windows\\Fonts\\Verdana.ttf", 16.0f } }, ui.scale());
		if (atlas.fonts.empty())
			return false;

		const auto next = renderer.createTexture(atlas.image);
		if (!next.id)
			return false;

		renderer.destroyTexture(texture);
		texture = next;
		ui.setFontAtlas(atlas, texture);
		ui.setFont(atlas.fonts.front(), texture);
		return true;
	}

	void showDemoWindow(orbis::Context& ui)
	{
		static bool showProgress = true;
		static int value = 65;
		static int clicks = 0;
		static orbis::Color accent = ui.theme().colors.accent;

		if (!ui.beginWindow("orbis demo", { 48, 48, 360, 270 }))
			return;

		ui.pushPadding({ 14, 12 });
		ui.text("hello, world!");
		ui.toggle("show progress", showProgress);
		ui.sliderInt("value", value, 0, 100, "%");
		if (showProgress)
			ui.progressBar(value * 0.01f);

		if (ui.colorPicker("accent color", accent))
		{
			auto theme = ui.theme();
			theme.colors.accent = accent;
			ui.setTheme(theme);
		}
		ui.popPadding();
		ui.endWindow();
	}
}

int main()
{
	orbis::Win32Backend::enableDpiAwareness();
	const HWND window = createWindow();
	if (!window || !createDevice(window))
		return 1;

	orbis::Context ui;
	orbis::Win32Backend platform(ui, window);
	orbis::D3D11Backend renderer(device.Get(), deviceContext.Get());
	if (!renderer.valid())
		return 1;

	orbis::Texture fontTexture{};
	float fontScale = 0;
	platformBackend = &platform;
	ShowWindow(window, SW_SHOWDEFAULT);

	for (;;)
	{
		MSG message{};
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		{
			if (message.message == WM_QUIT)
				return static_cast<int>(message.wParam);
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}

		if (IsIconic(window))
		{
			WaitMessage();
			continue;
		}

		platform.newFrame();
		if (fontScale != ui.scale())
		{
			if (!loadFont(ui, renderer, fontTexture))
				return 1;
			fontScale = ui.scale();
		}

		ui.newFrame();
		showDemoWindow(ui);
		ui.render();

		const auto& canvas = ui.theme().colors.canvas;
		const float clearColor[] = { canvas.r, canvas.g, canvas.b, canvas.a };
		deviceContext->OMSetRenderTargets(1, renderTarget.GetAddressOf(), nullptr);
		deviceContext->ClearRenderTargetView(renderTarget.Get(), clearColor);
		renderer.drawFinalPass(ui.drawData());

		const HRESULT result = swapChain->Present(0, 0);
		if (FAILED(result))
			return 1;
		if (result == DXGI_STATUS_OCCLUDED)
			Sleep(50);
	}
}
