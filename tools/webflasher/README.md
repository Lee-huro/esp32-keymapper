# ESP32 本地网页烧录

双击 `启动烧录网页.bat`，在 Chrome 或 Edge 中打开 `http://127.0.0.1:8765`。浏览器需支持 Web Serial。

在工程构建完成后，从对应板子的 ESP-IDF `build` 目录选择文件：

- 应用程序选择 `touch-side/build/touch_side.bin`（S3-B）或 `input-side/build/input_side.bin`（S3-A）。
- 完整写入时，另外选择同目录下的 `bootloader/bootloader.bin` 和 `partition_table/partition-table.bin`。
- 仅更新程序只写 0x10000 的 app 镜像。完整写入分别写入 0x0000、0x8000 和 0x10000，跳过键位 NVS、Wi-Fi 数据和新增的多配置分区。
- 多配置固件使用 `config` 分区。旧板子第一次刷入时必须选「完整写入」，让新的分区表生效；之后才可以选「仅更新程序」。完整写入不会擦除板上已有的键位，新固件首次启动会把旧键位迁进默认配置。
- 不要用从地址 0 开始的合并镜像刷机；它会覆盖 NVS，清掉配置。

烧录器引用 [Espressif esptool-js](https://github.com/espressif/esptool-js)，依赖已本地打包在 `esptool-js.bundle.js`，遵循 Apache License 2.0，许可文本见 `LICENSE.esptool-js`。网页运行和烧录不需要联网。
