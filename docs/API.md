# Orbis public API

[Quick start](../README.md) · [Widgets](#widgets) · [Layout](#layout) · [Input](#input) · [Styling](#styling) · [Drawing](#drawing) · [Glass and blur](#glass-and-blur) · [DX11 rendering](#dx11-rendering) · [Frame statistics](#frame-statistics)

See [orbis.h](../orbis.h) for exact overloads and defaults. The [Win32 example](../examples/example_win32_dx11/main.cpp) includes device creation, message dispatch, DPI changes, resize handling and presentation.

## Getting started

Use C++20 and the Windows SDK. Add these files to your build and keep the repository's relative include paths intact.

| Component | Compile |
| --- | --- |
| Context, widgets and geometry | `orbis.cpp`, `orbis_draw.cpp` |
| Font atlases and images | `orbis_font.cpp`, `orbis_image.cpp` |
| Platform and renderer | `backends/orbis_impl_win32.cpp`, `backends/orbis_impl_dx11.cpp` |

Keep [third_party/stb](../third_party/stb) available. Orbis supplies the stb implementations. Link `d3d11.lib` and `d3dcompiler.lib` if your toolchain ignores MSVC link pragmas.

### Setup

Call `orbis::Win32Backend::enableDpiAwareness()` before creating your window. Keep one context and both backends alive across frames. The following snippets assume an existing `HWND window`, D3D11 device `device`, immediate context `dc` and render target view `target`, all passed as raw handles or pointers.

```cpp
#include "orbis.h"
#include "backends/orbis_impl_win32.h"
#include "backends/orbis_impl_dx11.h"
```

```cpp
orbis::Context ui;
orbis::Win32Backend platform(ui, window);
orbis::D3D11Backend renderer(device, dc);
if (!renderer.valid())
    return 1;

orbis::Texture fontTexture{};
float fontScale = 0;
```

Forward messages from your window procedure to `platform.handleMessage(message, wParam, lParam)` while the backend exists. Return zero when handled. The host owns the swap chain, window resize and quit handling.

### Frame loop

Run this inside your message loop. The demo uses Verdana. Change the path to use a different font.

```cpp
platform.newFrame();
if (fontScale != ui.scale())
{
    auto atlas = orbis::loadFontAtlas({ { "C:/Windows/Fonts/Verdana.ttf", 16 } }, ui.scale());
    if (atlas.fonts.empty())
        return 1;

    auto texture = renderer.createTexture(atlas.image);
    if (!texture.id)
        return 1;

    renderer.destroyTexture(fontTexture);
    fontTexture = texture;
    ui.setFontAtlas(atlas, texture);
    ui.setFont(atlas.fonts.front(), texture);
    fontScale = ui.scale();
}

ui.newFrame();
showSettings(ui);
ui.render();

dc->OMSetRenderTargets(1, &target, nullptr);
renderer.draw(ui.drawData());
```

Use [`showSettings`](../README.md#write-a-window) or your own widgets. Clear the output or render your scene before submitting Orbis, then present afterward. `drawData()` borrows the context's vertices, indices, commands and backdrops. Submit it before the next frame resets them.

The Win32 backend reads the client size in physical pixels and sets the DPI scale each frame. Widget positions, sizes and mouse coordinates use logical units. When handling resize, skip zero dimensions, unbind and release the old back buffer view, call `ResizeBuffers`, then recreate the view.

### Fonts and images

- `loadFontAtlas(sources, scale)` packs fonts into one RGBA image. A `FontSource` contains a path, size and optional list of codepoints. Supply codepoints for characters outside the default printable ASCII set.
- `setFontAtlas` registers the white pixel, shadow, glow and rounded corner data. `setFont` selects the body font. Use `setFont(FontRole::heading, font, texture)` or `FontRole::caption` for additional roles. `pushFont(role)` and `popFont()` switch temporarily.
- For icons, add another source with the desired codepoints, call `setIconFont(atlas.fonts[1], texture)` and pass those codepoints to widgets. The optional [Lucide constants](../examples/example_win32_dx11/lucide.h) match the bundled font.
- `loadImage(path)` returns an `Image`. Upload it with `createTexture(image)`, check for a nonzero ID and draw with `ui.image(rect, texture)`. Treat texture IDs as opaque. Call `destroyTexture` after the final submission using a texture.
- `loadImage(path, maxSide)` limits the longest side in physical pixels, preserves proportions and averages coverage using the source alpha. Zero keeps the original size. Smaller images are never enlarged. For small icons, load at the displayed pixel size on startup and when DPI changes, then reuse the texture each frame.

## Widgets

Store values in your application and pass them by reference. Buttons return true when activated. Value controls report edits. Give repeated controls distinct [IDs](#layout).

| Task | Context methods |
| --- | --- |
| Text | `text`, `heading`, `caption`, `label`, `measureText`, `lineHeight`, `frameHeight` |
| Actions | `button`, `iconButton`, `checkbox`, `toggle` |
| Numbers | `sliderInt`, `sliderFloat`, `inputInt`, `inputFloat` |
| Selection | `combo` includes a label. `dropdown` draws the control alone. `tabs` and `sidebar` use a zero-based selection index. |
| Text entry | `inputText(key, value, placeholder)` edits a UTF-8 `std::string`. |
| Colors | `colorPicker` opens a swatch popup. `inlineColorPicker` embeds the picker. Pass a `Color&` after the boolean in `checkbox` or `toggle` to add a swatch. |
| Feedback | `separator`, `progressBar` with a fraction from 0 to 1, `tooltip`, `contextMenu` |
| Shortcuts | `keyBind` edits a `KeyBinding`. `bindingActive` checks the current input. |

```cpp
static float width = 8;
static int quality = 1;
static std::string name;
static bool visible = true;
static auto tint = orbis::Color::hex(0x7B8FCB);

ui.beginSection("appearance");
ui.beginSettingRow("name", 160);
ui.inputText("profile", name, "enter a name");
ui.endSettingRow();
ui.toggle("outline", visible, tint);
ui.sliderFloat("width", width, 1, 16, " px", 1);
ui.tooltip("width", "drag to change the outline width");
if (ui.contextMenu("width actions", { "reset" }) == 0)
    width = 8;
ui.combo("quality", quality, { "low", "medium", "high" });
ui.endSection();
```

Place tooltips and context menus immediately after their widget. `contextMenu` returns the chosen action index or `-1`. For a custom popup, open it on an event and call `beginPopup` every frame in the same ID scope.

```cpp
if (ui.button("options"))
    ui.openPopup("options panel");

if (ui.beginPopup("options panel", { 180, 90 }))
{
    if (ui.button("done"))
        ui.closeCurrentPopup();
    ui.endPopup();
}
```

## Layout

- `beginWindow(title, rect)` takes an initial position and size. Orbis remembers subsequent moves and resizes. `isWindowFocused()` reports focus.
- `beginTitlelessWindow(key, rect, dragSize)` uses the full window for content. Reserve the top-left `dragSize` area for dragging. Call `endWindow()` when it returns true.
- Only call the matching end function when `beginWindow`, `beginChild`, `beginColumns` or `beginPopup` returns true. Use `nextColumn()` to advance.
- Always pair `beginSection`, `beginSettingRow`, `beginGroup`, `beginHorizontal`, `beginVertical` and `beginOverlay` with their end functions. Use `sameLine()`, `spacing()` and `dummy(size)` for small adjustments.
- `pushPadding` / `popPadding` and `pushAlignment` / `popAlignment` scope layout changes. `Align` supports `left`, `center` and `right`.
- For custom widgets, use `cursorPosition`, `contentRegion`, `contentRegionAvail`, `itemSpacing` and `advanceCursor`. Override layout with `setCursorPosition`, `setContentRegion` or `setItemSpacing`.
- `id(label)` and `id(number)` resolve IDs in the current scope. Wrap repeated labels in `pushId(stableKey)` and `popId()`. Use stable keys when items can reorder.

### Fixed-height lists

Use `virtualList` in a vertical layout to skip building off-screen rows. The row height is in logical units and excludes vertical item spacing. The list preserves its full scroll extent and scopes each row's ID by index.

```cpp
ui.pushId("items");
ui.virtualList(10000, 28.0f, [&](int row)
{
    if (ui.button({ 180.0f, 28.0f }, "select"))
        selected = row;
});
ui.popId();
```

Give each row the same height and keep data updates outside the drawing callback. Orbis includes a small margin around the clip and visits all rows while a widget has mouse capture or keyboard focus so hidden controls can process releases. Use a regular loop for variable heights or when IDs must follow items across reordering.

## Input

The [Win32 backend](../backends/orbis_impl_win32.h) handles mouse, keyboard, clipboard and cursor integration. `clipboardText()` and `setClipboardText()` access the clipboard directly. `setOverlayMode(true)` applies layered and transparent window styles to the host window.

| Purpose | Context methods |
| --- | --- |
| Read pointer input | `mousePosition`, `mouseButtonDown`, `mouseButtonPressed`, `mouseButtonReleased`, `mouseWheel`, `hitTest`, `mouseCursor` |
| Read keys and text | `keyDown`, `keyPressed`, `keyReleased`, `keyDownDuration`, `keyMods`, `textInput` |
| Route input to the host | Check `wantCaptureMouse` and `wantCaptureKeyboard` before acting on application shortcuts or clicks. Keep forwarding events to Orbis. |
| Custom widgets | `hoveredId`, `activeId`, `focusedId`, their setters, `setMouseCursor`, `setWantCaptureMouse`, `setWantCaptureKeyboard` |
| Capture | `captureMouse`, `releaseMouseCapture`, `captureKeyboard`, `releaseKeyboardCapture` use a widget ID. Query `isMouseCaptured` and `isKeyboardCaptured`. |
| Custom platform backend | `setDisplaySize`, `setScale`, `setMousePosition`, `setMouseButtonDown`, `setMouseWheel`, `setKeyDown`, `addTextInput`, `setClipboardCallbacks` |

`addTextInput` takes a Unicode codepoint. `orbis::appendUtf8` appends one to a string. For a shortcut, hold mode tracks the physical key. Toggle mode reports a press, so keep the latched value in the application.

```cpp
static orbis::KeyBinding shortcut;
static bool latched = false;
ui.keyBind("preview", shortcut);
const bool active = ui.bindingActive(shortcut);
if (shortcut.mode == orbis::BindMode::toggle && active)
    latched = !latched;
if (shortcut.mode == orbis::BindMode::hold ? active : latched)
    ui.text("preview enabled");
```

## Styling

Copy `ui.theme()`, edit the copy and apply it with `ui.setTheme(theme)`. For local changes, use the color and style stacks. Both pop functions accept a count.

```cpp
ui.pushColor(&orbis::Theme::Colors::text, orbis::Color::hex(0x7B8FCB));
ui.pushStyle(&orbis::Theme::Spacing::itemSpacing, { 8, 6 });
ui.text("ready");
ui.popStyle();
ui.popColor();
```

`pushStyle` accepts fields from `Theme::Rounding`, `Spacing`, `Sizing`, `Shadows`, `Glow` and `GlassStyle`. Use `Color::hex(0x7B8FCB, alpha)` with normalized alpha or supply four normalized RGBA components.

### Widget animation state

Use the widget's scoped ID to keep its animation values between frames.

```cpp
auto& state = ui.animationState(ui.id("notifications"), { .selection = enabled ? 1.0f : 0.0f });
```

The initial values apply on first use, after `resetAnimation(id)`, or after a gap of more than 120 frames. The widget controls `hover`, `press`, `selection`, and `visibility`. Orbis advances `elapsed` in seconds once per consecutive frame and resets it after a skipped frame. Request the reference each frame and discard it before resetting the ID. Use `pushId()` for repeated labels.

### Frame-rate independent interpolation

Call `interpolate` once per animated value per frame. It accepts floats, `Vec2` and RGBA `Color` values. The third argument is the time in seconds to cover half the remaining distance. It defaults to 0.06 seconds. Pass zero to snap to the target.

```cpp
auto& progress = ui.animationState(ui.id("download"), { .value = fraction });
progress.value = ui.interpolate(progress.value, fraction, 0.08f);
ui.progressBar("download", progress.value);
```

`newFrame()` measures elapsed time automatically. Use `newFrame(deltaSeconds)` to supply a frame duration from the host application or run a fixed-step test.

### Widget motion

Use `theme.motion.enabled` and `theme.motion.speed` to configure the same behavior in an application. A speed of 2 halves transition times. Disabling motion or setting speed to zero snaps widgets and `interpolate` to their targets. Tooltip delays and keyboard repeat stay on real frame time.

The default durations in seconds are 0.12 for hover, 0.065 for press, 0.16 for toggles, 0.18 for tabs and 0.14 for popup entry. Set any duration to zero to skip that transition. Popup hit testing starts immediately and dismissal is instant.

Use `orbis::ease(orbis::Easing::outCubic, progress)` with normalized progress for custom transitions. Available curves are `linear`, `inQuad`, `outQuad`, `inOutQuad`, `outCubic` and `smoothstep`.

### Soft shadows

Bind the atlas after loading it and whenever the DPI changes. This registers the white pixel, shadow gradient and glow gradient. Set the text and icon fonts separately.

```cpp
ui.setFontAtlas(atlas, atlasTexture);
```

Windows, section cards, popups and tooltips share a 32×32 gradient in the font atlas. Adjust their radii in `theme.shadows` and their colors in `theme.colors`. Set `theme.shadows.enabled = false` to skip shadow geometry. The two-argument `setAtlas` call leaves shadows off for atlases without a gradient.

For custom panels, draw the shadow immediately before its opaque surface. Orbis skips the covered center. Radius and offset use the same logical units as the panel.

```cpp
ui.shadow(bounds, orbis::Color::hex(0, 0.4f), 16, { 0, 4 });
ui.fillRect(bounds, ui.theme().colors.child, 6);
```

### Accent glow

The glow follows the accent color on selected navigation items, active tabs, checked controls and progress fills. Slider thumbs light up on hover and drag. Adjust `theme.glow.intensity` and `theme.glow.radius` for built-in widgets. The defaults are 0.18 and 8 logical pixels. Switch off `theme.glow.enabled` to skip all glow geometry independently of shadows.

For custom controls, draw the glow before the control. Its color and alpha come from the supplied tint. Square bounds produce a circular glow and wider or taller bounds stretch its center. Both use a shared 33×33 atlas tile. The lower-level `setAtlas` call leaves glow disabled.

```cpp
ui.glow(bounds, orbis::Color::hex(0x7B8FCB, 0.16f), 8);
ui.fillRect(bounds, ui.theme().colors.accent, 6);
```

## Drawing

`Rect` uses `{ x, y, width, height }`. Draw directly through the context or use `backgroundDrawList()` and `foregroundDrawList()` for screen-wide drawing. Both lists provide `fillRect`, `strokeRect`, `line`, `fillCircle`, `strokeCircle`, `text`, `image`, `shadow` and `glow`. Rectangles accept a solid color or a four-corner `Gradient`.

`pushLayer` / `popLayer` select a layer. The order is background, window, popup, overlay and foreground. `pushZ` / `popZ` adjust ordering within a layer. `pushClipRect` intersects the current clip with a logical rectangle. Restore it with `popClipRect()`.

## Glass and blur

Set any of these flags before building the UI. All four default to false.

```cpp
auto theme = ui.theme();
theme.glassInputs = true;
theme.glassPopups = true;
theme.glassTooltips = true;
theme.liquidToggles = true;
theme.colors.glass = orbis::Color::hex(0x202024);
theme.glass.blur = 3.5f;
theme.glass.opacity = 0.78f;
theme.glass.refraction = 0.8f;
theme.glass.highlight = 0.15f;
ui.setTheme(theme);
```

| Flag | Applies to |
| --- | --- |
| `glassInputs` | Buttons, icon buttons, text and numeric fields, hex entry, dropdowns and key binding controls |
| `glassPopups` | Popup panels, including the color picker and dropdown menu |
| `glassTooltips` | Tooltip backgrounds |
| `liquidToggles` | Satin switch tracks and thumbs drawn with gradients, with no backdrop capture |

### Custom surfaces

Draw an opaque background first, then the effect, then foreground content. These direct calls work independently of the widget flags.

```cpp
const auto& theme = ui.theme();
ui.fillRect({ 20, 20, 260, 140 }, theme.colors.child);
ui.fillCircle({ 85, 78 }, 32, theme.colors.accent);
ui.glass({ 40, 50, 210, 56 }, theme.colors.glass, 10, theme.glass);
ui.backdropBlur({ 40, 110, 210, 36 }, 2.5f, 8);
```

`opacity` controls the tint strength and `highlight` controls the shine. Both range from 0 to 1. Set highlight and refraction to zero for a uniform tint. Blur and refraction scale with DPI and are capped at 8 and 32 physical pixels respectively. Zero blur skips the filter passes.

### If the glass looks flat

- The backdrop is the content already rendered into the current target. A uniform clear color gives the filter little to blur. Put a contrasting shape or image behind the panel.
- Use the D3D11 immediate context with a single-sample, single-mip, non-array `R8G8B8A8_UNORM` or `B8G8R8A8_UNORM` target. Unsupported targets skip standalone backdrop blur and fall back to solid tint for glass.
- Each visible glass surface can require a backdrop copy and filtering. To limit cost, enable only `glassPopups` and leave inputs solid. Fully opaque glass with no highlight skips the copy.

## DX11 rendering

Use `draw()` to restore the previous pipeline state after rendering. If Orbis draws last before presentation, `drawFinalPass()` skips state capture and restoration. Rebind the pipeline state your application needs before its next draw.

### Render to texture

Create a target once on the D3D11 immediate context. Keep the handle and the off-screen context between frames. The first target initializes the compositing shader and blend state.

```cpp
orbis::Context panel;
auto target = renderer.createRenderTarget(320, 180);
if (!target.id)
    return;

panel.setDisplaySize({ 320, 180 });
panel.newFrame();
panel.fillRect({ 0, 0, 320, 180 }, orbis::Color::hex(0x252526), 12);
panel.fillCircle({ 160, 90 }, 32, orbis::Color::hex(0x7B8FCB));
panel.render();

if (renderer.drawToTexture(target, panel.drawData()))
    ui.image({ 20, 20, 320, 180 }, target);
```

Submit the image during the main UI frame. For static content, redraw the panel only when it changes and call `ui.image()` each frame. Share the main atlas and fonts with the panel if it draws text.

The draw data's display size must match the target in physical pixels. Each pass clears to transparent black by default. An optional third argument sets the clear color. Orbis composites the resulting premultiplied RGBA texture automatically. Use separate input and output targets for chained effects. A pass that samples its own target returns `false` before clearing it.

`renderer.resizeRenderTarget(target, width, height)` keeps the texture ID stable. Equal dimensions preserve the contents. After a successful size change, update the panel display size and redraw it. A failed resize preserves the previous target. Call `renderer.destroyTexture(target)` after the last draw using it has been submitted.

### Render passes and effects

Record commands in a fixed array or a reused vector. A `RenderPass` selects an off-screen target. Its default load operation clears to transparent black. Use `PassLoad::preserve` to draw over existing content. The optional final `OutputPass` draws over the render target already bound at slot zero.

This example draws a panel into `target`, uses its alpha to color a second render target named `mask`, then composites both onto the current output. Both targets must be created before recording. Use physical pixels for the output size and destination rectangles.

```cpp
const orbis::RenderCommand passes[]{
    orbis::RenderPass{ target },
    panel.drawData(),
    orbis::RenderPass{ mask },
    orbis::EffectCommand{ .source = target, .effect = orbis::Effect::alphaMask,
        .blend = orbis::EffectBlend::replace, .tint = orbis::Color::hex(0x7B8FCB, 0.5f) },
    orbis::OutputPass{ ui.drawData().displaySize },
    orbis::EffectCommand{ .source = mask, .destination = { 24, 24, 320, 180 } },
    orbis::EffectCommand{ .source = target, .destination = { 20, 20, 320, 180 } }
};
const bool rendered = renderer.execute(passes);
```

Effects accept regular textures and render targets. Choose `composite`, `alphaMask` or `grayscale`, with `over`, `replace` or `additive` blending. The default destination fills the pass. The source `uv` rectangle uses normalized coordinates.

Draw data is borrowed. Keep it alive and unchanged through execution. Refresh recorded texture handles after resizing. The backend checks the pass order, dimensions and texture dependencies before submitting work. Invalid lists return `false` without clearing any targets. GPU failures during submission can leave partial results.

### Rounded effect masking

Set `EffectCommand::rounding` in destination pixels. Zero keeps square corners. The radius is clamped to half the shorter side. The mask follows the destination even when the source UVs are cropped or flipped.

```cpp
orbis::EffectCommand panel{
    .source = target,
    .destination = { 20, 20, 240, 120 },
    .rounding = 12.0f
};
```

Use the default `over` blend to preserve the background around the corners. With `replace`, the masked corners become transparent. For a two-pass blur, set rounding only on the final pass so the intermediate texture retains all its samples.

### Separable Gaussian blur

Create a scratch render target once at the source's physical pixel dimensions. Reuse it for each blur. The source can be an image or a render target. The destination must be a same-sized render target and may be the source itself.

```cpp
auto scratch = renderer.createRenderTarget(target.width, target.height);
if (scratch.id)
    renderer.gaussianBlur(target, scratch, target, 2.0f);
```

Sigma is the standard deviation in source pixels, from 0 to 8. The default is 2. Zero copies to a separate destination or skips an in-place blur. For positive sigma, use a scratch target distinct from both endpoints. Resize it when the source size changes and release it with `destroyTexture` when finished.

The helper overwrites its output. Redraw the original content before blurring again to avoid accumulating blur. For custom pass lists, use `Effect::blurHorizontal` followed by `Effect::blurVertical`, with matching `sigma`, `EffectBlend::replace` and separate read and write targets. The kernel extends to three standard deviations and clamps at the texture edges.

## Frame statistics

Use the [D3D11 backend](../backends/orbis_impl_dx11.h) to collect counters around one or more submissions. These counters do not measure CPU or GPU time.

```cpp
renderer.beginFrameStats();
renderer.draw(ui.drawData());
const orbis::FrameStats stats = renderer.endFrameStats();
```

Collection is off by default. Begin resets the backend counters. End stops collection and returns a snapshot. Wrap multiple submissions or effect passes to aggregate them. No GPU queries or readbacks are needed.

- `vertices`, `indices` and `commands` count submitted draw lists before backend clipping. A reused list counts each time it is submitted.
- `uploadBytes` counts vertex and index payload bytes for successful list uploads. Reusing an uploaded list within a pass sequence avoids counting a second upload.
- `drawCalls` counts actual Orbis Draw and DrawIndexed calls, including full-screen effects and glass filtering.
- `backdropCopies` and `backdropPixels` count captured regions and their total area including filter padding.
