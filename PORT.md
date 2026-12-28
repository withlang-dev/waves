# Wave renderer

## What runs where

The entry points in [src/main.with](src/main.with) are compiled twice. The macOS build links With objects to a small [SDL2 and OpenGL host](native/host.c). The [browser host](web/engine.js) instantiates the WASM exports, and [WebGL 2](web/gpu.js) provides texture upload and drawing. The browser imports only math functions and the With panic handler. Both hosts use the same [GLSL files](shaders/). There is no embedded web view in the native program.

| Stage | Captured source | Implementation |
|---|---|---|
| Timing, controls and scene | main.js, quality-policy.js | Each wave takes 6.4 seconds. Vertical field of view stays constant as the drawing area follows the window. |
| Floating camera | body.js, shade.js | [camera.with](src/camera.with) samples the actual sea and breaker, then integrates buoyancy, horizontal push, drag, pitch and roll. There is no player input. |
| Crest motion | crest.js | [crest.with](src/crest.with) propagates amplitude, displacement and timing across 1,024 positions. Six bed modes and seeded variation determine where each section breaks. |
| Surface spectrum | sea.js, webgpu/fft.js | [spectrum.with](src/spectrum.with) evolves separate frequency bands at 43, 11.3 and 2.9 metres. Each gets a 128 × 128 inverse FFT, compared with 256 × 256 in the source. |
| Wave volumes | wave.js, shade.js, webgpu/wave-data.js | [ocean.frag](shaders/ocean.frag) samples all 145 lip profiles and 104 density, velocity and aeration frames. It traces a ray through the moving volume, blends the profile into the volume and uses flow to interpolate samples. |
| Lighting and foam | day.js, shade.js | The shader estimates how much water and entrained air lie along the path to the sun. It combines absorption, reflections, transmitted light, a rippled sandy bed and several scales of foam. |
| Immersion | shade.js | Each ray starts 10 cm in front of the observer. Its local density and aeration select the first entrance or exit through the surface. Rays from below see internal reflection, refracted sky and bubbles along the view path. |
| Spray | spray-data.js, shade.js | With reads signed 16-bit positions and velocities, applies local timing, gravity and drag, then uploads up to 49,152 active samples as depth-tested points. |

## Motion and appearance

The observer settles about 13 cm above calm water. The camera samples the swell and the volume around its footprint. A steep surge can rise faster than the observer, and entrained air reduces buoyancy. A restoring force limits drift over repeated waves. Pitch and roll respond to local slopes and vertical speed. A short-lived refractive disturbance clears after resurfacing. There is no persistent image filter.

The recorded wave still supplies the breaking motion. [tools/columns.py](tools/columns.py) integrates density and aeration vertically at 128 × 16 positions for all 104 frames. This 416 KiB [table](data/columns.bin) lets both With builds estimate support without reading textures back from the GPU. Run `python3 tools/columns.py` with `dwebp` on the path to regenerate it. The full-resolution volume still determines the visible waterline. A column estimate can differ locally from the visible surface inside a curling lip or a pocket of air.

The source uses 103 named base passes. This port uses a single ocean draw and a spray draw. The camera is a passive buoyancy model. The sea bands are lower resolution and the foam, spray, light transport, caustics and underwater scattering are approximations. It omits the original swimmer controls, separate shallow-water solver, audio and cinematic processing.

## Mobile rendering

The WebGL 2 host uses filterable 16-bit float textures for the crest, spectral fields and sky when the GPU lacks `OES_texture_float_linear`. The With simulation keeps its original precision.

On coarse-pointer devices, GPUs without that extension and GPUs limited to textures smaller than 2,304 pixels, the browser halves the X and Z dimensions of each density and aeration slice. The two arrays use about 66 MiB instead of 263 MiB. All 104 frames and every slice along the crest are retained. The shader reads the actual texture dimensions so interpolation stays inside each tile.

The compact renderer traces at most one ray per CSS pixel with a budget of about 360,000 pixels per frame. The canvas still fills the viewport in both orientations.

## Data and ABI

[tools/record.py](tools/record.py) derives the constant tables in [record.with](src/record.with) from vol.json and the deterministic bed parameters in crest.js. Run it after updating those inputs. The two platform hosts use the same little-endian memory layout.

- Allocate one aligned zeroed block per view with the byte count returned by `wave_size()`. Browser memory starts at the aligned exported heap base. Native uses calloc.
- Copy spray.bin, lip.bin and columns.bin at `wave_spray_offset()`, `wave_lip_offset()` and `wave_columns_offset()` respectively. The host uploads the remaining texture files directly.
- Call `wave_init(state)`, then `wave_step(state, seconds, width, height)` on one render thread. Seconds is a frame delta capped at 0.1. A zero delta redraws without advancing.
- The first 16 vec4 values are uniforms. They are followed by 1,024 crest samples, three 128 × 128 spectral fields and space for 49,152 spray points. Each item in these ranges is a four-float vector. `U[1]` contains eye position and yaw. `U[2]` holds pitch, the vertical half-angle tangent, roll and estimated immersion depth in metres. Positive depth means submerged. `U[3].xy` hold the wash and air fractions. `U[5].x` gives the number of spray points.

Both exported operations take `mut s: State` directly. With 0.16.1 passes this mutable place by address on both targets. The engine contains no raw pointer dereferences or `unsafe` blocks. The native and browser hosts must still supply a live, aligned allocation of the returned size with exclusive access for the duration of each call. The engine retains no host references. WCL §31.2 and §31.8.3 describe `updates param` for C header imports. These entry points export With functions to foreign callers.

For a different capture, check the fixed record sizes and atlas dimensions in [the browser loader](web/engine.js), [texture upload](web/gpu.js) and [native host](native/host.c) before regenerating tables.
