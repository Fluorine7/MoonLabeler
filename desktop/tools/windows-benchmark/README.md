# Windows 原生识别测速

将本目录的 `Measure-Recognition.ps1` 和 `MoonProcessMeasurement.cs` 一起复制到 Windows，在 Windows PowerShell 5.1 或 PowerShell 7 运行。系统通过 Add-Type 编译辅助代码一次。无需 Python 或额外安装 SDK。请完整解压两个 Windows 包，保留各自的插件和资源。把测试照片放在同一个本地目录，关闭其他高负载任务，保持接电和电源模式一致。

## 运行

在脚本所在目录新开一个 PowerShell 窗口。先用同一张照片验证，示例路径请按实际修改。

```powershell
powershell.exe -NoProfile -File .\Measure-Recognition.ps1 -After "D:\current\bin\MoonLabeler.exe" -Photos "D:\photos" -Cases 0708 -Rounds 1 -HostKind physical
```

再执行同机前后对比。奇数轮先运行旧版，偶数轮先运行新版。默认使用 CPU，两个程序的启动参数与照片路径相同。每次执行使用新的输出目录。

```powershell
powershell.exe -NoProfile -File .\Measure-Recognition.ps1 -Before "D:\before\bin\MoonLabeler.exe" -After "D:\current\bin\MoonLabeler.exe" -Photos "D:\photos" -HostKind physical -Output ".\cpu-results"
```

- `-HostKind` 按实际选择 physical、vm、ci 或 unknown。Windows on Arm 的 x64 模拟与原生 x64 请分开统计。脚本拒绝检测到的 Wine 和 CrossOver 环境。
- `-Compute auto` 可另跑一组，记录的是请求的模式。硬件加速有条件限制，实际可能回落 CPU。
- `-Cases 0708,0807,0804` 可挑选样本，`-Rounds 3` 可统一指定轮数。每个进程超时默认为 300 秒，必要时设置 `-TimeoutSeconds`。
- 旧版和新版建议来自相同编译工具链和发布配置。若只提供 `-After`，脚本只比较同一版本不同轮次的结果。

## 样本与时间

默认前七项的 UTC 和轮次沿用仓库 build/peak/run.sh。时间用于复现实验，不代表照片真实拍摄时间。完整默认实验运行每版 27 次，包含第一轮。缺少样本时可用 `-Cases` 选择已有的文件。

| 样本 | 照片相对路径 | UTC | 轮数 |
|---|---|---|---:|
| 0708 | 0708.jpg | 2026-07-08 15:00:00 | 5 |
| 0807 | 0807.jpg | 2026-08-07 15:00:00 | 5 |
| 09301712 | 09301712.jpg | 2026-09-30 17:12:00 | 5 |
| 0804 | 0804.jpg | 2026-08-04 21:32:00 | 3 |
| north | 250914.jpg | 2025-09-14 15:05:59 | 3 |
| south | 250914-2.jpg | 2025-09-14 15:22:06 | 3 |
| copernicus | examples\auto-online-20261011\copernicus-original.jpg | 2024-05-18 17:35:00 | 3 |
| 1222（另选） | 20261222.jpg | 2026-12-22 15:00:00 | 3 |
| 1001（另选） | 1001.jpg | 2026-10-01 15:00:00 | 3 |
| 0503（另选） | 20250503.jpg | 2025-05-03 11:36:15 | 3 |

## 结果

- release.csv 按进程记录。wall_ms 取 GetProcessTimes 中识别进程的退出和创建时刻之差，包括启动、读图、识别、写工程和退出。PowerShell、编译辅助程序、结果验证和汇总不计入。user_ms 和 kernel_ms 是多线程累计 CPU 时间。
- peak_mib 取 GetProcessMemoryInfo 返回的峰值工作集，单位为 1,048,576 字节。每隔约 20 毫秒取一次进程累计峰值，进程退出后再读一次。若退出后计数缺失或退回，peak_mib 留空，仅把能确认的下界列入 peak_lower_bound_mib。工作集与 macOS 进程峰值、Wine 统计和显存占用的口径不同。
- summary.csv 按版本和样本给出耗时中位数。exact_peaks 是有效峰值个数，仅在所有轮次均有有效峰值时输出峰值中位数。environment.json 附运行环境，release.csv 的 host_cpu 和 target_cpu 记录主机系统及识别程序架构。
- 每次运行保存一份 .moonlabel，若有诊断内容则另存 .log。每个样本的首份工程用作后续逐字节比对的基准。遇到超时、程序失败、工程缺少配准信息或内容不一致会停止，已写文件保留。路径和照片信息可能包含在工程和日志中，分享结果时通常只需三个统计文件。
