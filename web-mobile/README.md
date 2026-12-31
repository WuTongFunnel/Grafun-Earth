# Grafun Earth — Web
解压完整网页包，确保 Node.js 18+ 可用，Windows 双击 Start-Mobile.cmd 或运行 node serve.cjs。
显示的带访问密钥的 Wi-Fi 局域网地址可以在同网手机打开；电脑须保持开机。如果校园网隔离设备，请使用同一个家庭网络或热点。只本机访问：node serve.cjs --local。公开托管需支持 HTTP Range（places.bin 分块读取）。
正交默认，透视可切换。单指拖动、双指缩放和旋转，U 键隐藏 UI。1× 时间、前后时间跳转；太阳平行光、城市大气散射、大气 LUT、水面和云层、气辉、太阳光晕及相机后处理保留。网页不含月球、银河或路径追踪。
需要 WebGL 2 + EXT_color_buffer_float，显存不足时选择较低的纹理分辨率和渲染比例。历史云图，非实时天气。原始源码 MIT，第三方数据见 THIRD_PARTY_NOTICES.md。
