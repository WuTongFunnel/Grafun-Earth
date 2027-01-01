# Grafun Earth

**从地球表面，到月球轨道。**  
A physically inspired, interactive Earth and Moon renderer built with Vulkan and derived from [Grafun](https://github.com/WuTongFunnel/Grafun).

[**Download v0.3.0 / 下载 Windows 版**](https://github.com/WuTongFunnel/Grafun-Earth/releases/latest) · [Changelog / 更新记录](CHANGELOG.md) · [MIT License](LICENSE)

![Earth viewed from orbit, captured in Grafun Earth](screenshots/earth-orbit-v03.png)

## v0.3.0 — Earth, Moon & ISS

- **实时地球 Real-time Earth:** spherical Rayleigh/Mie/ozone atmosphere, cached transmittance and multiple-scattering LUTs, irradiance, airglow, aurora, ocean GGX, city night lights and cloud lighting.
- **月球 Moon:** ray–sphere intersection with a 1,737.4 km radius, approximate time-dependent orbital position, ideal tidal locking, height-map normal perturbation and Hapke reflectance. Fly toward the Moon and see its apparent size change.
- **国际空间站 ISS:** fetches public orbital elements from CelesTrak on startup or on demand; locally propagates a visual Kepler/J2 orbit through the simulated UTC timeline. Follow the station in either the local or inertial reference frame.
- **空间轨道 Orbit overlay:** actual 3D orbital plane, yellow solid past half and dashed future half; segments behind the Earth are occluded.
- **动态桌面 Live wallpaper:** map, surface and ISS-follow modes; drag/zoom, city local times, a second-accurate clock, optional frame-rate limit, automatic pause when fully covered.
- **相机 Camera:** map/free-flight/spacecraft/aircraft/ISS modes, orthographic and perspective views, horizon lock or inertial orientation, roll and rectify, adjustable FOV up to 120°. Very small FOV values are limited by floating-point precision.
- **摄影 Post-processing:** automatic exposure includes sun and moon lens halos; bloom, digital-camera Knee, Filmic, ACES fit, AgX fit, HDR preview and output dithering.
- **本地设置 Settings:** restores camera, time, rendering, wallpaper and path-tracing preferences. Saves when settings change and on exit. Default time rate is 1×.
- **离线 Offline:** experimental volumetric path tracing, realtime/path-traced comparison, PNG and scene-linear HDR export.

![3D International Space Station orbit with past and future halves](screenshots/iss-orbit-ui-v03.png)

![Earth at night with aurora and city lighting](screenshots/night-lights-v03.png)

![Moon sphere as seen from nearby space](screenshots/moon-v03.png)

![Earth's atmospheric limb from a simulated ISS viewpoint](screenshots/iss-horizon-v03.png)

All screenshots are actual captures from the desktop renderer; cloud coverage and aurora are visual simulations, not current observations.

## Quick start / 快速开始

1. Download **Grafun-Earth-Windows-v0.3.0.zip** from [Releases](https://github.com/WuTongFunnel/Grafun-Earth/releases/latest).
2. Extract the entire archive and run `GrafunEarth.exe`. Windows x64 and a Vulkan 1.1-compatible GPU/driver are required.
3. In Navigation, choose map, free flight, or ISS follow. Internet access is optional for bundled data; live clouds and orbital updates require it.

| Controls | Action |
|---|---|
| 0 / 1 / 2 / 3 / 4 | Map / free flight / spacecraft / aircraft / ISS follow |
| Mouse drag / wheel | Look or rotate / zoom or flight speed |
| WASD, R/F; Q/E | Free movement; roll |
| Shift / X / End | Boost / stop / rectify |
| U / F11 | Toggle UI / fullscreen |
| Ctrl+Alt+U / Ctrl+Alt+F11 | Wallpaper settings / leave wallpaper |

The desktop app can follow the ISS while running as an interactive wallpaper. From its Navigation panel, turn on the orbit overlay and select ISS follow. The current release is the Windows desktop edition.

## Build / 从源码构建

The companion **Grafun-Earth-Desktop-Source-v0.3.0.zip** includes vendored build dependencies. Extract the Windows archive's `assets/` into the source folder before building. Visual Studio C++ Build Tools, CMake 3.26+ and Vulkan SDK `glslangValidator` are required.

```powershell
cmake -S . -B build/vs
cmake --build build/vs --config Release --parallel
ctest --test-dir build/vs -C Release --output-on-failure
```

Run `bin/GrafunEarth.exe`. Headless example: `GrafunEarth.exe --render Earth.png --width 1920 --height 1080`. Add `--iss` for an ISS viewpoint, or `--moon-alt 1800` for a lunar approach.

The earlier mobile WebGL demo remains available in [v0.1.0](https://github.com/WuTongFunnel/Grafun-Earth/releases/tag/v0.1.0); it is not part of this desktop update.

## Data & limitations / 数据与限制

Grafun Earth is an early-stage visualization engine, not a scientific ephemeris, navigation product, weather forecast, or full terrain simulator. ISS propagation uses public mean elements and a simplified Kepler/J2 model; historical and future positions are estimates, not precise archived SGP4 results. Lunar libration, real eclipses and lunar topographic geometry are not yet simulated. The globe uses a spherical base map without detailed terrain or buildings. Live clouds may be delayed or unavailable.

Original source is MIT. Third-party imagery, data and dependencies retain their respective terms; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Maintained by [WuTongFunnel](https://github.com/WuTongFunnel).
