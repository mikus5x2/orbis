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

## DX11 rendering

Use `draw()` to restore the previous pipeline state after rendering. If Orbis draws last before presentation, `drawFinalPass()` skips state capture and restoration. Rebind the pipeline state your application needs before its next draw.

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
