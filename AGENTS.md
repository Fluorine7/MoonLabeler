# 项目 Agent 规则

## 原生桌面版

主分支使用 C++17 和 Qt 6，保留独立的 Swift 客户端。两端使用同一套识别、地图、文字排版和导出代码。用 `build-macos.command` 或 `build-windows.ps1` 构建并运行 CTest。每次打包都要在独立目录运行 `--check`。设置 `MOON_PLATFORM_REPORT` 可以比较两个平台的配准与排版结果，详见 [desktop/README.md](desktop/README.md)。

原生版切换语言在进程内重建界面，保留当前工程、缩放、蒙版显示与面板状态。以下 Python 启动流程、路径和 pytest 命令用于 [archive/python](https://github.com/Fluorine7/MoonLabeler/tree/archive/python) 分支。交互与地图行为的要求同时适用于主分支。

## 跨平台启动与重启兼容

修改启动脚本、重启交接或打包入口时，保留以下长期约束，避免反复修复同类兼容问题（背景：[PR #18](https://github.com/Fluorine7/MoonLabeler/pull/18)）：

- Windows venv 的 `python.exe` 可能只是启动真实解释器的转送器，`Popen.pid` 与新窗口的 `os.getpid()` 可以不同。同一次交接的 marker 必须是字典且语言相符；进程归属同时支持 marker 的 `pid` 或 `parent` 匹配启动进程，不能退回只比较 PID 或只比较语言。
- 源码重启沿用当前虚拟环境，打包程序保留独立的 frozen 重启处理；不要为绕开转送器直接切换到基础解释器，以免丢失虚拟环境依赖。
- 新窗口确认就绪后才关闭旧窗口。异常、超时、语言不符或取消时，保留旧窗口或按用户关闭意图退出，并检查没有遗留替代窗口；启动命令返回成功不等于界面已启动。
- 回归必须显式覆盖“PID 相同”和“PID 不同、仅父 PID 匹配”两条成功路径，以及错误语言、无关进程、非字典 marker 和超时。父子进程路径应可在普通解释器上模拟；setup-python 的三平台 CI 不能代替 Windows venv 验证。区分实际 venv/frozen 实测、进程模拟和已有 CI 结果。
- Windows 文本文件及 `subprocess` 文本读写显式指定 UTF-8；在默认编码警告开启时验证，兼顾 cp950 等系统编码。

相关改动运行当前环境的 `python -X warn_default_encoding -m pytest -q tests/test_restart_handoff.py tests/test_ui_language.py tests/test_language_access.py tests/test_launcher.py tests/test_minimal_launcher.py`；无桌面环境时设置 `QT_QPA_PLATFORM=offscreen`。

## 必须保留的滚轮交互

Qt 版使用 `desktop/src/Canvas.cpp` 中的 `protectSettingsFromWheel`，测试位于 `desktop/tests/CanvasTests.h` 和 `desktop/tests/Tests.cpp`。

这是用户明确要求的长期交互约束，修改界面或新增功能时必须保留：

- 鼠标滚轮和触控板滚动用于滚动页面、列表及缩放月面画布。指针停在参数控件上时，数值、滑块位置、日期、时间和下拉选项必须保持不变；控件已聚焦或刚编辑过时也一样。
- 参数通过键盘输入、方向键、点击加减按钮、拖动滑块或明确选择下拉项来修改。
- 滚动发生在参数控件上时，继续滚动外层面板；展开后的下拉列表可以正常滚动浏览。
- 新增控件自动沿用 `moonlabeler/ui/wheel.py` 的统一保护。若引入新的可滚轮改值的控件类型，扩展该保护，覆盖聚焦、未聚焦及内部编辑框；仅设置焦点策略不足以满足要求。
- 修改相关交互后，运行 `QT_QPA_PLATFORM=offscreen .venv/bin/python -m pytest -q tests/test_settings_wheel.py tests/test_label_drag.py`，确认参数值保持不变、面板与下拉列表可滚动、画布仍可缩放，键盘和按钮修改仍可用。

## 地图图层覆盖范围

Qt 版运行 CTest 中的 `desktop` 测试，覆盖 `layerDrags`、`layerOpacity`、`mapParity`、`maps`、`sceneParity` 和导出。

- 高程着色、等高线和经纬网共用可选的“地图仅覆盖受光区域”：按照片亮度自动估计阈值，支持滑块实时调整和恢复自动。边界柔和渐隐，避免硬切；保留亮坑缘包围的暗坑底，关闭后覆盖全部有效月面。新艺术预设启用此选项，旧工程缺少新字段时保持原有覆盖，已废弃的 `map_lit_only` 字段仍忽略。
- 受光覆盖独立于工程时间和太阳方向；原有“仅标注受光地形”的名称筛选、晨昏线、地名和图例独立保留。显示样式不修改原图、星历、配准和 DEM。拖动阈值复用照片明暗缓存及既有地图，不重新采样高程、提取等高线或排版标签。
- 地名筛选与地图覆盖共用“标注内容”中的受光阈值和自动值，两个启用开关独立。拖动阈值实时切换已排版标签及引线的显隐，保留位置、字号、手工编辑与文字缓存；PNG / SVG 只导出当前可见标签。
- 艺术样式先将显示底图去色再叠加主题配色；PNG / SVG 与预览一致。原始 RGB、识别与配准输入保留，切回原始样式恢复彩色；不透明度变化复用当前底图。
- 修改地图图层后，用 `tests/test_map_layers.py` 和 `tests/test_map_light_mask.py` 验证受光覆盖与全覆盖、实时调节、PNG / SVG 一致、缺测透明、旧工程兼容及原始几何保持不变。
