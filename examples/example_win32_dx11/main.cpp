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
}

int main()
{
	HINSTANCE instance = GetModuleHandleW(nullptr);
	HWND window = CreateMainWindow(instance);
	if (!window)
		return 1;

	D3D11Context d3d{};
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
		d3d.swapChain->Present(1, 0);
	}

	return exitCode;
}