# JPEG 测试素材

`raw_atlas_2560x2176.jpg` 是 Raw Atlas 回归测试使用的灰度 JPEG：

- 整图 2560 × 2176，2 × 2 tiles，每块 1280 × 1088；
- 用真实 JPEG 数据验证 SDK 无损裁切及 MCAP 写入 / 读回，避免仅用 JPEG 起止字节冒充可裁切图像；
- 同一像素素材可配合 4V Lite 和 4P 布局 metadata，测试身份必须由 metadata / SDK 契约确定，不能从素材推断；
- 此素材不包含设备身份、时间同步或标定证据，也不代替 USB 实机测试。

测试从 CMake 注入的 `ORBVI_STUDIO_TEST_FIXTURE_DIR` 读取，不依赖当前工作目录。
