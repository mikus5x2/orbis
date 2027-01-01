# Orbis 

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
