# HTC 5G Hub · HOGP v3r2 实验补丁 / Experimental companion

## 项目定位 / Scope

**中文：** 这是 HTC 5G Hub 的实验性用户态蓝牙补丁，不是新的内核驱动，也不是正式版更新。这里提供补丁源码、离线测试、Magisk 模块示例，以及配套的 GPL v0.1.1 内核驱动包和对应源码。**不分发 HTC 原厂蓝牙库或含该库的完整 HOGP 覆盖模块。** 开发与实机记录见[中英文工作日志](V3R2-工作日志.md)。

**English:** This is an experimental userspace Bluetooth patch for the HTC 5G Hub, not a new kernel driver or an update to the stable release. It includes patch source, offline tests, a Magisk module example, and the companion GPL v0.1.1 kernel driver package with its corresponding source. **The HTC firmware library and the complete HOGP overlay containing it are not distributed here.** See the [bilingual work log](V3R2-工作日志.md) for development and device-test results.

## 构建与复现（不是一键安装包） / Build and reproduction (not a one-click installer)

1. **中文：** 使用从你自己设备的匹配固件取得的原厂 `libbluetooth_qti.so`。补丁工具校验完整 SHA-256；不要用其他固件版本或来源不明的库替代。

   **English:** Use the original `libbluetooth_qti.so` from your own device's matching firmware. The patcher verifies its full SHA-256; do not substitute another firmware revision or an untrusted library.
2. **中文：** 在 Linux 上设置 `HOGP_TOOLCHAIN`（Android NDK 的 clang、链接器、objcopy 所在目录）、`HOGP_NM`（AArch64 nm 的路径）和 `HOGP_STOCK`（本地原厂库路径），再执行 `bash patch-src/build_injected.sh`（需要 Python 3）。静态测试还需 Capstone、pyelftools，模拟测试另需 Unicorn；测试使用同一个 `HOGP_STOCK`。

   **English:** On Linux, set `HOGP_TOOLCHAIN` (the Android NDK bin directory containing clang, the linker, and objcopy), `HOGP_NM` (the AArch64 nm executable), and `HOGP_STOCK` (the path to the stock library). Run `bash patch-src/build_injected.sh` with Python 3. The static verifier requires Capstone and pyelftools; the emulator also requires Unicorn. Use the same `HOGP_STOCK` for testing.
3. **中文：** 构建前，可通过 `HOGP_TARGET_BYTES` 填写你自己已配对的 LE HID 设备地址，格式为用逗号分隔的六个字节。默认值是测试用占位地址；参考模拟测试使用默认值。改地址后，编译生成的代码长度可能不同，需要重新核对静态布局和运行行为。本补丁不是通用手柄兼容方案。

   **English:** Before building, `HOGP_TARGET_BYTES` can be set to the six comma-separated address bytes of your own paired LE HID device. The default is a synthetic placeholder used by the reference emulator tests. Changing the address can change the compiled code length; recheck the static layout and runtime behavior. This is not a generic controller compatibility patch.

## Magisk 模块与回退 / Magisk module and rollback

**中文：** 如需在本地复现覆盖模块，把你构建的候选库放在 `system/lib64/libbluetooth_qti.so`，在模块根目录放入示例 `module.prop` 和 `service.sh`。启动守卫需要在状态目录中明确设置 `guard.armed`，且不会主动重启。实机试验前应核对内核与固件、验证回退路径，并确保只启用一个替换蓝牙库的覆盖模块。示例不是正式版安装说明。

**English:** To reproduce the local overlay layout, put your locally built candidate under `system/lib64/libbluetooth_qti.so`, with the example `module.prop` and `service.sh` at module root. The boot guard needs an explicit `guard.armed` marker in its state directory and never reboots. Before device testing, verify the kernel and firmware, confirm a recovery path, and ensure exactly one Bluetooth library overlay is active. The example does not replace the stable release instructions.

## 配套驱动包 / Companion driver package

**中文：** 公开驱动 ZIP 沿用 HTC 4.14.83 对应的 Magisk 自动加载布局。公开 `.ko` 去除了调试段，并原位缩短了一处诊断用源码路径，没有重新布局 ELF 各段。因此它的哈希与实机测试用的本地归档不同：**公开二进制只做了离线核对，没有装到实机测试**。对应的 GPL 源码 ZIP 含未改动的 v0.1.1 构建源码、测试和许可证。请勿同时加载新旧驱动。公开交付不包含设备地址、本地构建路径或原始实机日志。

**English:** The public driver ZIP uses the existing Magisk autoload layout for the matching HTC 4.14.83 kernel. The public `.ko` was stripped of debug sections, and one diagnostic source pathname was shortened in place without relocating ELF sections. Its hash differs from the local archive tested on the device: **the public binary was checked offline and was not loaded on the device**. The corresponding GPL source ZIP contains the unchanged v0.1.1 build sources, tests, and license. Do not load old and new drivers simultaneously. Peer addresses, local build paths, and raw device logs are not included in the public delivery.
