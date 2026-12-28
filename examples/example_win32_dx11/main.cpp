#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <d3d11.h>
#include <string>
#include <utility>
#include <wrl/client.h>
#include "../../orbis.h"
#include "lucide.h"
#include "../../backends/orbis_impl_win32.h"
#include "../../backends/orbis_impl_dx11.h"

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

	constexpr int kOverlayHotkeyId = 1;

	struct AppState
	{
		D3D11Context d3d;
		orbis::Win32Backend* platform = nullptr;
		bool overlay = false;
	};

	bool FileExists(const std::string& path)
	{
		const DWORD attributes = GetFileAttributesA(path.c_str());
		return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
	}

	std::string findIcon(const char* modulePath)
	{
		std::string directory(modulePath);
		for (int depth = 0; depth < 8; ++depth)
		{
			const std::size_t slash = directory.find_last_of('\\');
			if (slash == std::string::npos)
				break;

			directory.resize(slash);
			const std::string candidate = directory + "\\assets\\fonts\\lucide.ttf";
			if (FileExists(candidate))
				return candidate;
		}

		return "assets\\fonts\\lucide.ttf";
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

		auto* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
		if (state && state->platform && state->platform->handleMessage(message, wParam, lParam))
			return 0;

		switch (message)
		{
		case WM_SIZE:
			if (state && wParam != SIZE_MINIMIZED && !ResizeSwapChain(state->d3d, LOWORD(lParam), HIWORD(lParam)))
				PostQuitMessage(1);
			return 0;
		case WM_HOTKEY:
			if (state && static_cast<int>(wParam) == kOverlayHotkeyId && state->platform)
			{
				state->overlay = !state->overlay;
				state->platform->setOverlayMode(state->overlay);
			}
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
		windowClass.style = CS_DBLCLKS;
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
	orbis::Win32Backend::enableDpiAwareness();

	orbis::Context ui;
	AppState state{};

	HINSTANCE instance = GetModuleHandleW(nullptr);
	HWND window = CreateMainWindow(instance, &state);
	if (!window)
		return 1;

	orbis::Win32Backend platform(ui, window);
	state.platform = &platform;
	RegisterHotKey(window, kOverlayHotkeyId, MOD_NOREPEAT, VK_F1);

	if (!CreateD3D11Context(window, state.d3d) || !CreateRenderTargetView(state.d3d))
		return 1;

	orbis::D3D11Backend renderer(state.d3d.device.Get(), state.d3d.context.Get());
	if (!renderer.valid())
		return 1;

	char modulePath[MAX_PATH]{};
	GetModuleFileNameA(nullptr, modulePath, MAX_PATH);
	char* lastSlash = std::strrchr(modulePath, '\\');
	if (!lastSlash)
		return 1;

	std::memcpy(lastSlash + 1, "orbis.png", sizeof("orbis.png"));

	orbis::Image image = orbis::loadImage(modulePath);
	orbis::Texture texture = renderer.createTexture(image);
	if (texture.id == 0)
		return 1;

	std::string fontIconPath = findIcon(modulePath);

	std::vector<std::uint32_t> iconCodepoints = {
		lucide::kHouse,
		lucide::kPalette,
		lucide::kLayoutGrid,
		lucide::kLayers,
		lucide::kSettings,
		lucide::kSearch,
		lucide::kChevronDown
	};

	std::vector<orbis::FontSource> fontSources = {
		{ "C:\\Windows\\Fonts\\Verdana.ttf", 16.0f },
		{ fontIconPath.c_str(), 32.0f, iconCodepoints }
	};

	platform.newFrame();

	float atlasScale = ui.scale();
	orbis::FontAtlas fontAtlas = orbis::loadFontAtlas(fontSources, atlasScale);
	orbis::Texture fontAtlasTexture = renderer.createTexture(fontAtlas.image);
	if (fontAtlasTexture.id == 0 || fontAtlas.fonts.size() < 2)
		return 1;

	ui.setAtlas(fontAtlasTexture, fontAtlas.whiteUv);
	ui.setFont(fontAtlas.fonts[0], fontAtlasTexture);

	std::string iconText;
	for (std::uint32_t codepoint : iconCodepoints)
		orbis::appendUtf8(iconText, codepoint);

	ShowWindow(window, SW_SHOWDEFAULT);
	UpdateWindow(window);

	constexpr float clearColor[] = { 0.45f, 0.55f, 0.60f, 1.00f };

	orbis::Gradient rainbow{
		.topLeft = orbis::Color::hex(0xFF3B30),
		.topRight = orbis::Color::hex(0xFFCC00),
		.bottomRight = orbis::Color::hex(0x00C7FF),
		.bottomLeft = orbis::Color::hex(0x5856D6)
	};

	orbis::Gradient fade{
		.topLeft = orbis::Color::hex(0x7B8FCB, 1.0f),
		.topRight = orbis::Color::hex(0x7B8FCB, 0.0f),
		.bottomRight = orbis::Color::hex(0x7B8FCB, 0.0f),
		.bottomLeft = orbis::Color::hex(0x7B8FCB, 1.0f)
	};

	bool holdSpaceHandled = false;

	orbis::Theme theme{
		.colors = {
			.text = orbis::Color::hex(0xFFFFFF),
			.button = orbis::Color::hex(0x1E1E1E),
			.buttonHovered = orbis::Color::hex(0x2D2D2D),
			.buttonActive = orbis::Color::hex(0x4A4A4A),
			.accent = orbis::Color::hex(0x808080)
		},
		.rounding = { .frame = 6.0f }
	};
	ui.setTheme(theme);

	const orbis::Id popupOneId = ui.id("popup one");
	const orbis::Id popupTwoId = ui.id("popup two");

	int exitCode = 0;
	bool running = true;
	bool toggled = false;
	int stackClicks[3] = {};
	int lowScrollClicks = 0;
	float wheelTotal = 0.0f;
	float fps = 0.0f;
	int fpsFrames = 0;
	auto fpsLastTime = std::chrono::steady_clock::now();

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

		platform.newFrame();
		ui.newFrame();

		++fpsFrames;
		const auto fpsNow = std::chrono::steady_clock::now();
		const float fpsElapsed = std::chrono::duration<float>(fpsNow - fpsLastTime).count();
		if (fpsElapsed >= 0.5f)
		{
			fps = static_cast<float>(fpsFrames) / fpsElapsed;
			fpsFrames = 0;
			fpsLastTime = fpsNow;
		}

		if (ui.scale() != atlasScale)
		{
			orbis::FontAtlas newAtlas = orbis::loadFontAtlas(fontSources, ui.scale());
			orbis::Texture newTexture = renderer.createTexture(newAtlas.image);
			if (newTexture.id == 0 || newAtlas.fonts.size() < 2)
			{
				exitCode = 1;
				break;
			}

			renderer.destroyTexture(fontAtlasTexture);
			fontAtlas = std::move(newAtlas);
			fontAtlasTexture = newTexture;
			atlasScale = ui.scale();
			ui.setAtlas(fontAtlasTexture, fontAtlas.whiteUv);
			ui.setFont(fontAtlas.fonts[0], fontAtlasTexture);
		}

		const orbis::Vec2 mouse = ui.mousePosition();
		const bool hoverCaptureArea = mouse.x >= 100.0f && mouse.x <= 200.0f
			&& mouse.y >= 100.0f && mouse.y <= 200.0f;
		ui.setWantCaptureMouse(hoverCaptureArea);
		ui.setWantCaptureKeyboard(hoverCaptureArea);

		if (ui.keyDown(orbis::Key::space))
		{
			if (!holdSpaceHandled && ui.keyDownDuration(orbis::Key::space) >= 0.5f)
			{
				holdSpaceHandled = true;
				const orbis::KeyMods mods = ui.keyMods();
				std::printf("SPACE held >= 0.5s, mods: ctrl=%d shift=%d alt=%d super=%d\n",
					(mods & orbis::KeyMods::ctrl) != orbis::KeyMods::none,
					(mods & orbis::KeyMods::shift) != orbis::KeyMods::none,
					(mods & orbis::KeyMods::alt) != orbis::KeyMods::none,
					(mods & orbis::KeyMods::super) != orbis::KeyMods::none);
			}
		}
		else
		{
			holdSpaceHandled = false;
		}

		ui.fillRect({ 100.0f, 100.0f, 100.0f, 100.0f },
			hoverCaptureArea ? orbis::Color::hex(0xFF8800) : toggled ? orbis::Color::hex(0xFFFFFF) : orbis::Color::hex(0x00CC88));
		ui.strokeRect({ 224.0f, 100.0f, 100.0f, 100.0f }, orbis::Color::hex(0xFFFFFF), 3.0f);
		ui.fillCircle({ 398.0f, 150.0f }, 50.0f, orbis::Color::hex(0x00CC88));
		ui.strokeCircle({ 522.0f, 150.0f }, 50.0f, orbis::Color::hex(0xFFFFFF), 3.0f);

		ui.fillRect({ 100.0f, 224.0f, 160.0f, 100.0f }, orbis::Color::hex(0x00CC88), 20.0f);
		ui.strokeRect({ 284.0f, 224.0f, 160.0f, 100.0f }, orbis::Color::hex(0xFFFFFF), 4.0f, 20.0f);
		ui.fillRect({ 468.0f, 224.0f, 180.0f, 100.0f }, rainbow, 24.0f);

		ui.fillRect({ 100.0f, 348.0f, 180.0f, 100.0f }, fade, 24.0f);
		ui.image({ 680.0f, 224.0f, 128.0f, 128.0f }, texture);
		ui.image({ 830.0f, 224.0f, 128.0f, 128.0f }, texture, orbis::Color::hex(0x66CCFF, 0.75f));
		ui.line({ 304.0f, 398.0f }, { 528.0f, 398.0f }, orbis::Color::hex(0xFF0000), 2.0f);

		orbis::Font& bodyFont = fontAtlas.fonts[0];
		orbis::Font& iconFont = fontAtlas.fonts[1];
		ui.text({ 108.0f, 484.0f }, "orbis text rendering", bodyFont, fontAtlasTexture, orbis::Color::hex(0xFFFFFF));
		ui.text({ 100.0f, 524.0f }, iconText, iconFont, fontAtlasTexture, orbis::Color::hex(0xFFFFFF));

		char mouseText[64]{};
		std::snprintf(mouseText, sizeof(mouseText), "mouse: %.0f, %.0f", mouse.x, mouse.y);
		ui.text({ 100.0f, 584.0f }, mouseText, bodyFont, fontAtlasTexture, orbis::Color::hex(0xFFFFFF));

		orbis::Color white = orbis::Color::hex(0xFFFFFF);
		orbis::Color gray = orbis::Color::hex(0x808080);

		char fpsText[64]{};
		std::snprintf(fpsText, sizeof(fpsText), "fps: %.1f", fps);
		ui.text({ 100.0f, 20.0f }, fpsText, bodyFont, fontAtlasTexture, white);

		ui.fillRect({ 100.0f, 616.0f, 32.0f, 32.0f }, ui.mouseButtonDown(orbis::MouseButton::left) ? gray : white, 3.0f);
		ui.fillRect({ 140.0f, 616.0f, 32.0f, 32.0f }, ui.mouseButtonDown(orbis::MouseButton::middle) ? gray : white, 3.0f);
		ui.fillRect({ 180.0f, 616.0f, 32.0f, 32.0f }, ui.mouseButtonDown(orbis::MouseButton::right) ? gray : white, 3.0f);

		wheelTotal += ui.mouseWheel();
		char wheelText[64]{};
		std::snprintf(wheelText, sizeof(wheelText), "wheel: %.2f", wheelTotal);
		ui.text({ 100.0f, 660.0f }, wheelText, bodyFont, fontAtlasTexture, white);

		char infoText[128]{};
		std::snprintf(infoText, sizeof(infoText), "overlay:%d captureM:%d captureK:%d mods:%d", state.overlay ? 1 : 0, ui.wantCaptureMouse() ? 1 : 0, ui.wantCaptureKeyboard() ? 1 : 0, static_cast<int>(ui.keyMods()));
		ui.text({ 100.0f, 700.0f }, infoText, bodyFont, fontAtlasTexture, orbis::Color::hex(0xFFCC00));

		ui.pushId("test scope");
		orbis::Id scoped = ui.id("button");
		ui.popId();
		orbis::Id root = ui.id("button");

		char idText[128]{};
		std::snprintf(idText, sizeof(idText), "id scoped:%llu root:%llu diff:%d", static_cast<unsigned long long>(scoped), static_cast<unsigned long long>(root), scoped != root ? 1 : 0);
		ui.text({ 100.0f, 736.0f }, idText, bodyFont, fontAtlasTexture, orbis::Color::hex(0xFFCC00));

		if (ui.button({ 680.0f, 480.0f, 140.0f, 36.0f }, "toggle", bodyFont, fontAtlasTexture, theme))
			toggled = !toggled;

		if (ui.beginWindow("home", { 1000.0f, 100.0f, 320.0f, 400.0f }))
		{
			if (ui.beginColumns(2))
			{
				if (ui.beginChild("left", orbis::Vec2{ 0.0f, 120.0f }))
				{
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button 1");
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button 2");
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button 3");
					const orbis::Vec2 cursorBefore = ui.cursorPosition();
					ui.backgroundDrawList().fillRect({ 350.0f, 540.0f, 150.0f, 50.0f }, orbis::Color::hex(0xFF00FF));
					ui.foregroundDrawList().fillRect({ 520.0f, 560.0f, 200.0f, 50.0f }, orbis::Color::hex(0x00FFFF));
					if (!(ui.cursorPosition() == cursorBefore))
						std::printf("draw list changed cursor\n");
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button 4");
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button 5");
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button 6");
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button 7");
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button 8");
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button 9");
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button 10");
					ui.endChild();
				}
				ui.nextColumn();
				if (ui.beginChild("right", orbis::Vec2{ 0.0f, 120.0f }))
				{
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, "reset");
					ui.endChild();
				}
				ui.endColumns();
			}
			ui.pushAlignment(orbis::Align::center);
			ui.button(orbis::Vec2{ 100.0f, 30.0f }, "center test");
			ui.pushAlignment(orbis::Align::right);
			ui.button(orbis::Vec2{ 100.0f, 30.0f }, "right side test");
			ui.popAlignment();
			ui.popAlignment();
			ui.pushAlignment(orbis::Align::right);
			if (ui.button(orbis::Vec2{ 130.0f, 30.0f }, "open popup"))
				ui.openPopup(popupOneId);
			ui.popAlignment();
			if (ui.beginPopup(popupOneId, orbis::Vec2{ 230.0f, 120.0f }))
			{
				if (ui.button(orbis::Vec2{ 170.0f, 30.0f }, "open second"))
					ui.openPopup(popupTwoId);
				if (ui.button(orbis::Vec2{ 170.0f, 30.0f }, "close current"))
					ui.closeCurrentPopup();
				ui.endPopup();
			}
			if (ui.beginPopup(popupTwoId, orbis::Vec2{ 210.0f, 100.0f }))
			{
				if (ui.button(orbis::Vec2{ 160.0f, 30.0f }, "close second"))
					ui.closeCurrentPopup();
				ui.endPopup();
			}
			ui.endWindow();
		}

		const char* stackTitles[] = { "a", "b", "c" };
		const orbis::Rect stackRects[] = {
			{ 380.0f, 470.0f, 200.0f, 130.0f },
			{ 435.0f, 505.0f, 200.0f, 130.0f },
			{ 490.0f, 540.0f, 200.0f, 130.0f }
		};
		for (int i = 0; i < 3; ++i)
		{
			if (ui.beginWindow(stackTitles[i], stackRects[i]))
			{
				if (ui.button(orbis::Vec2{ 100.0f, 30.0f }, "button"))
					++stackClicks[i];
				char stackText[64]{};
				std::snprintf(stackText, sizeof(stackText), "%s clicks:%d",
					ui.isWindowFocused() ? "focused" : "unfocused", stackClicks[i]);
				ui.text(ui.cursorPosition(), stackText, bodyFont, fontAtlasTexture, white);
				ui.endWindow();
			}
		}

		if (ui.beginWindow("scroll low", { 720.0f, 25.0f, 240.0f, 190.0f }))
		{
			if (ui.beginChild("low content", orbis::Vec2{ 0.0f, 105.0f }))
			{
				for (int i = 0; i < 4; ++i)
				{
					char label[16]{};
					std::snprintf(label, sizeof(label), "low %d", i + 1);
					if (ui.button(orbis::Vec2{ 100.0f, 30.0f }, label))
						++lowScrollClicks;
				}
				ui.endChild();
			}
			char lowText[64]{};
			std::snprintf(lowText, sizeof(lowText), "low clicks:%d", lowScrollClicks);
			ui.text(ui.cursorPosition(), lowText, bodyFont, fontAtlasTexture, white);
			ui.endWindow();
		}
		if (ui.beginWindow("scroll top", { 750.0f, 60.0f, 170.0f, 115.0f }))
		{
			if (ui.beginChild("top content", orbis::Vec2{ 0.0f, 60.0f }))
			{
				for (int i = 0; i < 3; ++i)
				{
					char label[16]{};
					std::snprintf(label, sizeof(label), "top %d", i + 1);
					ui.button(orbis::Vec2{ 100.0f, 30.0f }, label);
				}
				ui.endChild();
			}
			ui.endWindow();
		}

		ui.pushLayer(orbis::Layer::foreground);
		ui.fillRect({ 880.0f, 680.0f, 90.0f, 90.0f }, orbis::Color::hex(0xCC3333));
		ui.popLayer();
		ui.pushLayer(orbis::Layer::popup);
		ui.fillRect({ 820.0f, 620.0f, 90.0f, 90.0f }, orbis::Color::hex(0xCC8833));
		ui.popLayer();
		ui.pushLayer(orbis::Layer::background);
		ui.fillRect({ 760.0f, 560.0f, 90.0f, 90.0f }, orbis::Color::hex(0x3366CC));
		ui.popLayer();
		ui.pushLayer(orbis::Layer::overlay);
		ui.fillRect({ 850.0f, 650.0f, 90.0f, 90.0f }, orbis::Color::hex(0x9944CC));
		ui.popLayer();
		ui.pushLayer(orbis::Layer::window);
		ui.fillRect({ 790.0f, 590.0f, 90.0f, 90.0f }, orbis::Color::hex(0x33AA55));
		ui.popLayer();

		ui.pushZ(2);
		ui.fillRect({ 1120.0f, 560.0f, 80.0f, 80.0f }, orbis::Color::hex(0xCC3333));
		ui.popZ();
		ui.pushZ(0);
		ui.fillRect({ 1030.0f, 470.0f, 80.0f, 80.0f }, orbis::Color::hex(0x33AA55));
		ui.popZ();
		ui.pushZ(1);
		ui.fillRect({ 1060.0f, 500.0f, 80.0f, 80.0f }, orbis::Color::hex(0x3366CC));
		ui.popZ();
		ui.pushZ(1);
		ui.fillRect({ 1090.0f, 530.0f, 80.0f, 80.0f }, orbis::Color::hex(0xCCCC33));
		ui.popZ();

		ui.pushLayer(orbis::Layer::background);
		ui.pushZ(100);
		ui.fillRect({ 1050.0f, 500.0f, 120.0f, 120.0f }, orbis::Color::hex(0x00CCCC));
		ui.popZ();
		ui.popLayer();

		ui.pushClipRect({ 720.0f, 400.0f, 80.0f, 60.0f });
		ui.pushLayer(orbis::Layer::popup);
		ui.fillRect({ 700.0f, 390.0f, 120.0f, 30.0f }, orbis::Color::hex(0x00AAFF));
		ui.popLayer();
		ui.fillRect({ 740.0f, 430.0f, 100.0f, 50.0f }, orbis::Color::hex(0xFFAA00));
		ui.popClipRect();

		ui.render();

		state.d3d.context->OMSetRenderTargets(1, state.d3d.renderTargetView.GetAddressOf(), nullptr);
		state.d3d.context->ClearRenderTargetView(state.d3d.renderTargetView.Get(), clearColor);
		renderer.draw(ui.drawData());


		if (FAILED(state.d3d.swapChain->Present(0, 0)))
		{
			exitCode = 1;
			break;
		}
	}

	UnregisterHotKey(window, kOverlayHotkeyId);
	return exitCode;
}