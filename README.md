# FluxMeshCast OBS Plugin

**OBS Studio × FluxMeshCast · 直接共享 OBS 画面与混音**

[![OBS Studio](https://img.shields.io/badge/OBS%20Studio-30.0%2B-302E31)](https://obsproject.com/)
![Platform](https://img.shields.io/badge/Windows-x64-0078D4)
[![License](https://img.shields.io/badge/License-GPL--2.0--or--later-blue)](LICENSE)

FluxMeshCast OBS Plugin 将 OBS Studio 的主画布（节目输出）直接提供给同一台电脑上的 FluxMeshCast，无需开启 OBS 推流、录制、虚拟摄像头或投影窗口。

## 下载

| 安装方式 | 下载 |
| --- | --- |
| Windows x64 安装程序（推荐） | [EXE 安装包 v0.2.0](https://download.fmc.yueliansoft.com/plugins/obs/releases/v0.2.0/fluxmeshcast-obs-setup-x64.exe) |
| OBS 便携版 | [ZIP 插件包 v0.2.0](https://download.fmc.yueliansoft.com/plugins/obs/releases/v0.2.0/fluxmeshcast-obs-x64.zip) |
| 校验文件 | [SHA-256 校验值](https://download.fmc.yueliansoft.com/plugins/obs/releases/v0.2.0/SHA256SUMS.txt) |

[最新版本信息](https://download.fmc.yueliansoft.com/plugins/obs/latest.json) · [更新记录](https://download.fmc.yueliansoft.com/plugins/obs/changelog.json)

## 功能

- **直接共享 OBS 画面**：在 FluxMeshCast 共享页选择 OBS 画面，传输 OBS 的主画布。
- **OBS 混音（Pro）**：可独立共享 OBS 第 1 音轨，按需选择希望分享的音频来源。
- **GPU 共享纹理**：利用 Direct3D 11 和共享内存与本机客户端交换画面，空闲时不拷贝画面。
- **按需工作**：仅在客户端预览或采集时发布画面，仅在请求音频时订阅混音。

## 系统要求

- Windows x64
- 64 位 OBS Studio 30.0 或更新版本
- 支持 OBS 画面／相应混音功能的 FluxMeshCast 客户端
- 混音功能需要 FluxMeshCast Pro

## 快速开始

1. 退出 OBS，运行上方 EXE 安装程序。便携版用户可将 ZIP 解压到 OBS 根目录。
2. 启动 OBS，配置希望共享的场景。
3. 打开 FluxMeshCast 的共享页，在「显示器」标签中选择「OBS 画面」。如果未显示，点击「刷新」。
4. 如需共享 OBS 混音，在 FluxMeshCast 的「声音来源」选择「OBS 混音」，并在 OBS 高级音频属性中将所需音频来源分配到第 1 音轨。

> 不需要在 OBS 中开始推流或录制。FluxMeshCast 负责后续共享。

### 常见问题

- **为什么找不到 OBS 画面？** 确认 OBS 已启动、插件已安装且没有使用 OBS 安全模式（安全模式不会加载第三方插件）；再在 FluxMeshCast 中刷新列表。
- **为什么没有 OBS 混音？** 确认客户端支持该功能、账号具有 Pro 权益，并且相关音频来源已分配到 OBS 第 1 音轨。
- **支持 HDR 吗？** 目前仅支持 8 位 SDR 画布，HDR 会被客户端提示为不支持。
- **输出分辨率是多少？** 插件传输 OBS 画布分辨率，而不是「输出（缩放）分辨率」。
- **同时打开多个 OBS 实例怎么办？** 目前只有先启动的实例提供画面。

## 开发与构建

需要 Git、带 C++ 工具及 CMake/Ninja 的 Visual Studio 或 Visual Studio Build Tools，以及用于 GPU 测试的显卡。

```powershell
.\scripts\build.ps1 -Test
```

首次构建会拉取固定版本的 OBS 30.0.0 头文件。构建产物为 `build/Release/fluxmeshcast-obs.dll`。测试使用模拟 OBS 宿主，无需安装 OBS。

源码构建后可通过脚本安装和卸载（执行前先退出 OBS）：

```powershell
.\scripts\install.ps1
.\scripts\install.ps1 -Uninstall
```

便携模式请追加 `-PortableObs <OBS 根目录>`；便携版 OBS 只加载自己目录中的插件。

## 技术实现

OBS 每渲染完一帧，插件就在显卡内把画面拷进三张共享纹理之一，再通过共享内存通知 FluxMeshCast。空闲时不拷贝画面，每帧检查一次读端需求，每 500 毫秒更新一次画布信息。结束预览或采集后约 250 毫秒释放纹理，读端异常退出则约 3 秒后释放。客户端占着某张纹理时插件改用另一张，不会让 OBS 等待。协议见 `src/fmc_obs_protocol.h`。

声音通过独立的共享内存传输（`src/fmc_obs_audio.h`）。仅在客户端请求时订阅第 1 音轨，输出 48 kHz 立体声。测试程序的 --run 模式提供 440 Hz 测试音。

## 进阶测试

关闭 OBS 和 FluxMeshCast 后可执行以下可选测试。它们占用同一套本地共享通道，请依次运行。用实际的 OBS 安装路径替换 $obsRoot。真实运行时测试只启动 libobs 的空白画布，不加载个人配置、不推流、不录制。

```powershell
$obsRoot = 'C:/Program Files/obs-studio'
$plugin = 'build/Release/fluxmeshcast-obs.dll'
./build/Release/fake-obs-host.exe --idle-bench $plugin
python tests/soak_obs.py $obsRoot $plugin build/soak.csv --seconds 1800
python tests/soak_obs.py $obsRoot $plugin build/baseline.csv --baseline --seconds 1800
```

空闲微基准在模拟宿主中连续触发渲染回调，报告每批平均耗时的中位数及主纹理查询次数。真实运行时测试每分钟轮换空闲、画面、音画同时发布、仅音频和断开状态，直接写入读端心跳，采样发布计数和进程资源。CSV 内存与显存列单位为字节，包括宿主和运行时。对照模式使用同样的空白画布，不加载插件。测试不校验画面像素或音频内容，内容验证使用下方模拟宿主与客户端联调。

与 FluxMeshCast 客户端联调时，可以用模拟的 OBS 代替真的：

```powershell
.\build\Release\fake-obs-host.exe --run .\build\Release\fluxmeshcast-obs.dll 60
```

## 许可

插件采用 GPL-2.0-or-later 许可，详见 [LICENSE](LICENSE)。协议头文件 [fmc_obs_protocol.h](src/fmc_obs_protocol.h) 与 [fmc_obs_audio.h](src/fmc_obs_audio.h) 单独以 MIT 许可发布。

## 反馈

遇到问题时，欢迎在 [Issues](https://github.com/YueLianSoft/fluxmeshcast-obs-plugin/issues) 中反馈，并提供 Windows、OBS 与 FluxMeshCast 版本、复现步骤及必要的脱敏日志。

<details>
<summary>维护者：GitHub Actions 构建与发布</summary>

在仓库 Actions Secrets 中设置 OSS_ACCESS_KEY_ID 和 OSS_ACCESS_KEY_SECRET。
仅授予目标桶 plugins/obs/* 的读写权限。在 Actions Variables 中设置 OSS_BUCKET、OSS_REGION。
可选的 OSS_UPLOAD_ENDPOINT 为绑定该桶的 HTTPS 自定义域名，默认 https://download.fmc.yueliansoft.com。

同步修改 CMakeLists.txt 和 src/version.rc 的版本，更新 RELEASE.md，在有显卡的电脑运行
脚本 build.ps1 -Test。用 PowerShell 7 运行 scripts/package.ps1，依赖 Inno Setup 6。
手动触发工作流只生成构建产物。推送匹配版本的 vX.Y.Z 标签才会发布，已有版本禁止覆盖。
下载目录为 plugins/obs/releases/vX.Y.Z/，清单位于 plugins/obs/latest.json 和 plugins/obs/changelog.json。
若上传部分失败，请用同一份 Actions 产物重试发布任务。安装包未做 Authenticode 签名。

</details>
