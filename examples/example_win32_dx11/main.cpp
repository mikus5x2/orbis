#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#pragma comment(lib, "d3d11.lib")

using Microsoft::WRL::ComPtr;

namespace
{
	struct D3D11Context
	{
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		ComPtr<IDXGISwapChain> swapChain;
		ComPtr<ID3D11RenderTargetView> renderTargetView;
	};

	bool CreateRenderTargetView(D3D11Context& context)
	{
		ComPtr<ID3D11Texture2D> backBuffer;
		if (FAILED(context.swapChain->GetBuffer(0, IID_PPV_ARGS(backBuffer.ReleaseAndGetAddressOf()))))
			return false;

		return SUCCEEDED(context.device->CreateRenderTargetView(
			backBuffer.Get(),
			nullptr,
			context.renderTargetView.ReleaseAndGetAddressOf()));
	}

	bool ResizeSwapChain(D3D11Context& context, UINT width, UINT height)
	{
		if (!context.swapChain || width == 0 || height == 0)
			return true;

		context.context->OMSetRenderTargets(0, nullptr, nullptr);
		context.renderTargetView.Reset();

		if (FAILED(context.swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0)))
			return false;

		return CreateRenderTargetView(context);
	}

	LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
	{
		if (message == WM_NCCREATE)
		{
			const auto* createStruct = reinterpret_cast<const CREATESTRUCTW*>(lParam);
			SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(createStruct->lpCreateParams));
		}

		auto* d3d = reinterpret_cast<D3D11Context*>(GetWindowLongPtrW(window, GWLP_USERDATA));

		switch (message)
		{
		case WM_SIZE:
			if (d3d && wParam != SIZE_MINIMIZED && !ResizeSwapChain(*d3d, LOWORD(lParam), HIWORD(lParam)))
				PostQuitMessage(1);
			return 0;
		case WM_DESTROY:
			PostQuitMessage(0);
			return 0;
		default:
			return DefWindowProcW(window, message, wParam, lParam);
		}
	}

	HWND CreateMainWindow(HINSTANCE instance, void* userData)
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
			userData);
	}

	bool CreateD3D11Context(HWND window, D3D11Context& outContext)
	{
		DXGI_SWAP_CHAIN_DESC swapChainDesc{};
		swapChainDesc.BufferCount = 2;
		swapChainDesc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		swapChainDesc.OutputWindow = window;
		swapChainDesc.SampleDesc.Count = 1;
		swapChainDesc.Windowed = TRUE;
		swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

		const D3D_FEATURE_LEVEL featureLevels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
		D3D_FEATURE_LEVEL featureLevel{};

		auto create = [&](UINT flags)
			{
				return D3D11CreateDeviceAndSwapChain(
					nullptr,
					D3D_DRIVER_TYPE_HARDWARE,
					nullptr,
					flags,
					featureLevels,
					_countof(featureLevels),
					D3D11_SDK_VERSION,
					&swapChainDesc,
					outContext.swapChain.ReleaseAndGetAddressOf(),
					outContext.device.ReleaseAndGetAddressOf(),
					&featureLevel,
					outContext.context.ReleaseAndGetAddressOf());
			};

#ifdef _DEBUG
		HRESULT result = create(D3D11_CREATE_DEVICE_DEBUG);
		if (FAILED(result))
			result = create(0);
#else
		HRESULT result = create(0);
#endif
		return SUCCEEDED(result);
	}
}

int main()
{
	D3D11Context d3d{};
	HINSTANCE instance = GetModuleHandleW(nullptr);
	HWND window = CreateMainWindow(instance, &d3d);
	if (!window)
		return 1;

	if (!CreateD3D11Context(window, d3d) || !CreateRenderTargetView(d3d))
		return 1;

	ShowWindow(window, SW_SHOWDEFAULT);
	UpdateWindow(window);

	constexpr float clearColor[] = { 0.45f, 0.55f, 0.60f, 1.00f };
	int exitCode = 0;
	bool running = true;

	while (running)
	{
		MSG message{};
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		{
			if (message.message == WM_QUIT)
			{
				exitCode = static_cast<int>(message.wParam);
				running = false;
				break;
			}

			TranslateMessage(&message);
			DispatchMessageW(&message);
		}

		if (!running)
			break;

		d3d.context->OMSetRenderTargets(1, d3d.renderTargetView.GetAddressOf(), nullptr);
		d3d.context->ClearRenderTargetView(d3d.renderTargetView.Get(), clearColor);

		if (FAILED(d3d.swapChain->Present(1, 0)))
		{
			exitCode = 1;
			break;
		}
	}

	return exitCode;
}