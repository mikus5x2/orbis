# Orbis 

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

## CPU benchmark

Run from the repository root with a C++20 compiler.

```sh
g++ -std=c++20 -O3 -DNDEBUG -I. benchmarks/core.cpp orbis.cpp orbis_draw.cpp -o corebench.exe
./corebench.exe
```

Compare median and p95 frame times on the same machine and compiler. The benchmark measures CPU draw-list generation and excludes GPU rendering. The fingerprints help check that indexed geometry stays equivalent when vertex counts change.

## Dependencies

Orbis is an open-source C++ UI rendering framework powered by Direct3D 11.

| Library | Purpose | License |
|---|---|---|
| [stb](https://github.com/nothings/stb) | Image and font loading | MIT / Public Domain |

### Acknowledgements

Orbis is built upon the work of the open-source community. Special thanks to the developers and contributors behind the libraries listed above.

Each dependency remains subject to its respective license. Please refer to the individual repositories for licensing information.
