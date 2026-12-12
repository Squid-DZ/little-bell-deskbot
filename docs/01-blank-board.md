# 第 01 阶段 · 空板启动

本阶段的目标是让电脑编译出固件，把固件写到 ESP32-S3 的 Flash，再从串口看到程序输出。只用开发板和一根支持数据传输的 USB-C 线，暂时保持外设断开。

## 1. 在 ESP-IDF PowerShell 中编译

打开你已经安装的 ESP-IDF v6.1.1 PowerShell 快捷方式。在同一个窗口输入以下命令。

```powershell
Set-Location -LiteralPath 'D:\squid pro\little-bell-deskbot'
$env:PYTHONUTF8 = '1'
idf.py --version
idf.py build
```

预期版本为 `ESP-IDF v6.1.1`。编译成功后会出现 `Project build complete`，固件文件在 `build/little_bell_deskbot.bin`。`sdkconfig.defaults` 为第一次构建提供 `esp32s3` 目标、16 MB Flash 和 UART 控制台设定。构建会生成 `sdkconfig`。本阶段只用芯片内部 RAM。

对照 Node.js 项目理解，`idf.py build` 是这里的构建入口，CMake 负责描述组件和依赖。ESP-IDF 完成启动后调用 `main/main.c` 的 `app_main()`。`vTaskDelay()` 让当前任务等待，CPU 可以在此期间运行其他任务。

## 2. 找到 CH343 串口

1. 开发板拔掉时，打开 Windows **设备管理器 → 端口 (COM 和 LPT)**，看一眼现有端口。
2. 用 USB-C 数据线插上开发板，查看新出现的端口。通过微雪板上的 USB 集线器，同一根线可能出现两个 COM 口。选择名称含 `USB-Enhanced-SERIAL CH343` 的口，记下括号里的编号。固件的日志配置为通过 UART 输出。 [微雪串口说明](https://docs.waveshare.com/ESP32-S3-DEV-KIT-N8R8/FAQ)
3. 如果只看到 Espressif 原生 USB 口，先查设备管理器里是否有驱动异常的 CH343。若两个口都没出现，先替换为确认能传文件的 USB 线，再试电脑上的另一个 USB 口。 [ESP-IDF 串口连接说明](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/establish-serial-connection.html)

## 3. 烧录并查看日志

烧录会覆盖板上的出厂程序。把下面的 `COM7` 换成你的 CH343 端口号，然后在上述 PowerShell 窗口执行。

```powershell
idf.py -p COM7 flash monitor
```

`flash` 写入启动引导、分区表和应用程序。`monitor` 随后打开串口，作用类似查看运行中的 Node.js 服务日志。看到一条 `Little Bell Deskbot started`，随后至少连续三条 `Heartbeat`，第 01 阶段就通过了。退出监控按 `Ctrl+]`。

如果提示端口被占用，关掉占用它的串口工具和之前打开的监控窗口。如果烧录成功但看不到输出，先核对端口名称，保持监控开启，再按一次板上的复位键。若卡在 `Connecting...`，把最后几行错误和设备管理器里的端口名称发回来，便于区分驱动、端口和下载模式问题。

## 应用写入途中断线时

本机的 `COM3` 是 CH343 USB 转串口，`COM4` 是 ESP32-S3 原生 USB Serial/JTAG。首次经 `COM3` 以 460800 烧录时，引导程序和分区表通过校验，应用写到 19.5% 时掉线。`Failed to start stub flasher` 出现在自动重连后。改用 115200 再试 `COM3` 遇到 `Write timeout`。

已实测的恢复方式是用 `COM4` 烧录，用 `COM3` 读取 UART 日志。以下命令从项目根目录的 ESP-IDF PowerShell 执行，使用构建生成的 `flash_args`。COM 编号变化时，以设备管理器为准。 [乐鑫 ESP32-S3 烧录排错指南](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/troubleshooting.html)

```powershell
Push-Location build
try {
    python -m esptool --chip esp32s3 --port COM4 --baud 115200 --before usb-reset --after hard-reset write-flash '@flash_args'
} finally {
    Pop-Location
}
```

看到三个镜像都通过 `Hash of data verified` 后，用 `idf.py -p COM3 monitor` 查看日志。若要从第一行开始看，打开监控后按一次板上的复位键。

## 验证记录

| 检查项 | 结果 |
| --- | --- |
| 2026-12-12 · 本机 ESP-IDF 环境 | 通过用户提供的 PowerShell profile 加载 `D:\esp\v6.1.1\esp-idf`，`idf.py --version` 返回 `ESP-IDF v6.1.1` |
| 2026-12-12 · 编译 | 沙箱内启动编译器失败，通过宿主环境重试后构建成功，生成 `build/little_bell_deskbot.bin` |
| 2026-12-12 · 烧录 | 原生 USB `COM4` 完成三个镜像写入及校验 |
| 2026-12-12 · 板上运行 | CH343 `COM3` 以 115200 连续收到 17 条 `Heartbeat`，相邻时间戳间隔 1000 ms |

工程结构取自本机 ESP-IDF 的 `examples/get-started/hello_world`，应用替换为持续输出状态的版本。 [ESP-IDF v6.1.1 入门指南](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/get-started/index.html)
