# MoonLabeler 0.13.0 原生桌面版

[下载桌面应用](../README.md#下载应用--app-downloads) · [从旧版迁移](../README.zh-CN.md#从旧版迁移) · [本版更新](../UPDATE_HISTORY.md#0130) · [构建](#构建)

Windows x64 和 Apple Silicon Mac 共用一套 C++17 与 Qt 6 界面。识别、地名、地图、工程读写与导出是本地代码。构建和运行应用无需创建 Python 环境，也无需编译 Swift。整月地形参考图可使用 GPU 加速。

## 直接使用

| 平台 | 在源码目录启动 | 已打包的程序 |
| --- | --- | --- |
| macOS 14.4 及以上，Apple Silicon | `./start-mac.command` | `dist/native-macos/MoonLabeler.app` |
| Windows 10 1903 及以上或 Windows 11，x64 | `pwsh -File .\start-windows.ps1` | `dist\native-windows\bin\MoonLabeler.exe` |

启动脚本在找不到程序时调用同平台的构建脚本。源码有改动后请重新构建。使用 ZIP 时只需完整解压，在 Mac 上打开应用，在 Windows 上运行 `bin\MoonLabeler.exe`，保留同级的其他文件与插件目录。Mac 本地包使用临时签名，未做公证。星历库的路径有长度限制，安装时请避免过深的嵌套目录。

1. 在欢迎页点 **打开…** 选择照片或现有的 `.moonlabel` 工程。点 **打开示例** 可直接试用编辑功能。
2. 核对拍摄时间 UTC 和拍摄方式，按需填写经纬度或涂抹排除蒙版。点击**自动识别并标注**。在**辅助找坑**中可框选区域并修正候选坑中心。手动校准建议选 3–6 个分散且不共线的参考点。只有两个点时，先指定镜像方向，此时无法独立评估拟合误差。改动拍摄条件或参考点后请重新校准。
3. 在**标注**页调整文字、地形类别、艺术样式和地图图层。出现设置已改的提示时，点击**重新生成标注**。打开工程、识别、应用排版、导入高程和导出时可以继续缩放、平移当前画布。取消会保留当前画面和待应用的设置。只改等高距或配色会保留已排好的标签。地图受光范围和受光地名可独立开关，共用明暗阈值。拖动阈值或地图图层的不透明度时，预览会实时变化，已排好的标签保持原位。松手后可直接导出。滚动参数区不会改值，滚动画布可以缩放。
4. 按住 ⌘ 或 Ctrl 拖动标签、图例、示意图。双击标签改名，右键查看地形介绍。单击选中后按退格键隐藏，按 Esc 取消当前操作。需要恢复位置时，**重新自动排布标签**会保留改名和隐藏状态。**重置手工编辑**会一并清除，两项都能撤销。
5. 在**参考 → 影像匹配**中选择本地参考工程或 NASA 2026 影像。**DEM 模拟**可以单独生成、放大预览和保存地形图，或导入更精细的 DEM。未打开照片时可直接使用模拟功能。下载 NASA 影像及在线更新 USGS 地名需要网络。普通识别、配准和导出可离线使用。
6. 保存工程后，移动或分享时请把原照片和自选 DEM 一起保留。PNG 保持照片尺寸并使用 sRGB。SVG 保留可编辑文字和图线，照片、着色和示意图为嵌入式图像。

原生版读取 MoonLabeler v2 工程，保留原有配准、手动位置、改名和隐藏设置。Swift 工程使用独立格式。

### 工具栏和使用说明

**PNG** 和 **SVG** 导出按钮右边依次是 **原始大小（1:1）**、**适合窗口（四角图标）**、**+** 和 **−**。原始大小恢复到 100%，加减按钮以画布中心为基准缩放。右下角显示当前比例。

在 **文件** 菜单中可打开示例，在 **编辑** 菜单中可调整计算设置和切换界面语言。选择 **帮助 → 使用说明** 或按 **F1** 查看校准、蒙版、标注、参考图和快捷键说明。**关于 MoonLabeler** 包含版本、版权、完整致谢、数据来源、第三方声明和 GPL 许可。macOS 从 **MoonLabeler** 菜单打开，Windows 从 **帮助** 菜单打开。这些内容都可离线阅读。

载入照片或工程后，标题栏显示照片文件名和尺寸，下面是一行常用工具。选择 **视图 → 显示工具栏** 可以隐藏或恢复工具栏。隐藏后仍可通过 **视图** 菜单切换标注和蒙版。macOS 的菜单位于屏幕顶部。

### 常用快捷键

| 操作 | Windows | macOS |
| --- | --- | --- |
| 打开照片或工程 | Ctrl+O | ⌘O |
| 打开时只列出工程文件 | Ctrl+Shift+O | ⇧⌘O |
| 保存 | Ctrl+S | ⌘S |
| 进入参考点搜索 | Ctrl+F | ⌘F |
| 放大、缩小 | Ctrl 加等号或加号、Ctrl 加减号 | ⌘ 加等号或加号、⌘ 加减号 |
| 适合窗口、原始大小 | Ctrl+0、Ctrl+1 | ⌘0、⌘1 |
| 撤销、重做 | Ctrl+Z、Ctrl+Y 或 Ctrl+Shift+Z | ⌘Z、⇧⌘Z |
| 导出 PNG、SVG | Ctrl+E、Ctrl+Shift+E | ⌘E、⇧⌘E |
| 选择界面语言 | Ctrl+Shift+L | ⇧⌘L |
| 显示或隐藏工具栏 | Ctrl+Alt+T | ⌥⌘T |
| 打开使用说明 | F1 | F1 |

切换语言会保留窗口内的工程、画布中心、缩放比例、展开的设置区和地名筛选。首次运行原生版会读取旧版的语言和计算偏好，之后在原生版手动选择的值优先。可用 `MOONLABELER_UI_LANG` 临时指定 `zh_CN`、`zh_TW` 或 `en`。界面语言与标注语言可以分开设置。

### 拍摄时间、参考坑和蒙版

- **拍摄日期**分年、月、日三格。点进一格可直接覆盖，填满自动跳到下一格，单个数字离开时会补零。展开**具体时间**可改时、分、秒，也可以从年份开始连续输入 `20260831213742`。支持粘贴整段日期时间，例如 `2026-08-31 21:37:42`。无时区时按 UTC 处理，有时区时自动换算。回车确认，Esc 恢复尚未提交的修改。普通新照片沿用上一次有效时间，带 WinJUPOS 时间的文件名和已有工程优先使用各自的时间。
- 在任意页用 ⌘F 或 Ctrl+F 打开**参考点校准**，输入中文名、英文名或别名。用上下键选中地名后按回车，或直接双击搜索结果，再点照片上的坑中心。焦点会回到搜索框，方便连续取点。重复添加同一地名会更新已有位置。也可双击已添加的参考点重选中心，Esc 取消取点。**辅助找坑**中的候选需选定地名并确认后才会加入参考点。
- 展开**校准 → 排除干扰区域（蒙版）**，用画笔、多边形和橡皮标出照片中的文字或插图。双击或回车闭合多边形，退格删除顶点，空格加拖动平移。蒙版区的撤销、重做保留最近 50 步，不会撤销后来改过的拍摄时间和参考点。取消**启用排除区域**可保留笔画并暂停排除，工具栏的**显示蒙版**只控制预览。进入画笔或多边形工具时自动显示，离开校准页时隐藏。在其他页重新打开蒙版后，切换界面语言仍会保留显示状态。修改后重新识别才会更新配准。蒙版随工程保存，PNG 和 SVG 不显示蒙版。
- 滚轮围绕指针缩放画布，移动时复用已有文字，停下后自动完成高清绘制。已配准的照片可按原图分辨率导出，无需等待屏幕精绘。关闭工具栏的**显示标注**只影响预览，导出仍包含已启用的标签。

迁移旧版地名库时，打开**帮助 → 导入本地 USGS 地名库**，选择 USGS 原始 ZIP 或旧版保存的 `catalog.json`。应用会核对数据来源和 IAU 核准状态，沿用内置中文译名与别名。导入后重新搜索地名即可。应用启动时不会自动载入旧版目录里的地名库。自选高程数据可从**地图图层**或**参考**页导入。

### 在 Windows 和 Mac 上得到相同的识别与排版

请使用同一版应用、相同的原照片、拍摄时间 UTC、观测地点、拍摄方式、蒙版和参考点。两端都自带地名库、星历、基础高程和[标注字体](fonts/README.md)。如果更新过地名库或自选了 DEM，请同时保持这些数据和标注选项一致。建议用工程文件传递设置，避免两端分别输入。

识别时固定特征点的处理顺序，统一距离计算、投影和拟合运算。页面缩放、系统界面字体和显示器 DPI 不参与照片上的排版。文字、引线、经纬网和示意图使用内置字库的尺寸来安排位置。旧版 Python 或较早的原生版使用系统字体计算避让，重新排版时，密集区域内自动选出的地名可能会变化。

局部月面自动识别会在多核设备上并行搜索坑群和地形，始终优先验证坑群解。两端用同样的公式计算椭圆坑心，按固定的随机数顺序构建坑群索引。分支的完成顺序不影响搜索结果。匹配时直接从相邻高斯图层计算差值，在同一张照片的地形分块之间复用内存。分辨率、分块、镜像方向和独立验证条件保持不变。多个位置的证据接近时仍会提示补充参考点。手动指定参考点时只搜索指定区域。

Windows 的 LLVM-MinGW 构建在配置 OpenCV 时单独探测 pthreads，识别时最多使用 6 个 OpenCV 线程。x64 上按组计算特征距离，保留相同距离时的原有排序。两端都分段处理第一层金字塔的最后一张高斯图，减少峰值内存，保留原有浮点精度。

内置字体的标注从字体文件读取相同的字形轮廓。PNG 按原图像素直接绘制文字，保留小数坐标，避免缩放预览带来的二次插值。SVG 保留可编辑文字并嵌入用到的内置字体。自选系统字体只保存字体名，缺失时回退到内置字体。手工输入字库外的字符、选择其他字体或使用忽略 SVG 内嵌字体的阅读器时，字形和抗锯齿可能不同。需要固定每个像素的外观时，请分享同一份 PNG。

在 **编辑 → 计算设置…** 选择自动或仅 CPU。自动模式优先使用 macOS Metal 或 Windows Direct3D 11 计算整月地形阴影。极区、掠射光和灰度临界值附近的像素由 CPU 复算。设备不可用或分带抽查发现像素不一致时，整张参考图改用 CPU 计算。环境变量 `MOONLABELER_COMPUTE=auto` 或 `MOONLABELER_COMPUTE=cpu` 可临时覆盖本机设置。构建时可传入 `-DMOON_ENABLE_GPU=OFF` 关闭 GPU 支持。

## 构建

使用 CMake 3.24 以上版本和 Ninja。首次配置需要联网。CMake 会下载缺少的依赖源码、DE421 星历、月球姿态和基础 LOLA 高程，复用本地资源并将离线数据放入应用。OpenCV 只构建所需的原生模块和 EdgeDrawing。首次编译时间较长。两份脚本均执行 CTest、部署和独立启动检查，完成后在 `dist/` 下生成对应平台的 ZIP。

- macOS 生成 `MoonLabeler-0.13.0-macos-arm64.zip`。
- Windows 生成 `MoonLabeler-0.13.0-windows-x64.zip`。

升级应用版本时，同时修改根目录 `CMakeLists.txt` 的项目版本和 `vcpkg.json` 的 `version-string`。CMake 配置时会检查两者是否一致。程序、系统文件信息和 ZIP 名称使用同一版本号。工程格式版本和 Swift 版独立维护。

### macOS

安装 Xcode Command Line Tools、CMake、Ninja，以及带 Qt Image Formats 的 Qt 6.8+ macOS SDK。要面向 macOS 14.4，请使用支持该部署目标的 Qt SDK。下面使用 Qt 6.12.0。

```bash
./build-macos.command -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.0/macos"
./start-mac.command --demo
```

使用 Homebrew 的开发环境可运行以下命令。构建出的应用最低系统版本也受本机 Qt 和其他依赖的限制。

```bash
brew install cmake ninja qtbase qtimageformats
export MOON_QT_IMAGE_PLUGINS="$(brew --prefix qtimageformats)/share/qt/plugins"
./build-macos.command -DCMAKE_PREFIX_PATH="$(brew --prefix qtbase)"
```

### Windows

安装 Visual Studio 的“使用 C++ 的桌面开发”工作负载、Windows SDK、PowerShell 7、Git、CMake、Ninja 和已执行 bootstrap 的 [vcpkg](https://github.com/microsoft/vcpkg)。在仓库根目录运行以下命令，按实际位置替换 vcpkg 路径。

```powershell
$env:VCPKG_ROOT = 'C:\src\vcpkg'
.\build-windows.ps1
.\start-windows.ps1 --demo
```

脚本打开 MSVC x64 的开发环境。vcpkg 根据根目录的 `vcpkg.json` 安装 Qt、图像编解码库、CSPICE 等依赖。建议使用较短的构建目录。若项目路径较深，设置 `$env:MOON_BUILD_DIR = 'C:\ml-build'` 后构建。

## 批量处理

下例中的 `MoonLabeler` 代表应用内的 `Contents/MacOS/MoonLabeler` 或 `bin\MoonLabeler.exe`。在 Windows 脚本中可用 `Start-Process -Wait -PassThru` 取得退出状态。

```text
MoonLabeler --check
MoonLabeler --demo --export example.svg
MoonLabeler moon.jpg --utc 2026-12-22T15:00:00Z --project moon.moonlabel --export annotated.png
MoonLabeler moon.moonlabel --export annotated.svg
```

`--utc` 需要明确时区，配合 `--project` 或 `--export` 自动识别。批量模式拒绝覆盖已有文件。返回值 0 表示成功。`--check` 还会打开示例、绘制首帧、读取星历并检查 JPEG、TIFF 和 TLS 插件。

## 开发与测试

- [CMake 工程](../CMakeLists.txt) 链接 [C++ 核心](../swift/Native) 并打包[共享资源](../swift/Sources/MoonCore/Resources)。Swift 客户端继续使用现有的接口。
- [原生测试](tests/Tests.cpp) 使用已保存的解码与几何样例，包含画布交互、双向工程读写、配准、地图缓存、参考图和导出测试。仓库根目录存在本地实拍照片时还会检查对应案例。
- [Windows 原生测速](tools/windows-benchmark/README.md)可在同一台 Windows 上交替测量新旧包的进程耗时和峰值工作集，逐个比较识别工程，自动拒绝 Wine 或 CrossOver 环境。
- 设置 `MOON_TEST_PREVIEWS` 为一个已有的目录可在测试时保留界面截图。使用 `ctest --test-dir build/native-macos --output-on-failure` 或对应的 Windows 构建目录复测。
- 在有可用显卡的机器上设置 `MOONLABELER_TEST_GPU=1` 后运行 CTest，可以要求 [GPU 测试](tests/ComputeParity.inl)实际调用硬件。测试逐像素核对两组 4000 × 4000 月面地形和一张包含非整分带的小图。无可用设备时，此设置会让测试失败，平时则检查 CPU 回退。
- [原生 CI](../.github/workflows/native-desktop.yml) 分别构建 Windows 和 macOS，再比较两端独立生成的[配准与排版数据](tests/PlatformParity.h)。任一端的手动配准、镜像照片识别或八种样式的可见地名、顺序、字号、位置、外框、引线出现差异，比较步骤就会失败。在本地运行 CTest 前把 `MOON_PLATFORM_REPORT` 设为可写的 JSON 文件绝对路径即可生成相同的对照数据。
- [Python 归档](https://github.com/Fluorine7/MoonLabeler/tree/archive/python)保存迁移前的 0.12.10 源码、测试和打包脚本。
- 代码与数据许可见[第三方声明](THIRD_PARTY_NOTICES.md)及[数据来源](../swift/DATA_SOURCES.md)。
