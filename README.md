# MoonLabeler

月面照片配准与地名标注 · Lunar photo registration and annotation

[中文使用说明](README.zh-CN.md) · [English](#english) · [构建与快捷键](desktop/README.md) · [更新记录](UPDATE_HISTORY.md) · [致谢](ACKNOWLEDGEMENTS.md)

## 中文

MoonLabeler 可以识别整月和局部月面照片，标注环形山、月海、山脉和着陆点。用鼠标修正参考点、修改地名、拖动标签，再导出原尺寸 PNG 或可编辑的 SVG。照片在本机处理。

**主分支使用 C++17 和 Qt 6。** Windows x64 和 Apple Silicon Mac 共用识别与排版代码。构建和运行桌面版无需安装 Python 或 Swift。原有 [Python 0.12.10](https://github.com/Fluorine7/MoonLabeler/tree/archive/python) 已归档，另保留 [Swift 客户端](swift/README.md)。

![MoonLabeler 原生桌面版打开内置合成月面示例](docs/moonlabeler.png)

### 快速开始

1. 在欢迎页点 **打开…**（Ctrl+O 或 ⌘O）选择照片或 `.moonlabel` 工程，也可以点 **打开示例** 体验编辑。核对拍摄时间（UTC）时可以直接粘贴日期和时间。
2. 用蒙版排除水印、文字等干扰，点击 **自动识别并标注**。结果不准时，按 Ctrl+F 或 ⌘F 搜索地名并在照片上添加参考点。
3. 调整地名、艺术样式和地图图层，按住 Ctrl 或 ⌘ 拖动标签。保存 `.moonlabel` 工程时请一并保留照片和自选高程数据。

| 平台 | 从源码构建 | 解压原生 ZIP 后打开 |
| --- | --- | --- |
| macOS 14.4+，Apple Silicon | [macOS 构建说明](desktop/README.md#macos) | `MoonLabeler.app` |
| Windows 10 1903+ 或 11，x64 | [Windows 构建说明](desktop/README.md#windows) | `bin\MoonLabeler.exe` |

[两端构建与测试](https://github.com/Fluorine7/MoonLabeler/actions/workflows/native-desktop.yml)成功后会短期保留原生 ZIP。历史 Release 中的 Python 包仍对应各自的旧版本。原生包内含地名、星历和基础高程数据，日常配准和导出可以离线完成。

## English

MoonLabeler registers a full lunar disk or a close-up and labels surface features and landing sites. On the welcome screen, choose **Open…** (Ctrl+O or ⌘O) to select a photo or `.moonlabel` project, or try **Open example**. For your own photo, check the UTC capture time, mask any overlays and choose **Recognize and annotate**. Use Ctrl+F or ⌘F to add control points. Export a full-size PNG or an SVG with editable text and lines.

### Source installation

The C++17 desktop app requires CMake 3.24+, Ninja and Qt 6.8+ with Qt Image Formats. The first build downloads native libraries and scientific data. It builds and tests the application, checks the deployed runtime and writes a ZIP under `dist/`. No Python or Swift toolchain is required for the Qt application.

**Apple Silicon, macOS 14.4 or later** — install Xcode Command Line Tools and a compatible Qt SDK. Adjust the Qt path to your installation.

```bash
./build-macos.command -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.0/macos"
./start-mac.command --demo
```

**Windows x64** — install Visual Studio with Desktop development with C++, the Windows SDK, PowerShell 7 and a bootstrapped [vcpkg](https://github.com/microsoft/vcpkg) checkout.

```powershell
$env:VCPKG_ROOT = 'C:\src\vcpkg'
.\build-windows.ps1
.\start-windows.ps1 --demo
```

### Development

- [Desktop application and tests](desktop/) · [Shared C++ engine](swift/Native/) · [Project format](docs/project-format.md)
- [Native CI](.github/workflows/native-desktop.yml) compares registration and label placement independently computed on Windows and macOS.
- [Python archive](https://github.com/Fluorine7/MoonLabeler/tree/archive/python) contains the original application, tests and build scripts. Use `git switch archive/python` in a clean clone to work on that version.
- [Swift client](swift/) uses the shared engine and a separate project format.

Copyright © 2026 Fluorine Zhu. The application is licensed under [GPL-3.0-or-later](LICENSE). See [acknowledgements](ACKNOWLEDGEMENTS.md), [data sources](swift/DATA_SOURCES.md) and [third-party notices](THIRD_PARTY_NOTICES.md).
