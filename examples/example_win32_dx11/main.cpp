#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <d3d11.h>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>
#include <wrl/client.h>
#include "../../orbis.h"
#include "lucide.h"
#include "../../backends/orbis_impl_win32.h"
#include "../../backends/orbis_impl_dx11.h"
#include "../../backends/orbis_gpu_timer_dx11.h"

#pragma comment(lib, "d3d11.lib")

using Microsoft::WRL::ComPtr;

namespace
{
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> deviceContext;
	ComPtr<IDXGISwapChain> swapChain;
	ComPtr<ID3D11RenderTargetView> renderTarget;
	orbis::Win32Backend* platformBackend = nullptr;
	bool showFrameStats = false;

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

	void updateFramePacing(ComPtr<IDXGIOutput>& pacedOutput, double fps)
	{
		ComPtr<IDXGIOutput> output;
		DXGI_OUTPUT_DESC desc{};
		DEVMODEW mode{};
		mode.dmSize = sizeof(mode);
		if (FAILED(swapChain->GetContainingOutput(&output)) || FAILED(output->GetDesc(&desc)) ||
			!EnumDisplaySettingsW(desc.DeviceName, ENUM_CURRENT_SETTINGS, &mode) || mode.dmDisplayFrequency <= 1)
		{
			pacedOutput.Reset();
			return;
		}

		const double hz = mode.dmDisplayFrequency;
		DXGI_OUTPUT_DESC previous{};
		if (pacedOutput && (FAILED(pacedOutput->GetDesc(&previous)) || previous.Monitor != desc.Monitor || fps < hz * 0.8))
			pacedOutput.Reset();
		if (!pacedOutput && fps > hz * 1.05)
			pacedOutput = std::move(output);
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

	std::string findIconFont()
	{
		wchar_t modulePath[MAX_PATH]{};
		GetModuleFileNameW(nullptr, modulePath, MAX_PATH);

		std::filesystem::path directory = std::filesystem::path(modulePath).parent_path();
		for (int depth = 0; depth < 8; ++depth)
		{
			const std::filesystem::path candidate = directory / "assets" / "fonts" / "lucide.ttf";
			if (std::filesystem::exists(candidate))
				return candidate.string();
			directory = directory.parent_path();
		}

		return "assets\\fonts\\lucide.ttf";
	}

	void showDemoWindow(orbis::Context& ui, orbis::Theme& theme)
	{
		static std::string profile;
		static int page = 0;
		static int tab = 0;
		static int clicks = 0;
		static int quality = 2;
		static int opacity = 50;
		static float spacing = theme.spacing.itemSpacing.y;
		static bool showCounter = true;
		static orbis::KeyBinding counterKey;
		const bool holdMode = counterKey.enabled && counterKey.key != orbis::Key::none &&
			counterKey.mode == orbis::BindMode::hold;
		const bool shortcut = ui.bindingActive(counterKey);
		if (shortcut && counterKey.mode == orbis::BindMode::toggle)
			showCounter = !showCounter;
		static bool allowNegative = false;

		if (!ui.beginWindow("orbis d3d11", { 60.0f, 60.0f, 440.0f, 360.0f }))
			return;

		ui.beginHorizontal();
		ui.sidebar("pages", page, { lucide::kHouse, lucide::kPalette, lucide::kSettings });
		ui.pushStyle(&orbis::Theme::Spacing::itemSpacing, { theme.spacing.itemSpacing.x, spacing });
		ui.pushPadding(ui.theme().spacing.pagePadding);
		ui.pushId(page);
		if (page == 0)
		{
			ui.tabs("sections", tab, { "overview", "counter" });
			if (tab == 0)
			{
				ui.beginSection("profile", lucide::kUser);
				ui.beginSettingRow("name", 180.0f);
				ui.inputText("profile", profile, "profile name");
				ui.endSettingRow();
				ui.endSection();

				ui.beginSection("preferences", lucide::kSettings);
				if (holdMode)
				{
					ui.beginSettingRow("show counter", theme.sizing.controlWidth, theme.sizing.rowHeight);
					ui.label(shortcut ? "on" : "off");
					ui.endSettingRow();
					ui.tooltip("show counter", "hold the shortcut assigned on the counter tab to show the counter.", lucide::kSearch);
				}
				else
				{
					ui.checkbox("show counter", showCounter, lucide::kEye);
					ui.tooltip("show counter", "display the current value on the counter tab. right-click for more options.", lucide::kSearch);
					switch (ui.contextMenu("counter actions", { "open counter", "reset counter", "toggle visibility" }))
					{
					case 0: tab = 1; break;
					case 1: clicks = 0; break;
					case 2: showCounter = !showCounter; break;
					}
				}
				ui.toggle("allow negative values", allowNegative, lucide::kCircleMinus);
				ui.sliderInt("opacity", opacity, 0, 100, "%");
				ui.tooltip("opacity", "drag to adjust the percentage. right-click to restore the default.", lucide::kSearch);
				const int action = ui.contextMenu("opacity actions", { "reset to 50%", "set to 100%" });
				if (action >= 0)
					opacity = action == 0 ? 50 : 100;
				ui.combo("quality", quality, { "low", "medium", "high", "ultra" });
				ui.endSection();
			}
			else
			{
				ui.beginSection("counter", lucide::kLayers);
				ui.beginHorizontal();
				if (ui.iconButton("decrement", lucide::kMinus) && (allowNegative || clicks > 0))
					--clicks;
				if (ui.iconButton("increment", lucide::kPlus))
					++clicks;
				ui.separator();
				if (ui.button("reset"))
					clicks = 0;
				ui.endHorizontal();

				ui.separator();
				ui.keyBind("show counter", counterKey);
				ui.tooltip("counter shortcut", "click to record a key or right-click for binding settings.", lucide::kSearch);
				if (holdMode ? shortcut : showCounter)
				{
					char label[32]{};
					std::snprintf(label, sizeof(label), "%d", clicks);
					if (clicks >= 10)
						ui.pushColor(&orbis::Theme::Colors::text, ui.theme().colors.accent);
					ui.label("counter", label);
					if (clicks >= 10)
						ui.popColor();
					constexpr std::string_view goal = "goal: 10 clicks";
					const float target = std::clamp(clicks / 10.0f, 0.0f, 1.0f);
					auto& progress = ui.animationState(ui.id(goal), { .value = target });
					progress.value = std::abs(target - progress.value) < 0.0001f ? target
						: ui.interpolate(progress.value, target);
					ui.progressBar(goal, progress.value);
				}
				ui.endSection();
			}
		}
		else if (page == 1)
		{
			static bool customText = false;
			static auto textColor = theme.colors.text;
			static int appearanceTab = 0;
			ui.tabs("appearance", appearanceTab, { "colours", "layout", "glass" });
			if (appearanceTab == 0)
			{
				ui.beginSection("colours", lucide::kPalette);
				bool changed = ui.colorPicker("accent color", theme.colors.accent);
				changed |= ui.toggle("custom text", customText, textColor, lucide::kType);
				if (changed)
				{
					theme.colors.text = customText ? textColor : orbis::Theme::Colors{}.text;
					ui.setTheme(theme);
				}
				ui.endSection();
			}
			else if (appearanceTab == 1)
			{
				ui.beginSection("layout", lucide::kLayoutGrid);
				ui.sliderInt("opacity", opacity, 0, 100, "%");
				ui.sliderFloat("spacing", spacing, 0.0f, 16.0f, " px", 1);
				bool changed = ui.toggle("animations", theme.motion.enabled, lucide::kToggleLeft);
				changed |= ui.sliderFloat("animation speed", theme.motion.speed, 0.25f, 2.0f, "x", 2);
				changed |= ui.toggle("soft shadows", theme.shadows.enabled, lucide::kLayers);
				changed |= ui.toggle("accent glow", theme.glow.enabled, lucide::kPalette);
				if (changed)
					ui.setTheme(theme);
				ui.endSection();
			}
			else
			{
				ui.pushStyle(&orbis::Theme::Spacing::itemSpacing, { theme.spacing.itemSpacing.x, spacing / 3.0f });
				ui.beginSection("glass", lucide::kLayers);
				static int tint = 0;
				constexpr orbis::Color tints[]{ orbis::Theme::Colors{}.glass,
					orbis::Color::hex(0x232B3B), orbis::Color::hex(0x101014) };
				bool changed = ui.combo("tint", tint, { "graphite", "slate", "ink" });
				if (changed)
					theme.colors.glass = tints[tint];
				changed |= ui.toggle("glass popups", theme.glassPopups, lucide::kLayers);
				changed |= ui.toggle("glass tooltips", theme.glassTooltips, lucide::kSearch);
				ui.tooltip("glass tooltips", "use the same tint and blur as glass popups.", lucide::kSearch);
				changed |= ui.toggle("glass inputs", theme.glassInputs, lucide::kType);
				changed |= ui.toggle("satin switches", theme.liquidToggles, lucide::kToggleLeft);
				int glassOpacity = static_cast<int>(theme.glass.opacity * 100 + 0.5f);
				if (ui.sliderInt("opacity", glassOpacity, 30, 100, "%"))
				{
					theme.glass.opacity = glassOpacity * 0.01f;
					changed = true;
				}
				changed |= ui.inputFloat("blur (px)", theme.glass.blur, 0.0f, 5.0f, 0.1f, 1);
				changed |= ui.inputFloat("refraction (px)", theme.glass.refraction, 0.0f, 8.0f, 0.1f, 1);
				ui.endSection();
				ui.popStyle();
				if (changed)
					ui.setTheme(theme);
			}
		}
		else
		{
			ui.beginSection("settings", lucide::kSettings);
			ui.beginSettingRow("renderer", theme.sizing.controlWidth, ui.lineHeight());
			ui.label("d3d11");
			ui.endSettingRow();
			ui.toggle("frame statistics", showFrameStats, lucide::kLayers);
			ui.separator("display");
			ui.inputInt("opacity", opacity, 0, 100);
			ui.inputFloat("spacing", spacing, 0.0f, 16.0f, 0.5f, 1);
			ui.combo("quality", quality, { "low", "medium", "high", "ultra" });
			ui.toggle("allow negative values", allowNegative, lucide::kCircleMinus);
			ui.endSection();
		}
		if (!allowNegative && clicks < 0)
			clicks = 0;
		ui.popId();
		ui.popPadding();
		ui.popStyle();
		ui.endHorizontal();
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

	platformBackend = &platform;

	const std::string iconPath = findIconFont();
	const std::vector<std::uint32_t> icons = {
		lucide::kUser,
		lucide::kEye,
		lucide::kCircleMinus,
		lucide::kType,
		lucide::kMinus,
		lucide::kPlus,
		lucide::kRotateCcw,
		lucide::kHouse,
		lucide::kPalette,
		lucide::kLayoutGrid,
		lucide::kLayers,
		lucide::kSettings,
		lucide::kKeyboard,
		lucide::kToggleLeft,
		lucide::kPower,
		lucide::kCopy,
		lucide::kTrash2,
		lucide::kSearch,
		lucide::kChevronDown
	};
	const std::vector<orbis::FontSource> fontSources = {
		{ "C:\\Windows\\Fonts\\Verdana.ttf", 16.0f },
		{ iconPath.c_str(), 18.0f, icons }
	};

	orbis::FontAtlas atlas;
	orbis::Texture atlasTexture{};
	float atlasScale = 0.0f;

	orbis::Theme theme{
		.icons = { lucide::kKeyboard, lucide::kToggleLeft, lucide::kPower, lucide::kCopy,
			lucide::kRotateCcw, lucide::kTrash2 },
		.glassPopups = true,
		.liquidToggles = true,
		.glassTooltips = true,
		.glassInputs = true
	};
	ui.setTheme(theme);

	ShowWindow(window, SW_SHOWDEFAULT);
	UpdateWindow(window);

	bool running = true;
	using Clock = std::chrono::steady_clock;
	auto sampleStart = Clock::now();
	unsigned frames = 0;
	char fpsLabel[24] = "-- fps";
	char statsLabel[256]{};
	Clock::duration uiTime{}, submitTime{};
	unsigned measuredFrames = 0;
	orbis::FrameStats stats;
	orbis::D3D11GpuTimer gpuTimer;
	double gpuTime = 0;
	unsigned gpuSamples = 0;
	auto resetStats = [&]
	{
		statsLabel[0] = 0;
		measuredFrames = gpuSamples = 0;
		uiTime = submitTime = {};
		gpuTime = 0;
		gpuTimer = {};
	};
	constexpr UINT syncInterval = 1;
	ComPtr<IDXGIOutput> pacedOutput;

	while (running)
	{
		MSG message{};
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
		{
			TranslateMessage(&message);
			DispatchMessageW(&message);
			if (message.message == WM_QUIT)
				running = false;
		}

		if (!running)
			break;

		if (IsIconic(window))
		{
			Sleep(10);
			if (measuredFrames || statsLabel[0])
				resetStats();
			frames = 0;
			sampleStart = Clock::now();
			continue;
		}

		if (pacedOutput && FAILED(pacedOutput->WaitForVBlank()))
			pacedOutput.Reset();

		platform.newFrame();

		if (ui.scale() != atlasScale)
		{
			orbis::FontAtlas newAtlas = orbis::loadFontAtlas(fontSources, ui.scale());
			const orbis::Texture newTexture = renderer.createTexture(newAtlas.image);
			if (newTexture.id == 0 || newAtlas.fonts.size() < 2)
				break;

			if (atlasTexture.id != 0)
				renderer.destroyTexture(atlasTexture);

			atlas = std::move(newAtlas);
			atlasTexture = newTexture;
			atlasScale = ui.scale();
			ui.setFontAtlas(atlas, atlasTexture);
			ui.setFont(atlas.fonts[0], atlasTexture);
			ui.setIconFont(atlas.fonts[1], atlasTexture);
		}

		const bool measure = showFrameStats;
		const auto uiStart = measure ? Clock::now() : Clock::time_point{};
		ui.newFrame();
		ui.text({ 12.0f, 12.0f }, fpsLabel, atlas.fonts[0], atlasTexture, theme.colors.accent);
		if (measure && statsLabel[0])
			ui.text({ 100.0f, 12.0f }, statsLabel, atlas.fonts[0], atlasTexture, theme.colors.text);
		showDemoWindow(ui, theme);
		ui.render();
		if (measure)
			uiTime += Clock::now() - uiStart;

		deviceContext->OMSetRenderTargets(1, renderTarget.GetAddressOf(), nullptr);
		const auto& canvas = theme.colors.canvas;
		const float clearColor[] = { canvas.r, canvas.g, canvas.b, canvas.a };
		deviceContext->ClearRenderTargetView(renderTarget.Get(), clearColor);
		if (measure)
		{
			renderer.beginFrameStats();
			double elapsedUs;
			if (gpuTimer.poll(deviceContext.Get(), elapsedUs))
			{
				gpuTime += elapsedUs;
				++gpuSamples;
			}
			if (measuredFrames % 8 == 0)
				gpuTimer.begin(deviceContext.Get());
		}
		const auto submitStart = measure ? Clock::now() : Clock::time_point{};
		renderer.drawFinalPass(ui.drawData());
		if (measure)
		{
			submitTime += Clock::now() - submitStart;
			gpuTimer.end(deviceContext.Get());
			stats = renderer.endFrameStats();
			++measuredFrames;
		}

		const HRESULT presented = swapChain->Present(syncInterval, 0);
		if (FAILED(presented))
			break;
		if (measure && (!showFrameStats || presented == DXGI_STATUS_OCCLUDED))
			resetStats();
		if (presented == DXGI_STATUS_OCCLUDED)
		{
			Sleep(50);
			frames = 0;
			sampleStart = Clock::now();
			continue;
		}

		++frames;
		const auto now = Clock::now();
		const auto elapsed = now - sampleStart;
		if (elapsed >= std::chrono::milliseconds(500))
		{
			const double fps = frames / std::chrono::duration<double>(elapsed).count();
			std::snprintf(fpsLabel, sizeof(fpsLabel), "%.0f fps", fps);
			if (measuredFrames)
			{
				const double uiUs = std::chrono::duration<double, std::micro>(uiTime).count() / measuredFrames;
				const double submitUs = std::chrono::duration<double, std::micro>(submitTime).count() / measuredFrames;
				char gpuLabel[32] = "n/a";
				if (gpuSamples)
					std::snprintf(gpuLabel, sizeof(gpuLabel), "%.1f us", gpuTime / gpuSamples);
				std::snprintf(statsLabel, sizeof(statsLabel),
					"%.2f ms/frame   |   cpu  %.1f us ui  /  %.1f us submit   |   gpu  %s   |   %zu draws\n"
					"%zu vertices   |   %zu indices   |   %zu commands   |   %.1f KiB   |   %zu copies (%llu px)",
					1000.0 / fps, uiUs, submitUs, gpuLabel, stats.drawCalls, stats.vertices, stats.indices,
					stats.commands, stats.uploadBytes / 1024.0, stats.backdropCopies,
					static_cast<unsigned long long>(stats.backdropPixels));
				measuredFrames = gpuSamples = 0;
				gpuTime = 0;
				uiTime = submitTime = {};
			}
			if (syncInterval != 0)
				updateFramePacing(pacedOutput, fps);
			frames = 0;
			sampleStart = now;
		}
	}

	platformBackend = nullptr;
	return 0;
}
