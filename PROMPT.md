# CH34X Linux 驱动重构提示词

先阅读当前工程，确认 USB 驱动的入口、SPI／I²C／GPIO 的实现、构建方式和现有改动。按下面的要求完成重构，保留与本轮任务无关的工作区改动。沟通时默认用简单的话说明结果，需要时再展开细节。

## 1. 整理目录和构建

- 将 `driver/` 中的文件移到仓库根目录，移除空目录。去掉 C 文件名中的 `ch34x_mphsi_master_` 前缀，得到 `usb.c`、`spi.c`、`i2c.c` 和 `gpio.c`。
- 将公共头文件改名为 `ch34x.h`，同步更新引用。根目录的 `Makefile` 应生成 `ch34x-mfd.ko`，加载、卸载和安装目标也使用新名称。
- 将 USB 驱动的注册名改为 `ch34x-mfd`，同步更新中英文 README 中的 `/sys/bus/usb/drivers/ch34x-mfd/` 路径和绑定示例。保留 SPI、I²C 和 GPIO 子设备的名称。

## 2. 用 MFD 和 component 框架重构驱动

- 让 `ch34x_usb_probe()` 按顺序查找端点、分配传输资源、初始化芯片和添加子设备，失败时逆序清理。只保留 CH347F 探测路径和实际用于命令收发的一对 bulk 端点，删去未使用的通道参数和重复的状态。SPI、I²C 和 GPIO 的控制器状态各自定义在对应的源文件中。USB 层把收到的中断报文交给 GPIO 解析。SPI 和 I²C 的可选外设示例通过 GPIO 提供的接口取得引脚中断号。
- 用 `module_usb_driver(ch34x_usb_driver)` 注册 USB 驱动，移除自定义的 `ch34x_init()` 和 `ch34x_exit()`。三个 platform 驱动由 USB 接口共享，在首个接口添加 MFD 子设备前注册，在最后一个接口移除子设备后注销。探测失败时也要释放对共享驱动的引用。
- USB 父驱动负责传输和拔插，用 MFD 创建 `ch34x-gpio`、`ch34x-spi` 和 `ch34x-i2c` 三个 platform 子设备。参考主线 Rockchip DRM，子驱动的 `probe()` 和 `remove()` 负责 `component_add()` 和 `component_del()`。各自的 `bind()` 准备控制器，分配的资源由 `unbind()` 清理。
- 父驱动在 component 锁外注册和注销控制器，避免 SPI、I²C 外设探测时重新获取同一把锁。先发布 GPIO、启动 USB 中断接收，再发布 SPI 和 I²C，使外设在探测时就能使用 GPIO 中断。失败或断开时停止传输，逆序注销已发布的控制器，再解绑组件并移除 MFD 子设备。Linux 6.8 及以后由 SPI 子组件的 devres 组释放 SPI 控制器的分配引用。
- USB 运行时只匹配 CH347F 的 `1a86:55de` 接口 `04`，并保持动态 USB ID 匹配关闭。保留 CH341 和 CH347T 的协议代码，暂不启用它们的 USB 匹配，在中英文 README 中标明未经验证。
- 移除 CH34X 系列以外的支持，清理 CH339W 和 CH9341C 的设备识别、协议实现、引脚配置和文档条目。更新中英文 README 中的构建命令、模块名和使用示例。

## 3. 清理类型别名、兼容分支、宏和日志

- 移除驱动源码自定义的 `typedef`，使用显式的 `struct` 和 `enum`。保留 SPI 协议结构体原有的字段顺序和打包方式。
- 移除 `LINUX_VERSION_CODE >= KERNEL_VERSION(...)` 中针对 `3.11.0`、`3.12.0`、`3.13.0`、`3.15.0`、`3.17.0` 和 `4.5.0` 的兼容分支，也移除 `LINUX_VERSION_CODE > KERNEL_VERSION(5, 0, 0)` 的判断。保留这些判断中面向较新内核的实现和其他版本判断。SPI 字长掩码统一用 `SPI_BPW_MASK(8)`，保留速率上下限。
- 移除 `DEV_ERR`、`DEV_DBG` 和 `DEV_INFO`。保留的日志直接使用 `dev_err()`、`dev_dbg()` 和 `dev_info()`。去掉函数进出、每次 GPIO 读写、中断状态、USB 端点枚举细节和重复的插拔提示。保留报错、控制器注册及固件版本诊断。
- 移除 `CHECK_PARAM` 和 `CHECK_PARAM_RET`，用普通 `if` 保留原有检查和返回值。GPIO 回调应先检查设备指针和引脚编号，再访问引脚。
- 移除 `DRIVER_AUTHOR`、`DRIVER_DESC` 和 `VERSION_DESC`，把原有作者、描述和版本直接写入 `usb.c` 中对应的 `MODULE_*` 声明。

## 4. 验证和提交

- 按根目录的 `AGENTS.md` 执行。每轮修改完成后，把新增要求和实际改动整合到本文的对应章节。
- 用目标内核头文件编译 `ch34x-mfd.ko`，检查模块信息和 USB 匹配范围。可选的 SPI／I²C 自动创建设备和 GPIO sysfs 路径也单独编译检查。
- CH347F 已接好，可以在用户态验证。确认设备身份后，检查驱动绑定、SPI／I²C／GPIO 控制器注册、8 路 GPIO 读取，以及解绑后重新绑定。有对应外设或中断信号时，再验证 SPI 和 I²C 实际收发及 GPIO 中断触发。汇报时分清编译通过、控制器注册成功和协议实测通过。
- 在 `codex/gpt-6.2-sol` 分支上工作。分支已存在时沿用，在用户授权提交后按功能拆分提交，例如框架重构、芯片支持清理、内核兼容清理、日志和宏清理、文档整理。只提交本任务相关改动。
