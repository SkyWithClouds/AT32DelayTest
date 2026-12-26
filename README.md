# Hitbox 输入延迟与回报率测试仪

AT32F405CCT7 负责触发按键、采集有线 USB 报文、计算统计量和提供 CDC 串口。可选的 SuperMini nRF52840 负责 BLE Central 和 HOGP。硬件接线以 [HARDWARE_SPEC.md](HARDWARE_SPEC.md) 为准。

> **接线前断电。** 子板 SN74LVC1G66 是非隔离模拟开关，两个按键焊盘相对测试仪地的电压都必须在 0～3.3 V 以内，严禁接 5 V 矩阵。测蓝牙 Hitbox 时，除 SW_A / SW_B 外必须额外接 GND 共地线。先接地再接按键线。

## 快速使用

1. 从 [Actions](https://github.com/SkyWithClouds/AT32DelayTest/actions/workflows/build.yml) 下载成功运行的 `AT32F405CCT7-firmware`，解压得到 `delay.bin`、`delay.elf` 和 Artery 许可文件。按下文通过 J2 烧录。
2. 主板 J2 USB-A 接 PC 供电并通信。J1 Type-C 接有线 Hitbox，不能对调。触发子板接 J4，SW_A 和 SW_B 并联到一个目标键的两端。有线连接由 USB 提供共地。
3. Windows 双击 `web\start_web.bat`。也可在仓库根目录运行 `python -m http.server 8000 --bind 127.0.0.1 --directory web`。用 Chrome 或 Edge 访问 [http://localhost:8000](http://localhost:8000)，选择“连接串口”。需要 Python 3、支持 Web Serial 的浏览器及 localhost 或 HTTPS 安全上下文。页面主动禁用 file://。关闭服务器窗口或按 Ctrl+C 即可停止服务。
4. 等主控的 2 秒 SWD 窗口结束，核对 HS/FS、HID/XInput 和端点周期。保持其他键和摇杆静止。若提示缺少基线，先手动按下并松开目标键。选择次数、脉宽、间隔和测试模式，点击“开始测量”。可用“停止测量”或 SW3 停止。CSV 保存逐样本数据，JSON 同时保存开始时间、参数、设备信息和汇总。通信日志保留最近 300 行。
5. 蓝牙测量需先刷写 U2 并额外从主板 J4.4 或 TP_GND 接到无线控制器 GND。开启蓝牙功能会复位 U2 并断开原连接。两阶段均通过后，令控制器进入 BLE 配对模式，扫描、选择 MAC 并连接。等到 HOGP 通知已订阅，再测量。没有焊接 U2 时可直接使用有线通道。

## AT32 云端构建

[工作流](.github/workflows/build.yml) 在 `main` 推送或手动触发时运行，环境为 `ubuntu-latest`。官方 [AT32F402_405_Firmware_Library](https://github.com/ArteryTek/AT32F402_405_Firmware_Library/tree/b7892df432e2fded996626a4c9363a7ffba62171) 固定在 `b7892df432e2fded996626a4c9363a7ffba62171`，检出到 `firmware/at32/lib/artery`。启动汇编和链接脚本源于该版本 GCC 模板，许可见 [Artery-LICENSE.md](firmware/at32/lib/Artery-LICENSE.md)。

工作流在仓库根目录执行以下命令。CMake 也接受 `-DARTERY_SDK=/absolute/path/to/AT32F402_405_Firmware_Library` 指定已有源码树。

```sh
sudo apt-get update
sudo apt-get install -y --no-install-recommends gcc-arm-none-eabi libnewlib-arm-none-eabi cmake ninja-build
cmake -S firmware/at32 -B build/at32 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/arm-none-eabi-gcc.cmake -DCMAKE_BUILD_TYPE=Release
ninja -C build/at32
arm-none-eabi-size build/at32/delay.elf
python3 tests/check_image.py build/at32/delay.bin
```

编译使用 Cortex-M4F 硬浮点和 newlib-nano。链接地址为 `0x08000000`，Flash 256 KiB，RAM 102 KiB，预留 8 KiB 栈与 2 KiB 堆。体积表的 text + data 近似 Flash 占用，data + bss 含链接脚本预留区域。裸机 `nosys` 可能提示未实现文件系统调用，设备通信使用官方 CDC 端点。工作流还运行 [原生回归测试](tests/engine.c)，验证描述符、CRC、回绕、超时、统计、无线时间戳以及 8 kHz 合成间隔。检查二进制的初始栈顶和复位向量后，使用 `actions/upload-artifact@v4` 上传。

```sh
gh run list --branch main --workflow build.yml --limit 5
gh run watch RUN_ID --exit-status
gh run view RUN_ID --log-failed
gh run download RUN_ID -n AT32F405CCT7-firmware -D build/at32
```

## AT32 烧录与恢复

- 断开 J1，J2 接 PC。按住 SW2（BOOT0），短按 SW1（AT_RST），再松开 SW2。用设备管理器或 `dfu-util -l` 确认系统 DFU 的 VID:PID 为 `2e3c:df11`。这是 ROM 启动模式，应用正常运行时枚举为 CDC。Windows 的 WinUSB 驱动只绑定 DFU 接口。
- 准备好 `dfu-util` 后从仓库根目录运行 `scripts\flash_at32_dfu.bat "build\at32\delay.bin"`。脚本限定 DFU 模式及 VID/PID，检查文件长度，用 alt 0 向 `0x08000000` 写入。若该 ROM 或工具不支持 DfuSe 地址命令，请使用 [Artery ISP Programmer](https://arterychip.com/download/TOOL/UM_ISP_Programmer_EN.pdf) 的 USB DFU，选择相同 BIN 地址。不要把 ELF 当作 BIN 写入。
- 完成后确认 BOOT0 已释放，再按 SW1。J4 依次为 3V3、SWDIO、SWDCLK、GND，没有 NRST。备份调试请在复位后 2000 ms 内连接，必要时断开触发子板 R2。使用 SWD 时拆下按键线，避免调试脉冲触发按键。

## nRF52840 构建与 UF2

本次只交付源码与配置，未安装 NCS 工具链、未编译 nRF、未生成 UF2。目标固定为 **nRF Connect SDK v2.6.2**，其 [west 清单](https://github.com/nrfconnect/sdk-nrf/blob/v2.6.2/west.yml) 使用 Zephyr `v3.5.99-ncs1-2`。工程自带适用于该版硬件模型的 `boards/arm/nice_nano_v2`，由应用的 BOARD_ROOT 引入。无需外部 ZMK 或其他开发板包。

在已经激活 v2.6.2 工具链、设置 ZEPHYR_BASE 的 NCS 终端，以本仓库根目录为当前路径执行以下命令。若使用独立 NCS 工作区终端，也可将 `-s` 和 `-d` 参数换成绝对路径。

```sh
west build -p always -b nice_nano_v2 -s firmware/nrf52840 -d build/nrf52840
```

`prj.conf` 已启用 `CONFIG_BUILD_OUTPUT_UF2=y`，自动生成 `build/nrf52840/zephyr/zephyr.uf2`，族 ID 为 `0xada52840`。板级分区按常见 Adafruit UF2 / nice!nano v2 布局定义，应用范围 `0x26000..0xEBFFF`，NVS 绑定区 `0xEC000..0xF3FFF`，从 `0xF4000` 起保留给引导程序。先核对实际模组的 INFO_UF2.TXT 和应用起址。若布局不同，应先适配分区，避免覆盖引导程序。双击 SW4 进入 UF2，连接 **U2 自带 USB-C**，将 UF2 拖到出现的磁盘，等待自动重启。

## 引脚与时钟

| 接口 | 固件行为 |
|---|---|
| PF0/PF1 | HEXT 12 MHz，主 PLL 12 × 72 ÷ 1 ÷ 4 = 216 MHz，PLLU 864 ÷ 18 = 48 MHz 供 FS。HS PHY 选 HEXT ÷ 1，启用 OTGHSPHY 和 OTGHS 时钟，由内置 PHY 锁定 480 MHz。 |
| J2 / OTGFS1 | PA11/PA12 为 CDC Device。VBUSIG 固定 1，PA9 浮空读取 R18/R19 分压，不开内部下拉。 |
| J1 / OTGHS1 | 独立 HS PHY，25 脚 R 接 12 kΩ，26/27 为 D−/D+。PA8 默认低，Host 初始化且 PA9 见 VBUS 后才开 MT9700。异常断开、控制器过流标志、枚举超时或 HOST_RESET 后关断至少 500 ms 再初始化。 |
| PA14 / PB1 | PA14 保持 SWDCLK 2000 ms 后预置低并改推挽。高电平导通模拟开关。无线自动触发时 PB1 同步上升，保持约 20 µs。TMR2 单次中断松键。 |
| PA0 / PB12 / PC13 | SW3 低电平连续 20 ms 松键并停止。蓝灯低亮，未接慢闪，已接常亮，测量快闪。绿灯低亮，未检测灭，自检中或失败快闪，通过慢闪，HOGP 已就绪常亮。 |
| PA4 / PA5 / PA6 / PA7 | 分别接 P0.17 CSN、P0.20 SCK、P0.22 MISO、P0.24 MOSI。CSN 空闲高，模组启用内部上拉。SPI Mode 0，MSB 先行。 |
| PB0 / PB1 / PB2 | 分别接 P1.00 RF_IRQ、P0.11 SYNC_SOF、U2.23 RST。PB0 上升沿 EXINT0 并复查电平。PB2 在切换到输出前设置开漏，释放时为高阻。 |

J2 是主电源入口，主板独立 LDO 供电。U2.25 由 D1 后的 RAW 供电，U2.22 维持 NC，P0.13 保持高阻。MT9700 的 R7 6.8 kΩ 对应约 1 A 限流，C12 为 100 µF。此限流值不代表 PC 端口允许抽取 1 A。硬件表未给出 MT9700 故障反馈线，固件只能处理 OTG 报告的过流或掉线，不能直接读出 MT9700 电流。反复掉电请断开 J1，先查负载和供电。

## 自检与双 MCU 协议

[共享头文件](firmware/common/link.h) 定义每次片选传输 88 字节。多字节整数为小端，按顺序是 magic `uint16=0x4E52`（线上 52 4E）、op 和 seq 各 1 字节、len 2 字节、payload 80 字节、CRC 2 字节。CRC16-CCITT 使用 0x1021、初值 0xFFFF、无反射、无末异或，覆盖前 86 字节及零填充。校验向量 `123456789` 为 `0x29B1`。

- SPIS 使用 Zephyr [Nordic SPIS 驱动](https://github.com/nrfconnect/sdk-zephyr/blob/v3.5.99-ncs1-2/drivers/spi/spi_nrfx_spis.c) 和 EasyDMA。发送前需装载整帧，故当前事务同时读出之前准备的帧。`CMD_READ=0` 只读不回，空闲帧也有合法 CRC。队列或已装载的事件未清空时 RF_IRQ 保持高。首次读取可能只拿到预装空闲帧，AT32 按 IRQ 再读，事务之间留 450 µs。P1.00 在 main 入口先设为推挽低。
- `BT_CHECK` 立即撤销蓝牙权限，CS 保持高，PB2 开漏低 10 ms，释放后等待 100 ms。PA6、PB0 各按上拉、下拉顺序等待 120 µs 再采样。MISO 必须为高/低，IRQ 必须为低/低。MISO 高阻只能排除死短路，不能证明焊接。IRQ 对地短路与主动低在本阶段不可区分，须继续检查协议响应和 IRQ。
- 恢复 PA6 复用和 PB0 EXINT0 后以 2 MHz 做三轮独立 WHOAMI，请求与响应匹配序号。逐次检查帧、CRC、[FICR.INFO.PART](https://docs.nordicsemi.com/r/bundle/ps_nrf52840/page/ficr.html) 读出的 0x00052840、固件主版本 1、BLE 就绪和真实身份地址。任一失败立即锁定。运行时 4 MHz，定期查询状态，失联或持续坏帧撤销权限并停止无线测试。
- 命令 1～6 依次为 WHOAMI、开始扫描、停止扫描、连接、断开、状态。事件 0x81～0x84 依次为扫描结果、输入、BLE 状态和队列/命令错误。扫描缓存保留 BLE 地址类型，连接前先扫描。MAC 在线上按 Zephyr 内部字节序，串口按常用大端文本显示。优先列出广播 0x1812 或名称匹配的设备。
- 无屏无键的 Just Works 配对请求 L2 加密，使用 Settings/NVS 保留 bond。发现 0x1812 后对有 Notify 属性的 0x2A4D Input Report 逐个发现和写入 CCCD，订阅完成再发连接事件。通知回调首先读取 1 MHz TIMER3 和同步序号。按压上升沿记为 epoch 起点，报告携带模组原始时间及相对该沿的微秒数。主控按同一 epoch 加上本地 t0 重建到达时间，丢弃过期样本。该方法消除 SPI 排队时间，仍包含 GPIO 中断、两端时钟误差及 BLE 栈处理开销。

## PC 协议与算法

CDC 线编码 115200、8N1。UTF-8 NDJSON，一行一条，换行结尾。命令为扁平 JSON 对象，键及指令参数使用无转义 ASCII，数字为非负十进制整数，单行最多 511 字节。每条返回 `ack`，包含 cmd、ok、err、data。自检结论看 `bt_check`，连接结果看 `event`，不能仅凭接收命令的 ack 判断成功。程序只自动重试一次 PING/GET_INFO/GET_STATUS。固件独立拦截未验证的所有蓝牙操作。

```jsonl
{"cmd":"PING"}
{"cmd":"GET_INFO"}
{"cmd":"GET_STATUS"}
{"cmd":"START_TEST","channel":"wired","samples":100,"pulse_ms":20,"min_gap_ms":45,"max_gap_ms":95,"test_mode":"both"}
{"cmd":"STOP_TEST"}
{"cmd":"HOST_RESET"}
{"cmd":"BT_CHECK"}
{"cmd":"BT_SCAN","duration_ms":5000}
{"cmd":"BT_CONNECT","mac":"C0:12:34:56:78:9A"}
{"cmd":"START_TEST","channel":"ble","samples":100,"pulse_ms":20,"min_gap_ms":45,"max_gap_ms":95,"test_mode":"latency"}
{"cmd":"BT_DISCONNECT"}
{"cmd":"START_TEST","channel":"wired","samples":100,"test_mode":"polling","trigger":"manual"}
```

- `samples` 1～1000，`pulse_ms` 1～250，间隔要求 1 ≤ min < max ≤ 1000 ms，扫描 500～60000 ms。模式为 latency、polling、both。默认自动触发。仅 polling 支持额外的 `trigger:"manual"`，此时 PA14 不动作，脉宽参数作为观察窗口长度。仅回报率模式的样本数表示完成的窗口数，延迟为 null。
- DWT CYCCNT 以 216 MHz 计数，在关中断的短临界区做无符号差累加，SysTick 每毫秒维护一次，再除 216 得到单调 64 位微秒。每轮等待由带时间熵的 xorshift32 在闭区间内按微秒取值，随后触发。以最后静态报告作为基线，各 ID 独立。t0 拉高，首个不同报告为 t1，t2 实际松键，同 ID 首个恢复报告为 t3。按下和松开分别计算 t1−t0、t3−t2，单边截止 250 ms。超时不计入延迟统计。
- `sample` 流包含 seq、channel、press_us、release_us、valid、timeout、report_hex 和实时 measured_hz。Xbox 360 报文还解出 buttons、lt、rt 和四个有符号轴。完成或中止均发 `summary`，只计已结束轮次。中位数偶数时取中间两项平均，P95/P99 采用最近秩，标准差按总体计算。无有效数据用 null。
- HS 声明周期为 125 × 2^(bInterval−1) µs，FS 为 1000 × bInterval µs。USB 中断处理完成即记录到达时刻并按帧重新提交，NAK 不算数据。实测使用连续有效报文间隔 0 < dt ≤ 20000 µs，Hz = 1,000,000 / 平均 dt，同时报告最小、中位、平均、最大间隔。只在变化时发包的设备可能没有连续数据，显示“—”。手动连按可增加活跃报文。BLE 的 Hz 表示通知到达率，无 USB 端点上限。

## 实板验收与排障

| 顺序 | 检查与期望结果 |
|---|---|
| 1. 主控独立上电 | 在未装 U2 的板上只接 J2。检查 3V3、PA9 约 2.98 V、CDC、PING 与 GET_INFO。示波器确认 PA8 在 Host 初始化后才升高，PA14 前 2 秒未切输出，随后为低。 |
| 2. 无模组门禁 | BT_CHECK 应因 RF_IRQ 悬空失败。直接发 BT_SCAN、BT_CONNECT 和蓝牙 START_TEST 均应返回失败。有线仍工作。不要在已焊的板上带电拆装 U2。 |
| 3. 有线采集 | 分别接 FS HID、HS HID 和 Xbox 360 XInput，检查端点、协议、断开及重上电。用分析仪核对 HS bInterval=1 的 125 µs IN 请求间隔。无连续成功 IN 数据时不应声称设备有 8000 Hz 实测回报。 |
| 4. 物理触发 | 接好合规焊盘，先测 3 轮。核对脉宽、抖动、按下/松开曲线。断开按键线验证超时。用 SW3 和网页分别中止，确认 PA14 立即回低。 |
| 5. 模组与 BLE | 刷 U2 后上电。核对 PB2 脉冲、P1.00 空闲低、PA6 高阻、CS、SCK 和三次 WHOAMI。接额外地线，检查扫描、配对、断开重连、掉电后 bond 及 PB1 同步沿。 |
| 6. 结果一致性 | 比对原始日志、导出和汇总，检查热拔插及离线重新连接。可在已有 Playwright 和 Chrome 的环境运行 `python tests/web_smoke.py` 复现浏览器模拟串口测试。 |

| 错误 | 排查 |
|---|---|
| ERR_NRF_NOT_SOLDERED | 依据 detail 区分 MISO 恒低/恒高、IRQ 悬空/恒高或全 00/FF。检查 RAW、RST、SPIS、模组固件和焊点。 |
| ERR_SPI_TIMEOUT / ERR_SPI_BAD_CRC | 检查 P0.17 上拉、SPI 方向、470 Ω 串阻、IRQ、实际频率和固件组合。若模组引导程序停留超过 100 ms，阶段 1 也可能失败。 |
| ERR_BLE_NOT_READY / ERR_BT_CHECK_REQUIRED | 先核对模组版本、蓝牙初始化、NVS 和供电，再执行完整自检。经典蓝牙、需要输入配对码的设备及专有 2.4 GHz 接收器不属于 HOGP。 |
| ERR_NO_BASELINE / 大量超时 | 手动按下松开一次，确认模拟开关接点和共地。排除连续变化的计数器、摇杆噪声和其他键干扰。增大脉宽，确保至少跨过一个报告间隔。 |
| ERR_USB_ENUM / ERR_OVERCURRENT | 核查 J1 数据线、PHY 参考电阻、CC、负载和设备模式。排除短路后用 J1 重新上电。 |
| ERR_USB_BACKLOG / ERR_CDC_BACKLOG / ERR_NRF_EVENT | 队列拥塞或命令异常，检查串口是否被占用、报文长度与模块连接，降低触发密度后重测。 |

## 工程假设与决策

1. **SPI1 分频限制。** 216 MHz 固定系统时钟需要总分频 108 和 54。[官方 SPI 分频表](https://github.com/ArteryTek/AT32F402_405_Firmware_Library/blob/b7892df432e2fded996626a4c9363a7ffba62171/libraries/drivers/inc/at32f402_405_spi.h) 与 [CRM 分频表](https://github.com/ArteryTek/AT32F402_405_Firmware_Library/blob/b7892df432e2fded996626a4c9363a7ffba62171/libraries/drivers/inc/at32f402_405_crm.h) 无此组合。为保留 216 MHz、原布线和 R6 频率，`spi_bus.c` 在 SPI1 引脚上用 TMR1 和三路 DMA 实现 Mode 0 主机，**未使用 SPI1 硬件移位器**。PA6 复用输入，读取 GPIO IDT，PA5/PA7 用 GPIO SCR 原子写。定时器周期 108/54 个时钟，溢出置 SCK，比较 1 采 MISO，半周期比较 2 拉低并更新 MOSI。频率为定时器设计值，须用逻辑分析仪核实高 USB 负载下的边沿、占空比和建立时间，不能把编译通过当作电气验收。
2. J1 面向单个直连 HS/FS 设备，使用首个配置、备用设置 0，优先 XInput，其次 HID 游戏设备和键盘。配置描述符上限 512 字节，单事务普通 Interrupt IN，主 USB 报告最长 1024 字节，额外 ID 最长 64 字节，每通道共 8 个基线。未实现 Hub、每微帧多事务高带宽端点、Xbox One GIP 或厂商专有解密。XInput 使用共享枚举、`C1 01 0100` 厂商 IN 请求、可用时的 LED OUT 和 `00 14` 头的 20 字节输入，参考 [Linux xpad 驱动](https://code.googlesource.com/linux/torvalds/linux/+/f24ba334afafc70c3149e9db9c0cf8ecc6d52a09/drivers/input/joystick/xpad.c)。HID 使用报告 ID 与原始字节差异。含持续递增序号的私有格式需专门的字段掩码。
3. U2 按 SuperMini 兼容板、RC 低频时钟、单 BLE 连接、最多 8 个可通知输入特征和每报告 64 字节配置。使用 [Zephyr GATT 客户端接口](https://github.com/nrfconnect/sdk-zephyr/blob/v3.5.99-ncs1-2/include/zephyr/bluetooth/gatt.h)。曝光的 MAC 为本地 BLE 身份地址。板型、UF2 分区、引导延时需与实际克隆板核对。
4. 有线时间边界是主控触发到 USB 完成中断，无线时间边界是同步沿到通知回调。回报率表示有效输入报文到达率，和总线请求频率分开显示。CI 覆盖 AT32 构建、向量和合成输入，浏览器测试用模拟串口。nRF 编译、DFU 兼容性、双端 USB 枚举、功耗及实际延迟仍需实板验收。
