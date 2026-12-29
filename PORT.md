# Wave renderer

## What runs where

[src/engine.with](src/engine.with) implements the simulation for both targets. The [native With application](native/host.with) owns the SDL2 event loop. The [browser loader](web/engine.js) instantiates the WebAssembly module and [WebGL 2](web/gpu.js) draws each frame. The module imports math functions and the With panic handler. Both renderers compile the same [GLSL files](shaders/).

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

## Native resources and data

[`fn main`](native/host.with) creates the SDL2 window and OpenGL context through `c_import`. The SDL contract makes the context borrow the window. When the application exits the render loop, With drops the renderer, then the context, then the window before calling `SDL_Quit`.

The host owns a boxed view and calls `initialize` and `advance` on its `State`. [The loader](native/assets.with) reads the buoyancy columns and decodes the signed little-endian spray samples into typed fields. Its WebP contract pairs input lengths and output capacities with their buffers. Both renderers send the lip, velocity and sky textures directly to the GPU.

The [OpenGL contract](native/graphics.with) models individual object creation and deletion, shader status queries, log buffers, uniform names and vertex buffer uploads. The remaining `unsafe` operations are confined to that file. They cover shader source pointers, the byte view of packed spray vertices and transfers whose sizes depend on the GL format, dimensions or query. The acceptance run uses [With’s PNG encoder](native/checks.with) to save the back buffer.

## WebAssembly interface

[web/exports.with](web/exports.with) contains the five `c_export` functions used by [web/engine.js](web/engine.js). The native build excludes this module.

- Allocate one aligned zeroed block per view with the byte count returned by `wave_size()`. Browser memory starts at the aligned exported heap base.
- Copy `spray.bin` and `columns.bin` to `wave_spray_offset()` and `wave_columns_offset()` within that block.
- Call `wave_init(state)`, then `wave_step(state, seconds, width, height)` with exclusive access to the state during each call. The engine caps the frame delta at 0.1 seconds. A zero delta redraws without advancing.

The first 16 vec4 values are uniforms. They are followed by 1,024 crest samples, three 128 × 128 spectral fields and space for 49,152 spray points. Each item in these ranges is a four-float vector. `U[1]` contains eye position and yaw. `U[2]` holds pitch, the vertical half-angle tangent, roll and estimated immersion depth in metres. Positive depth means submerged. `U[3].xy` hold the wash and air fractions. `U[5].x` gives the number of spray points.

## Updating the recordings

[tools/record.py](tools/record.py) derives the constant tables in [record.with](src/record.with) from vol.json and the deterministic bed parameters in crest.js. Run it after updating those inputs. Check the fixed record sizes and atlas dimensions in [the browser loader](web/engine.js), [WebGL uploads](web/gpu.js), [native loader](native/assets.with) and [OpenGL uploads](native/graphics.with) before regenerating the tables.
