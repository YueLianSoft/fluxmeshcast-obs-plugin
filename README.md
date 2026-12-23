# fluxmeshcast-obs

OBS Studio 插件：把 OBS 主画布（节目输出）直接送给本机的 FluxMeshCast，不用开推流、录制、虚拟摄像头或投影窗口。

## 使用

1. 退出 OBS，运行官网提供的 EXE 安装程序。便携版解压 ZIP 到 OBS 根目录。源码构建后也可运行 `scripts\install.ps1`。
2. 启动 OBS，再打开 FluxMeshCast 的共享页，在“显示器”标签里选择“OBS 画面”。列表里没有时点“刷新”。
3. 在 FluxMeshCast 的“声音来源”中选择“OBS 混音”（Pro），即可独立共享 OBS 第 1 音轨。请在高级音频属性中勾选要共享的来源。

便携模式的 OBS 只加载自己目录里的插件，安装时加 `-PortableObs <OBS 根目录>`。

移除：`scripts\install.ps1 -Uninstall`，便携版同样要带 `-PortableObs`。

要求 64 位 Windows 版 OBS 30.0 或更新版本。OBS 的安全模式不加载第三方插件。

## 当前限制

- 只支持 SDR 画布（8 位）。HDR 画布会在 FluxMeshCast 里提示不支持。
- 传的是画布分辨率，不是“输出（缩放）分辨率”。
- 同时开多个 OBS 时，只有先启动的那个提供画面。

## 工作方式

OBS 每渲染完一帧，插件就在显卡内把画面拷进三张共享纹理之一，再通过共享内存通知 FluxMeshCast。FluxMeshCast 没有在读时不拷贝；它占着某张纹理时插件改用另一张，不会让 OBS 等待。协议见 `src/fmc_obs_protocol.h`。

声音通过独立的共享内存传输（`src/fmc_obs_audio.h`）。仅在客户端请求时订阅第 1 音轨，输出 48 kHz 立体声。测试程序的 --run 模式提供 440 Hz 测试音。

## 构建与测试

需要带 C++ 工具的 Visual Studio 或生成工具，以及 Git：

```powershell
.\scripts\build.ps1 -Test
```

首次构建会从 GitHub 拉取 OBS 30.0.0 的头文件。测试用模拟的 OBS 运行插件，需要显卡，不需要安装 OBS。

与 FluxMeshCast 客户端联调时，可以用模拟的 OBS 代替真的：

```powershell
.\build\Release\fake-obs-host.exe --run .\build\Release\fluxmeshcast-obs.dll 60
```

## 许可

插件以 GPL-2.0-or-later 发布，见 `LICENSE`。`src/fmc_obs_protocol.h` 单独以 MIT 许可发布，供 FluxMeshCast 客户端使用。

## GitHub Actions 发布

在仓库 Actions Secrets 中设置 OSS_ACCESS_KEY_ID 和 OSS_ACCESS_KEY_SECRET。
仅授予目标桶 plugins/obs/* 的读写权限。在 Actions Variables 中设置 OSS_BUCKET、OSS_REGION。
可选的 OSS_UPLOAD_ENDPOINT 为绑定该桶的 HTTPS 自定义域名，默认 https://download.fmc.yueliansoft.com。

同步修改 CMakeLists.txt 和 src/version.rc 的版本，更新 RELEASE.md，在有显卡的电脑运行
脚本 build.ps1 -Test。用 PowerShell 7 运行 scripts/package.ps1，依赖 Inno Setup 6。
手动触发工作流只生成构建产物。推送匹配版本的 vX.Y.Z 标签才会发布，已有版本禁止覆盖。
下载目录为 plugins/obs/releases/vX.Y.Z/，清单位于 plugins/obs/latest.json 和 plugins/obs/changelog.json。
若上传部分失败，请用同一份 Actions 产物重试发布任务。安装包未做 Authenticode 签名。
