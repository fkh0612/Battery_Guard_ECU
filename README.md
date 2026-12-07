# Battery Guard ECU — 12V 车载智能电源管理与馈电保护节点

基于 **正点原子 ATK-DLMP157（STM32MP157D，Dual Cortex-A7 + Cortex-M4）** 构建的车载 12V 智能电源管理与保护 ECU 节点工程。涵盖从底层 Bootloader（TF-A / U-Boot）、Linux 内核裁剪移植、Buildroot 最小根文件系统定制，到多总线内核驱动（I2C / SPI / CAN FD / Watchdog / Input）与车规 LVGL 仪表的全栈嵌入式 Linux BSP 开发。

---

## 当前工程进度

- [x] **阶段一：Board Bring-up 与基础系统移植（已完成）**
  - **TF-A (`tf-a-stm32mp-2.2.r1`)**：裁剪并适配 `stm32mp157d-atk` 设备树（电源管理、DDR、SDMMC/eMMC），构建 `serialboot` 与 `trusted` 启动镜像。
  - **U-Boot (`u-boot-stm32mp-2020.01`)**：移植 `stm32mp15_atk_trusted_defconfig` 与 `stm32mp157d-atk` 设备树，打通板级外设初始化与内核引导链路。
  - **Linux Kernel (`linux-stm32mp-5.4.31`)**：裁剪并定制 `stm32mp1_atk_defconfig` 及 `stm32mp157d-atk.dts/.dtsi`，成功引导内核启动。
  - **Rootfs (`Buildroot 2020.02.6`)**：定制 `stm32mp157d_atk_defconfig`（Cortex-A7 NEON-VFPV4、外部 ARM GCC 9.2 工具链、`mdev` 动态设备管理、`kmod` 模块工具，并修复高版本宿主机 glibc 2.34+ 下 `m4`/`fakeroot` 编译兼容问题），制作最小可启动 `ext4` 根文件系统，开发板完整启动验证通过。
- [ ] **阶段二：核心 BSP 驱动与车载子系统开发（进行中）**
  - `battmon.ko`：基于 `i2c_driver` + `regmap_i2c` 的 TI INA226 驱动、`ALERT` 引脚 `threaded_irq` 毫秒级硬件告警、单调时钟欠压兜底与启动瞬态跌落防误切、per-fd 字符设备。
  - `mpu9250_guard.ko`：基于 `spi_driver` + `regmap_spi` + `hwmon` 的碰撞紧急断载（>3g）、行车/驻车振动识别与节点板温监控。
  - 双路 **CAN FD**（`m_can` + SocketCAN，500K/2M）整车网关双向通信与 `bus-off` 自恢复、`IWDG2` 硬件看门狗、`gpio-keys` Input 子系统。
- [ ] **阶段三：用户态守护进程 `battd`、LVGL 仪表 `battui` 与 24h 浸泡测试**

---

## 目录结构

```text
Battery_Guard_ECU/
├── tf-a_image/      # ST TF-A 2.2.r1 源码、补丁、Makefile.sdk 及 stm32mp157d-atk 设备树
├── uboot_image/     # ST U-Boot 2020.01 源码、stm32mp15_atk_trusted_defconfig 及板级设备树
├── linux_image/     # ST Linux 5.4.31 内核源码、stm32mp1_atk_defconfig 及 stm32mp157d-atk 设备树
├── buildroot/       # Buildroot 2020.02.6 源码、宿主机兼容补丁及 stm32mp157d_atk_defconfig
└── images/          # STM32CubeProgrammer 烧录配置 (emmc.tsv) 与已编译 TF-A / U-Boot 引导镜像
```

---

## 快速构建参考

> 交叉编译工具链：`gcc-arm-9.2-2019.12-x86_64-arm-none-linux-gnueabihf`

1. **TF-A 编译**
   ```bash
   cd tf-a_image/tf-a-stm32mp-2.2.r1-r0
   make -f Makefile.sdk all
   ```
2. **U-Boot 编译**
   ```bash
   cd uboot_image/u-boot-stm32mp-2020.01-r0/u-boot-stm32mp-2020.01
   make ARCH=arm CROSS_COMPILE=arm-none-linux-gnueabihf- stm32mp15_atk_trusted_defconfig
   make ARCH=arm CROSS_COMPILE=arm-none-linux-gnueabihf- DEVICE_TREE=stm32mp157d-atk all -j$(nproc)
   ```
3. **Linux Kernel 编译**
   ```bash
   cd linux_image/linux-stm32mp-5.4.31-r0/linux-5.4.31
   make ARCH=arm CROSS_COMPILE=arm-none-linux-gnueabihf- stm32mp1_atk_defconfig
   make ARCH=arm CROSS_COMPILE=arm-none-linux-gnueabihf- uImage dtbs LOADADDR=0xC2000040 -j$(nproc)
   ```
4. **Buildroot 根文件系统编译**
   ```bash
   cd buildroot/buildroot-2020.02.6
   make stm32mp157d_atk_defconfig
   make -j$(nproc)
   ```
