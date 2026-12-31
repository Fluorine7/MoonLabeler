// SPDX-License-Identifier: GPL-3.0-or-later
// Compiled by PowerShell before launching the editor. C# 5 / .NET Framework compatible.
using System;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;

public sealed class MoonProcessMeasurement {
    [StructLayout(LayoutKind.Sequential)]
    private struct WorkingSet {
        public uint Size, PageFaults;
        public UIntPtr Peak, Current, PeakPagedPool, PagedPool, PeakNonPagedPool,
                       NonPagedPool, PageFile, PeakPageFile;
    }

    [DllImport("psapi.dll", SetLastError=true)]
    private static extern bool GetProcessMemoryInfo(IntPtr process, ref WorkingSet info, uint bytes);

    [DllImport("kernel32.dll", SetLastError=true)]
    private static extern bool GetProcessTimes(IntPtr process, out long start, out long end,
                                              out long kernel, out long user);

    [DllImport("kernel32.dll")]
    private static extern bool IsWow64Process2(IntPtr process, out ushort emulated, out ushort native);

    [DllImport("ntdll.dll", EntryPoint="wine_get_version", CallingConvention=CallingConvention.Cdecl)]
    private static extern IntPtr WineVersion();

    public static void RequireWindows() {
        if (Environment.OSVersion.Platform != PlatformID.Win32NT)
            throw new PlatformNotSupportedException("Run this tool on Windows.");
        try {
            if (WineVersion() != IntPtr.Zero)
                throw new PlatformNotSupportedException("Use native Windows, not Wine or CrossOver.");
        } catch (EntryPointNotFoundException) {}
    }

    public int Pid;
    public double WallMs, KernelMs, UserMs, PeakMiB;
    public bool CompletePeak;
    public string HostCpu = "unknown", TargetCpu = "unknown";

    private static string Architecture(ushort value) {
        switch (value) {
        case 0x8664: return "x64";
        case 0xaa64: return "arm64";
        case 0x014c: return "x86";
        default: return "unknown";
        }
    }

    private static ulong ReadPeak(IntPtr handle) {
        var counters = new WorkingSet();
        counters.Size = (uint)Marshal.SizeOf(typeof(WorkingSet));
        return GetProcessMemoryInfo(handle,ref counters,counters.Size) ? counters.Peak.ToUInt64() : 0UL;
    }

    public static bool SameProject(string reference, string current) {
        byte[] a = File.ReadAllBytes(reference), b = File.ReadAllBytes(current);
        if (a.Length != b.Length) return false;
        for (int i = 0; i < a.Length; ++i) if (a[i] != b[i]) return false;
        return true;
    }

    public static MoonProcessMeasurement Run(string exe, string photo, string utc, string output,
                                              string mode, int timeoutSeconds) {
        var start = new ProcessStartInfo(exe);
        start.UseShellExecute = false;
        start.CreateNoWindow = true;
        start.WorkingDirectory = Path.GetDirectoryName(exe);
        // These are absolute Windows file paths (no quotes or trailing backslashes).
        start.Arguments = "\"" + photo + "\" --utc " + utc + " --project \"" + output + "\"";
        start.RedirectStandardError = true;
        start.StandardErrorEncoding = Encoding.UTF8;
        var vars = start.EnvironmentVariables;
        foreach (string key in new[] { "MOONLABELER_DATA", "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH" })
            vars.Remove(key);
        vars["QT_QPA_PLATFORM"] = "offscreen";
        vars["MOONLABELER_COMPUTE"] = mode;
        var result = new MoonProcessMeasurement();
        using (var child = new Process()) {
            child.StartInfo = start;
            if (!child.Start()) throw new InvalidOperationException("Cannot launch MoonLabeler.");
            var timeout = Stopwatch.StartNew();
            // Retain this process handle through exit. No PID searches, shell or launcher.
            IntPtr handle = child.Handle;
            result.Pid = child.Id;
            var stderr = child.StandardError.ReadToEndAsync();
            try {
                ushort emulated, native;
                if (IsWow64Process2(handle, out emulated, out native)) {
                    result.HostCpu = Architecture(native);
                    result.TargetCpu = Architecture(emulated == 0 ? native : emulated);
                }
            } catch (EntryPointNotFoundException) {}
            ulong observed = 0;
            while (!child.WaitForExit(20)) {
                observed = Math.Max(observed, ReadPeak(handle));
                if (timeout.Elapsed.TotalSeconds >= timeoutSeconds && !child.HasExited) {
                    child.Kill();
                    child.WaitForExit(5000);
                    throw new TimeoutException("Timed out while registering " + photo);
                }
            }
            // Kernel timestamps exclude PowerShell setup and post-processing.
            long creation, exit, kernel, user;
            if (!GetProcessTimes(handle, out creation, out exit, out kernel, out user))
                throw new Win32Exception(Marshal.GetLastWin32Error());
            ulong final = ReadPeak(handle);
            string diagnostic = stderr.GetAwaiter().GetResult();
            if (diagnostic.Length != 0) File.WriteAllText(output+".log", diagnostic, new UTF8Encoding(false));
            if (child.ExitCode != 0)
                throw new InvalidOperationException("MoonLabeler returned " + child.ExitCode + " for " + photo + ". " + diagnostic);
            if (exit <= creation) throw new InvalidOperationException("Invalid process timestamps.");
            if (Math.Max(observed,final)==0) throw new InvalidOperationException("No working set data.");
            result.WallMs = (exit-creation) / 10000.0;
            result.UserMs = user / 10000.0;
            result.KernelMs = kernel / 10000.0;
            result.CompletePeak = final > 0 && final >= observed;
            result.PeakMiB = Math.Max(observed,final) / 1048576.0;
        }
        return result;
    }
}
