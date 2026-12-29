# Waves

Waves is a demo of the **With Programming Language** inspired by komm64’s [Makinami](https://makinami.komm64.com/). The same With code simulates the waves and camera motion in a native Apple Silicon window and in the browser via WebAssembly.

The camera floats at the waterline, dips beneath each breaker and rises back to the surface. The view fills the window as you resize it. There are no controls, titles, sound, letterboxing, forced fullscreen or film processing.

[![Waves breaking over the camera](docs/waves.jpg)](https://withlang.org/waves/)

[Run the live demo](https://withlang.org/waves/) in a browser with WebGL 2. The first load downloads about 15 MB.

## Run

From the project root, build both targets and open the native window.

```sh
with build
./out/bin/waves
```

For the browser, serve the built site on loopback and open [the local viewer](http://127.0.0.1:8097/).

```sh
python3 -m http.server 8097 --bind 127.0.0.1 --directory out/site
```

Build one target with `with build :aarch64` (alias for `:native`) or `with build :wasm`. The native program reads data and shaders relative to its location in `out/bin`. The browser build in `out/site` contains its own data, shaders and WASM. Both run locally without requesting files from the original website.

## How the app starts

On macOS, [`fn main`](native/host.with) opens a resizable SDL2 window and runs the drawing loop in With. The native code uses `c_import` and With Contract Language (WCL) contracts for SDL2, OpenGL and WebP. The contracts describe who owns the window and graphics context, when they are released and how buffers are passed to the libraries.

In the browser, [JavaScript](web/app.js) schedules animation frames and WebGL draws them. [web/exports.with](web/exports.with) contains the WebAssembly entry points. Both builds call the [same With simulation](src/engine.with).

## Prerequisites

- Both builds use With v0.16.1 on this machine. The project was initialized with `with init`.
- Native uses macOS on Apple Silicon, the macOS SDK, SDL2, OpenGL 4.1 and libwebp. The With compiler reads the SDK and library headers directly. The build looks for both libraries under `sdl2-config --prefix`.
- The browser build uses `wasm-ld`. Viewing it requires WebGL 2 and WebP decoding. Serve the directory over HTTP. Phones use smaller wave textures and a lower rendering resolution to reduce GPU load. The viewer automatically uses 16-bit floats when 32-bit texture filtering is unavailable.
- Browser acceptance uses Node, Playwright and Chromium. See [test setup](uat/README.md).

## Verify

```sh
with build :test
with uat
```

The With tests cover [buoyancy and recovery](test/test_camera.with) and [spray data](test/test_main.with). Acceptance checks render in Chromium and a resizable macOS window. They verify immersion, resurfacing, motion, dimensions, contrast and deterministic restart. The browser also checks ordinary playback without the test clock. Captures land in `out/`.

## Source and scope

The wave recordings and sky data in [resources](resources/) come from [Makinami](https://makinami.komm64.com/) by komm64. The renderer uses these data locally. The original website, interface, audio and font are excluded.

The [port notes](PORT.md) explain the simulation, the shared rendering pipeline and the differences from Makinami. The original materials retain their respective rights.
