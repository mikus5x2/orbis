# Orbis 

## Fixed-height lists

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

## Widget animation state

Use the widget's scoped ID to keep its animation values between frames.

```cpp
auto& state = ui.animationState(ui.id("notifications"), { .selection = enabled ? 1.0f : 0.0f });
```

The initial values apply on first use, after `resetAnimation(id)`, or after a gap of more than 120 frames. The widget controls `hover`, `press`, `selection`, and `visibility`. Orbis advances `elapsed` in seconds once per consecutive frame and resets it after a skipped frame. Request the reference each frame and discard it before resetting the ID. Use `pushId()` for repeated labels.

## Frame-rate independent interpolation

Call `interpolate` once per animated value per frame. It accepts floats, `Vec2` and RGBA `Color` values. The third argument is the time in seconds to cover half the remaining distance. It defaults to 0.06 seconds. Pass zero to snap to the target.

```cpp
auto& progress = ui.animationState(ui.id("download"), { .value = fraction });
progress.value = ui.interpolate(progress.value, fraction, 0.08f);
ui.progressBar("download", progress.value);
```

`newFrame()` measures elapsed time automatically. Use `newFrame(deltaSeconds)` to supply a frame duration from the host application or run a fixed-step test.

## Widget motion

The demo's appearance page has an animation switch and a speed slider under layout. Use `theme.motion.enabled` and `theme.motion.speed` to configure the same behavior in an application. A speed of 2 halves transition times. Disabling motion or setting speed to zero snaps widgets and `interpolate` to their targets. Tooltip delays and keyboard repeat stay on real frame time.

The default durations in seconds are 0.12 for hover, 0.065 for press, 0.16 for toggles, 0.18 for tabs and 0.14 for popup entry. Set any duration to zero to skip that transition. Popup hit testing starts immediately and dismissal is instant.

Use `orbis::ease(orbis::Easing::outCubic, progress)` with normalized progress for custom transitions. Available curves are `linear`, `inQuad`, `outQuad`, `inOutQuad`, `outCubic` and `smoothstep`.

## Soft shadows

Bind the atlas after loading it and whenever the DPI changes. This registers the white pixel, shadow gradient and glow gradient. Set the text and icon fonts separately.

```cpp
ui.setFontAtlas(atlas, atlasTexture);
```

Windows, section cards, popups and tooltips share a 32×32 gradient in the font atlas. Adjust their radii in `theme.shadows` and their colors in `theme.colors`. Set `theme.shadows.enabled = false` to skip shadow geometry. The demo exposes this switch under Appearance → Layout. The two-argument `setAtlas` call leaves shadows off for atlases without a gradient.

For custom panels, draw the shadow immediately before its opaque surface. Orbis skips the covered center. Radius and offset use the same logical units as the panel.

```cpp
ui.shadow(bounds, orbis::Color::hex(0, 0.4f), 16, { 0, 4 });
ui.fillRect(bounds, ui.theme().colors.child, 6);
```

## Accent glow

The glow follows the accent color on selected navigation items, active tabs, checked controls and progress fills. Slider thumbs light up on hover and drag. Adjust `theme.glow.intensity` and `theme.glow.radius` for built-in widgets. The defaults are 0.18 and 8 logical pixels. Switch off `theme.glow.enabled` to skip all glow geometry independently of shadows. The demo exposes **Accent glow** under **Appearance → Layout**.

For custom controls, draw the glow before the control. Its color and alpha come from the supplied tint. Square bounds produce a circular glow and wider or taller bounds stretch its center. Both use a shared 33×33 atlas tile. The lower-level `setAtlas` call leaves glow disabled.

```cpp
ui.glow(bounds, orbis::Color::hex(0x7B8FCB, 0.16f), 8);
ui.fillRect(bounds, ui.theme().colors.accent, 6);
```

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

### Backdrop blur and glass

Draw the background first, then apply one of these effects before drawing foreground controls.

```cpp
ui.backdropBlur({ 20, 20, 180, 60 }, 2.5f, 10.0f);
ui.glass({ 20, 100, 180, 60 }, theme.colors.glass, 10.0f, theme.glass);
```

The DX11 backend samples pixels already drawn to the current target. It captures only the clipped region plus filter padding and reuses textures across frames. Blur and refraction scale with DPI and are capped at 8 and 32 physical pixels respectively. Zero blur skips the filter passes. Use an opaque background for correct compositing. The immediate context supports single-sample, single-mip, non-array RGBA8 and BGRA8 UNORM targets. Other targets skip standalone blur and use a solid tint for glass.

`theme.glassPopups`, `theme.glassTooltips`, `theme.glassInputs` and `theme.liquidToggles` are independent and default to false. The demo enables all four. Open **appearance → glass** to preview glass inputs on the tint dropdown and numeric fields or hover over **glass tooltips** to preview a tooltip.

`theme.glassInputs` covers regular and icon buttons, text, numeric and hex fields, combo and dropdown buttons, the keybind button and its recording field. Each visible glass control captures its background before drawing its contents. Turn off glass inputs to keep solid buttons while retaining glass popup panels. Open **home → counter** to compare the plus and minus icon buttons with the reset text button.

Glass popups use `theme.colors.glass` with a soft directional highlight, subtle edge refraction and extra tint over high-contrast content. Set highlight and refraction to zero for a uniform tint over the filtered background. The existing `theme.liquidToggles` flag selects satin switches. Their tracks and animated thumbs use ordinary gradient geometry without backdrop copies or filter passes. Disabling motion fixes the popup light direction and snaps switches to their target.

## Frame statistics

Enable **settings → frame statistics** in the DX11 demo. The overlay refreshes every half second. Frame time includes pacing and presentation. UI and submission times are CPU averages for UI generation and backend submission. Counts come from the last measured frame and include the overlay itself.

The GPU value averages completed timestamp samples around `drawFinalPass`, excluding clear and presentation. The demo samples every eighth measured frame, polls without flushing and skips samples if all eight query slots are busy. Disjoint timestamps are discarded. The overlay shows `n/a` when no valid sample is ready. Queries are created only when profiling is enabled.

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

## Dependencies

Orbis is an open-source C++ UI rendering framework powered by Direct3D 11.

| Library | Purpose | License |
|---|---|---|
| [stb](https://github.com/nothings/stb) | Image and font loading | MIT / Public Domain |

### Acknowledgements

Orbis is built upon the work of the open-source community. Special thanks to the developers and contributors behind the libraries listed above.

Each dependency remains subject to its respective license. Please refer to the individual repositories for licensing information.
