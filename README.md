# Orbis

A C++20 immediate-mode UI framework for Windows and Direct3D 11. Build interfaces with standard controls, draw custom shapes and text, or add glass and blur to individual surfaces.

[Getting started](docs/API.md#getting-started) · [Widgets](docs/API.md#widgets) · [Glass and blur](docs/API.md#glass-and-blur) · [Public API](docs/API.md) · [Example](examples/example_win32_dx11/main.cpp)

![Orbis demo showing a toggle, percentage slider, progress bar and accent color picker](docs/demo.png)

## Run the demo

Open [examples/examples.slnx](examples/examples.slnx) in Visual Studio with the **Desktop development with C++** workload, MSVC v145 and a Windows SDK. Select **Release | x64** and press **Ctrl+F5**.

Drag the slider to update the progress bar. Click the color swatch to change the accent.

## Write a window

Keep your values between frames and call this function after `ui.newFrame()` and before `ui.render()`.

```cpp
void showSettings(orbis::Context& ui)
{
    static bool enabled = true;
    static int volume = 65;

    if (!ui.beginWindow("audio", { 48, 48, 320, 180 }))
        return;

    ui.toggle("sound", enabled);
    ui.sliderInt("volume", volume, 0, 100, "%");
    if (enabled)
        ui.progressBar(volume * 0.01f);

    ui.endWindow();
}
```

## Enable glass

Apply the theme once after creating the context. Each switch is independent and off by default.

```cpp
auto theme = ui.theme();
theme.glassInputs = true;
theme.glassPopups = true;
theme.glassTooltips = true;
theme.liquidToggles = true;
ui.setTheme(theme);
```

In the demo, open the accent picker to see the popup material. For a custom panel, see [glass settings and render target requirements](docs/API.md#glass-and-blur).

## Integrate Orbis

Compile the [core](orbis.h) and the [Win32](backends/orbis_impl_win32.h) and [D3D11](backends/orbis_impl_dx11.h) backends alongside your application. The [integration guide](docs/API.md#getting-started) covers source files, fonts, input and rendering.

Orbis includes [stb](third_party/stb) for fonts and images. The optional [Lucide icon font](examples/example_win32_dx11/assets/fonts/README.md) ships with its [license](examples/example_win32_dx11/assets/fonts/LICENSE).
