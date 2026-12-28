# Renderer acceptance checks

Run `with uat` from the project root, or select `with uat browser` and `with uat native` individually. Both scenarios build their target first. A failed load, shader compile error, blank image or static image fails the test.

- [Browser](browser.uat) uses [Playwright](browser.cjs) to serve just the generated application files on loopback and run Chromium with WebGL 2. It runs a desktop profile and a touch profile with a 3× pixel ratio. The touch profile makes `getExtension('OES_texture_float_linear')` return null to exercise the 16-bit texture path. Each profile starts with a deterministic frame clock at `/?uat`. It checks the actual WebAssembly instance, animation, immersion and recovery, underwater contrast and colour, a repeated wave, finite simulation fields, three spectral bands and two resize shapes. A second load at `/` verifies unassisted playback with no visible text or controls. The UAT closes Chromium and its private server when done.
- [Native](native.uat) opens an SDL window on a macOS desktop. It checks the fraction of submerged rays in the OpenGL depth buffer before, during and after the wave. It captures the approach, break, underwater view and ascent, changes the window aspect ratio and verifies that resetting reproduces the first frame. It closes the test window when done.

The browser test finds a local Playwright installation, then checks the npm execution cache. Set `WAVES_PLAYWRIGHT` to an installed Playwright module path and `WAVES_CHROMIUM` to a Chromium executable when using a custom installation. If neither is installed, `npm install --no-save --no-package-lock playwright` and `npx playwright install chromium` supply the test dependencies. These are not required to view the built site.

The last run's logs are under `out/uat/`. View the rendered frames in `out/browser*.png`, `out/mobile*.png` and `out/native*.png`.
