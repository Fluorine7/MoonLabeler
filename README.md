# MoonLabeler 0.13.0

给整月照片和局部特写标上环形山、月海、山脉和着陆点。可手动校准、调整每个标签的位置，导出原尺寸 PNG 或可编辑的 SVG。照片在本机处理。

[下载与运行](#下载应用--app-downloads) · [从旧版升级](#从旧版升级) · [中文使用指南](README.zh-CN.md) · [0.13.0 更新说明](UPDATE_HISTORY.md#0130) · [English](#english)

**从 0.13.0 起，Windows 和 macOS 桌面版统一使用 C++17 和 Qt 6。** 两端共用识别、排版和导出代码。应用已包含地名库、标注字体、JPL DE421 星历和全球基础 LOLA 高程，安装包解压后即可离线识别和导出，无需安装 Python 或另下基础数据包。

## 下载应用 / App downloads

**主分支为 0.13.0，尚未发布到 Releases。** [Releases 中的 v0.12.10](https://github.com/Fluorine7/MoonLabeler/releases/tag/v0.12.10) 是旧版 Python 应用。

1. 登录 GitHub，打开 [main 分支成功的构建](https://github.com/Fluorine7/MoonLabeler/actions/workflows/native-desktop.yml?query=branch%3Amain+is%3Asuccess)，点击最新一次运行。
2. 在页面底部的 **Artifacts** 中按下表选包。解压下载的文件，再完整解压里面带版本号的 ZIP。已有表中的 ZIP 时只需解压一次。

| 系统 | GitHub 上的产物 | 里面的安装包 | 解压后打开 |
| --- | --- | --- | --- |
| Windows 10 1903 及以上或 Windows 11，x64 | `MoonLabeler-Native-Windows` | `MoonLabeler-0.13.0-windows-x64.zip` | `bin\MoonLabeler.exe` |
| macOS 14.4 及以上，Apple Silicon | `MoonLabeler-Native-macOS` | `MoonLabeler-0.13.0-macos-arm64.zip` | `MoonLabeler.app` |

Windows 请保留整个目录。Mac 包使用临时签名，未经 Apple 公证，具体最低系统版本还取决于构建所用的 Qt。构建产物保留 7 天，过期后可按[构建说明](desktop/README.md#构建)自行打包。

## 第一次标注

1. 先试 **打开示例**，或用 **文件 → 打开…** 选择自己的 JPEG、PNG、TIFF、FITS 照片或 `.moonlabel` 工程。也可以直接拖入窗口。
2. 在 **校准** 页核对拍摄时间和拍摄方式。带时区的时间可以直接粘贴，例如 `2026-08-31 21:37:42+08:00` 会换算成 **13:37:42 UTC**。
3. 照片上有文字或水印时，用 **排除干扰区域（蒙版）** 涂掉干扰，再点 **自动识别并标注**。若局部特写难以定位，按 Ctrl+F 或 ⌘F 搜索已知地名，依次点选照片上的坑中心[辅助校准](README.zh-CN.md#识别失败时)。
4. 在 **标注** 页选语言、字号、艺术样式和地图图层。按住 Ctrl 或 ⌘ 拖动标签，双击改名。保存工程供下次编辑，或导出 PNG / SVG 分享。

![MoonLabeler 在内置合成月面示例上显示双语地名和标注设置](docs/moonlabeler.png)

## 从旧版升级

- **Python 0.12.x 用户**可直接打开原有的 [`.moonlabel` v2 工程](docs/project-format.md)，继续使用已保存的配准、改名、位置和隐藏设置。工程只记录文件路径，迁移时请带上原照片和自选高程文件。建议先用 **文件 → 另存为** 留一份副本。
- **自定义数据**需要单独迁移。用 **帮助 → 导入本地 USGS 地名库** 选择以前保存的 `catalog.json` 或 USGS 原始 ZIP。更精细的高程数据可从 **参考** 页导入。首次下载 NASA 参考影像和在线更新地名库需要网络。
- **跨电脑编辑**时，两端使用同一工程、数据和内置字体。新版统一了文字测量方式，重新自动排版时，密集区域的标签取舍可能与 Python 版不同。要固定最终外观，请同时保存 PNG。
- **Swift 用户**请先在 Swift 版选择 **文件 → 保存兼容 .moonlabel 工程…**。`.moonswift` 由 [Swift 客户端](swift/README.md)单独维护。

[完整中文指南](README.zh-CN.md) · [快捷键](desktop/README.md#常用快捷键) · [两端结果一致的条件](desktop/README.md#在-windows-和-mac-上得到相同的识别与排版) · [Python 源码归档](https://github.com/Fluorine7/MoonLabeler/tree/archive/python)

## English

MoonLabeler identifies craters, maria, mountains and landing sites in full-disk lunar photos and close-ups. Edit the labels and export a full-resolution PNG or an SVG with editable text and lines. The Windows and macOS apps share a C++17 and Qt 6 engine. Processing stays on your computer. The catalog, fonts, JPL DE421 ephemeris and base LOLA elevation data are included for offline use.

### Get 0.13.0

Version 0.13.0 is on `main` and has no GitHub Release yet. The v0.12.10 release contains the older Python app. Sign in to GitHub, open the latest [successful build on main](https://github.com/Fluorine7/MoonLabeler/actions/workflows/native-desktop.yml?query=branch%3Amain+is%3Asuccess) and download the **Artifacts** entry for your system. Extract the download, then extract the ZIP inside. Artifacts expire after seven days.

- **Windows 10 1903 or later, x64** — choose `MoonLabeler-Native-Windows`. Keep the folder intact and start `bin\MoonLabeler.exe`.
- **Apple Silicon, macOS 14.4 or later** — choose `MoonLabeler-Native-macOS` and open `MoonLabeler.app`. The app is ad hoc signed and has no Apple notarization. Some Qt builds require a newer macOS version.

### Open a photo or an existing project

Choose **Open example** to explore the editor, or **File → Open…** (Ctrl+O or ⌘O) to load a photo or a `.moonlabel` v2 project. For a new photo, check the capture time in UTC, mask any overlays, then select **Recognize and annotate**. Use Ctrl+F or ⌘F to add control points. Hold Ctrl or ⌘ to drag a label, and double-click to edit the name.

When moving a project, include the original photo and any custom elevation files. Saved registration and manual edits carry over. Regenerating labels can change automatic placements compared with Python 0.12.x. Use the same data and bundled fonts on both systems. Export a compatible `.moonlabel` from the [Swift client](swift/README.md) before opening it here.

### Source installation

The first build downloads native dependencies and scientific data, runs the tests, checks the installed app and writes a versioned ZIP to `dist/`. Install CMake 3.24+ and Ninja. The desktop build requires no Python or Swift toolchain.

**macOS** — install Xcode Command Line Tools and Qt 6.8+ with Qt Image Formats. Adjust the path to your SDK.

```bash
./build-macos.command -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.0/macos"
./start-mac.command --demo
```

**Windows** — install Visual Studio with Desktop development with C++, the Windows SDK, PowerShell 7 and a bootstrapped [vcpkg](https://github.com/microsoft/vcpkg) checkout.

```powershell
$env:VCPKG_ROOT = 'C:\src\vcpkg'
.\build-windows.ps1
.\start-windows.ps1 --demo
```

[Changes in 0.13.0](UPDATE_HISTORY.md#0130) · [Desktop app and tests](desktop/) · [Shared C++ engine](swift/Native/) · [Project format](docs/project-format.md) · [Python archive](https://github.com/Fluorine7/MoonLabeler/tree/archive/python)

## 版权与致谢 / Credits

Copyright © 2026 Fluorine Zhu（正七价的氟离子） · [GPL-3.0-or-later](LICENSE) · [致谢 / Acknowledgements](ACKNOWLEDGEMENTS.md) · [数据来源 / Data sources](swift/DATA_SOURCES.md) · [第三方声明 / Third-party notices](THIRD_PARTY_NOTICES.md)
