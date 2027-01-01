# Grafun Earth

**从天空看向地球，从地球望向宇宙。**  
A standalone, physically inspired Earth renderer derived from the atmosphere and camera system of [Grafun](https://github.com/WuTongFunnel/Grafun).

[Download / 下载](https://github.com/WuTongFunnel/Grafun-Earth/releases/latest) · [Windows](#windows-桌面版) · [Web](#web-网页版) · [License](#license-许可)

![Earth from orbit, rendered in Grafun Earth](screenshots/earth-day.png)

Grafun Earth 将 Minecraft 光影 Grafun 中的大气渲染独立出来，成为可交互的地球查看器。它使用球面大气、光学深度缓存和真实卫星纹理来描绘地球的昼夜、云层、海面反光及大气边缘，并支持交互式地图与摄影探索。

## Windows 桌面版

- Vulkan 1.1 实时渲染，Rayleigh / Mie / Ozone 方程及多次散射 LUT、天空辐照度、GGX 海面反射。
- 正交与透视地图、自由飞行、独立相机滚转和位置控制。
- 实际 UTC 对应的太阳方向、近似月球星历及星图、历史卫星云层和城市夜景。
- 可调极光亮度、云层绕极轴流动、城市夜景大气散射、气辉。
- 自动曝光、泛光、太阳与月球镜头系统、Knee / Filmic / ACES / AgX 色调映射。
- 实验性离线路径追踪、HDR 和 PNG 输出、同屏实时 / 路径渲染切换。

![Atmospheric limb and ocean sunglint](screenshots/earth-terminator.png)

![Simulated aurora over the nighttime Earth](screenshots/earth-aurora.png)

**开始使用：** 下载 Releases 中的 `Grafun-Earth-Windows-v0.2.0.zip`，完整解压后启动 `GrafunEarth.exe`。需要 Windows x64 和支持 Vulkan 1.1 的显卡驱动。按 0 进入地图，1–3 切换自由漫游；WASD、R/F 移动，Q/E 滚转，F11 全屏，U 隐藏界面。

### v0.2.0 Windows 桌面更新

- 桌面动态壁纸：独立控制面板、地球拖动与缩放、地表视角、时区及城市当地时间、单实例、重启和退出。
- 8K 准实时全球云图，30 分钟条件检查，启动先读缓存，提供历史云图回退。Contains modified EUMETSAT data.
- 城市灯光照亮云层独立开关：2048×1024 全球辐照度缓存，考虑城市光大气透射；新增城市多次散射近似。
- 30/60/180/无限帧率，固定相机地球自转模式。离线路径追踪仍为实验功能。

[Windows v0.2.0 下载](https://github.com/WuTongFunnel/Grafun-Earth/releases/tag/v0.2.0) · 网页版暂不更新，仍可在 [v0.1.0](https://github.com/WuTongFunnel/Grafun-Earth/releases/tag/v0.1.0) 获取。

## Web 网页版

<img src="screenshots/web-mobile.png" alt="Grafun Earth mobile web map" width="350">

手机与桌面浏览器皆可使用的轻量 WebGL 2 地球地图，支持触屏拖动、双指缩放与旋转、正交（默认）和透视投影、中英文地图地名、天气云层开关、1× 时间流逝与分钟/小时/天跳转。保留大气、海洋、城市夜景、气辉、自动曝光、泛光、透视太阳光晕和色调映射；移除月球、银河及离线路径追踪以减轻手机负载。

**离线本地启动：**
1. 下载 `Grafun-Earth-Web-v0.1.0.zip` 并完整解压。
2. 安装 Node.js 18+（推荐受支持的版本），Windows 双击 `Start-Mobile.cmd` 或在解压目录执行 `node serve.cjs`。
3. 打开终端显示的 URL。在手机使用时，确保手机与电脑在同一局域网，电脑保持运行；校园网可能限制设备互访。服务器默认监听 Wi-Fi IPv4，使用随机访问密钥。执行 `node serve.cjs --local` 仅供本机访问。自定义地址可通过 `GRAFUN_HOST` 和 `PORT` 环境变量提供。
4. 公网部署可将网页包放到支持 HTTP Range 请求的静态 HTTPS 托管；本仓库未配置公共实时天气服务。

浏览器需支持 WebGL 2 与浮点渲染缓冲区（EXT_color_buffer_float）。移动设备的内存与 GPU 能力不同，建议低画质开始。

## Build from source / 从源码构建

The repository includes desktop C++/GLSL and mobile WebGL 2 application sources. For a complete checkout including vendored build dependencies, download and extract the Grafun-Earth-Source-v0.1.0.zip release asset, or copy its vendor/ directory into a source checkout. Large textures and tables are distributed separately in the two Release archives to avoid GitHub's per-file limit.

- Extract the Windows archive's `assets/` directory into the repository root's `assets/`.
- Extract the v0.1.0 Web archive's `assets/` directory into `web-mobile/assets/` to run the source version.
- For the desktop build, install Visual Studio C++ Build Tools, CMake 3.26+ and a Vulkan SDK with `glslangValidator`.

```powershell
cmake -S . -B build/vs
cmake --build build/vs --config Release --parallel
ctest --test-dir build/vs -C Release --output-on-failure
```

Run `bin/GrafunEarth.exe` or configure `GRAFUN_RUNTIME_DIR` to select another output directory. The optional headless renderer accepts `--render output.png --width 1920 --height 1080`; use `--spp N` to select experimental offline rendering.

## Data & limitations / 数据与限制

This is an early development release focused on visual rendering, not navigation accuracy, scientific forecasting or scientific real-time satellite visualization. Desktop clouds can use a near-real-time 8K satellite cloud feed with cached/historical fallback; the aurora is a procedural emission model. The globe currently has no true terrain elevation or street-level map. Place coverage varies by region. The desktop path tracer uses approximations and can be computationally expensive.

NASA Blue Marble / Black Marble, Natural Earth and GeoNames are credited in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Graphics in this README are actual renderer captures.

## License / 许可

Original Grafun-Earth source code: [MIT](LICENSE). Third-party libraries, imagery and datasets retain their corresponding terms; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Maintained by [WuTongFunnel](https://github.com/WuTongFunnel).
