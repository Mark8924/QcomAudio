# QcomAudio

> [!CAUTION]
> **分发声明：请勿将本项目及其发布文件发布或转载至酷安，严禁使用任何中国的网盘进行分发。**

Qualcomm SM8550 ADSP PIL, AudioReach / WCD9380 / 6× Cirrus Logic CS35L43 audio driver, and ADSP `battmgr` / UCSI / Xiaomi MiPPS charging bridge (`QcomAudio.inf`, v2.2.9.0) for Windows 11 ARM64 on Xiaomi Pad 6S Pro (`sheng`).

## Contents

- **Audio Stack** (`src/qcom_audio.cpp`, `src/qcom_aud_hw.c`, `src/qcom_lpass_proto.h`, `src/cirrus_fw.h`):
  - ADSP AudioReach DSP pipeline, WCD9380 codec, and 6× CS35L43 speaker amplifiers
- **ADSP Subsystems, Battery Manager & UCSI** (`src/qcom_battmgr_mipps.c`, `src/qcom_qrtr_servloc.c`, `src/winsheng_battmgr_ipc.h`, `src/scm_arm64.S`):
  - ADSP PIL bring-up, pre-PAS SMP2P handshakes, QRTR service locator, RPMh USB rails alignment, immediate UCSI/FG1 bring-up, Xiaomi MiPPS fast-charging auth, and IPC v2 bridge to [`SharkyWoA/QcomPower`](https://github.com/SharkyWoA/QcomPower)
- **Host Unit Tests**: `tests/test_battmgr_ucsi_host.c` (ASan+UBSan CI verified)

Part of [`SharkyWoA/SharkyWoA-sheng`](https://github.com/SharkyWoA/SharkyWoA-sheng).

## License

This project is free software: you can redistribute it and/or modify it under the terms of the **GNU Affero General Public License** as published by the Free Software Foundation, either **version 3** of the License, or (at your option) any later version (`AGPL-3.0-or-later`).

This program is distributed in the hope that it will be useful, but **WITHOUT ANY WARRANTY**; without even the implied warranty of **MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE**. See the [LICENSE](LICENSE) file for the full GNU Affero General Public License v3.0 text.
