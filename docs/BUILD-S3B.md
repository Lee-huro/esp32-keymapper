# 构建和烧录 S3-B（ESP32-S3，单板 + Windows）

单板方案只需构建 S3-B。项目用 `touch-side/sdkconfig.defaults` 指定 `esp32s3` 目标。

## 一、命令行构建

在项目根目录打开一个 `cmd` 窗口。项目内已经放了 ESP-IDF 5.5.1 和工具链时，依次执行：

```bat
set "IDF_PATH=%CD%\.tools\esp-idf-v5.5.1"
set "IDF_TOOLS_PATH=%CD%\.tools\espressif"
call .tools\esp-idf-v5.5.1\export.bat
idf.py -C touch-side build
```

如果你在 Git Bash 里，也可以直接用项目自带脚本：

```sh
./idf.sh touch-side build
```

构建成功后会生成：

- `touch-side/build/touch_side.bin`：应用程序（S3-B 固件）
- `touch-side/build/bootloader/bootloader.bin`
- `touch-side/build/partition_table/partition-table.bin`

第一次刷入改造版必须让新的分区表生效。这个版本在 `0x310000` 增加了 `config` 分区，用来保存多份配置；旧的键位、Wi-Fi 和其他 NVS 数据不动。

## 二、用 ESP-IDF 直接烧录

把 `COM5` 换成开发板实际的 CH343 串口：

```bat
idf.py -C touch-side -p COM5 flash
```

这就是完整写入：bootloader、分区表和 app。它不会擦除原有键位，新固件第一次启动会把旧键位迁进「預設」配置。

以后已经写过分区表，只需要更新程序时可以：

```bat
idf.py -C touch-side -p COM5 app-flash
```

不要为了升级而执行 `erase-flash`。第一次连接不上时按住 BOOT 再点一下 RST 进入下载模式。

## 三、用本地网页烧录器

双击 `tools\webflasher\启动烧录网页.bat`，用 Chrome 或 Edge 打开 `http://127.0.0.1:8765`，选择 S3-B 和串口。

第一次使用选「完整写入」，然后选三个文件：

- Bootloader：`touch-side/build/bootloader/bootloader.bin`，地址 `0x0000`
- 分区表：`touch-side/build/partition_table/partition-table.bin`，地址 `0x8000`
- 应用程序：`touch-side/build/touch_side.bin`，地址 `0x10000`

工具只写这三个位置，不会覆盖 NVS 和多配置分区。不要改用从地址 0 开始的合并镜像；那个镜像会把 NVS 填成空白。

以后分区表已经更新过，选「仅更新程序」并只选 app 文件即可。

## 四、写入后的使用

- 固件开机后会先尝试加载当前配置。旧键位、轮盘设置、轨迹和橙色菱形会迁入默认配置。
- 首次配家庭 Wi-Fi 时，短按 BOOT，连接 `CHY-xxxx` 热点并打开 `http://192.168.4.1/CHY.html`。在「家庭 Wi-Fi」扫描并选择 2.4 GHz 网络，输入密码。连接后记下网页显示的实际网址，平板切回家里的 Wi-Fi 再打开。
- 已配网后，短按 BOOT 会打开家庭 Wi-Fi；连接失败会回到 `CHY-xxxx` 热点。IP 变了可以在路由器设备列表按 `CHY-xxxx` 查找。板子正常运行时长按 BOOT 5 秒会清除家庭 Wi-Fi 并恢复热点默认密码 `chylab123`，键位配置保留。
- 网页顶部现在有「配置」，可以新增、重命名、删除和切换。断网、重启或换浏览器后，配置从 S3-B 读回。
- Windows 控制页顶部可直接切换板上的配置。两组倍率按配置分别保存，可点击右侧数值输入，范围为 `0.25×` 到 `4.00×`。倍率切换由 S3-B 上报的游标或多功能状态决定。

## 五、构建环境检查

如果 CMake 报 `mbedtls/.../include is not a directory` 或提示 ESP-IDF 的 git 子模块缺失，说明 `.tools\esp-idf-v5.5.1` 下的 ESP-IDF 子模块没有取全。在该目录执行：

```bat
git submodule update --init --recursive
```

补齐后再构建；这不是本项目源码的问题。如果访问 GitHub 失败，需要先让这套 ESP-IDF 的组件源码可用。命令窗口里后续每条 `idf.py` 命令都要沿用已经设置好的 `IDF_PATH` 和 `IDF_TOOLS_PATH`。
