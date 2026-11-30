// What a game outside Steam needs in its bottle besides speech (CLAUDE.md, sommelier setup): the Visual Basic 6
// runtime, put in every bottle; the ActiveX controls a VB6 game ships, registered there; and Microsoft's .NET
// Framework 4.8, installed the first time a .NET Framework game is set up. The runtime and .NET come from
// Microsoft's own installers, downloaded when needed, checked against fixed SHA-256 sums and deleted once used:
// nothing of Microsoft's ships with Sommelier.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Security.Cryptography;
using System.Threading;
using System.Threading.Tasks;

namespace Sommelier
{
    internal static class Extras
    {
        private const string CrossOverBin = "/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin";

        private sealed record Download(string Url, string Sha256, string File, string What, string Size, string From = "Microsoft");

        // Microsoft took the VB6 runtime down; the Internet Archive keeps the original file (winetricks uses the same
        // copy). The "id_" form returns the file itself rather than the archive's page around it.
        private static readonly Download Vb6 = new(
            "https://web.archive.org/web/20070204154430id_/https://download.microsoft.com/download/5/a/d/5ad868a0-8ecd-4bb0-a882-fe53eb7ef348/VB6.0-KB290887-X86.exe",
            "467b5a10c369865f2021d379fc0933cb382146b702bbca4bcb703fc86f4322bb", "VB6.0-KB290887-X86.exe",
            "the Visual Basic 6 runtime", "1 MB", "the Internet Archive's copy of Microsoft's download");
        private static readonly Download DotNet40 = new(
            "https://download.microsoft.com/download/9/5/A/95A9616B-7A37-4AF6-BC36-D6EA96C8DAAE/dotNetFx40_Full_x86_x64.exe",
            "65e064258f2e418816b304f646ff9e87af101e4c9552ab064bb74d281c38659f", "dotNetFx40_Full_x86_x64.exe",
            ".NET Framework 4.0", "48 MB");
        private static readonly Download DotNet48 = new(
            "https://download.visualstudio.microsoft.com/download/pr/7afca223-55d2-470a-8edc-6a1739ae3252/abd170b4b0ec15ad0222a809b761a036/ndp48-x86-x64-allos-enu.exe",
            "95889d6de3f2070c07790ad6cf2000d33d9a1bdfc6a381725ab82ab1c314fd53", "ndp48-x86-x64-allos-enu.exe",
            ".NET Framework 4.8", "69 MB");

        private static string Downloads => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),
            "Library", "Caches", "Sommelier");

        private static string SystemDir(string prefix, out string winDir)
        {
            string windows = Path.Combine(prefix, "drive_c", "windows");
            winDir = Directory.Exists(Path.Combine(windows, "syswow64")) ? "syswow64" : "system32";
            return Path.Combine(windows, winDir);
        }

        // ---- Visual Basic 6 ----

        // Puts msvbvm60.dll in the bottle's 32-bit system folder and registers it, unless a real copy is there: the
        // game's own copy when it ships one, Microsoft's otherwise. Says what it did; false when it could not.
        internal static bool PutVb6Runtime(string prefix, string wine, string shipped, string gameDir)
        {
            string dest = Path.Combine(SystemDir(prefix, out string winDir), "msvbvm60.dll");
            if (File.Exists(dest) && !Setup.IsWineDll(dest))
                return true;
            string from;
            string work = null;
            try
            {
                if (shipped != null)
                    from = shipped;
                else
                {
                    string installer = Fetch(Vb6);
                    if (installer == null)
                        return false;
                    // The update is a self-extracting cabinet holding vbrun60sp6.exe, another one holding the DLL.
                    work = Directory.CreateTempSubdirectory("sommelier-vb6-").FullName;
                    string cab = Path.Combine(CrossOverBin, "cabextract");
                    if (Run(cab, new[] { "-q", "-d", work, installer }) != 0
                        || Run(cab, new[] { "-q", "-d", work, "-F", "msvbvm60.dll", Path.Combine(work, "vbrun60sp6.exe") }) != 0
                        || !File.Exists(Path.Combine(work, "msvbvm60.dll")))
                    {
                        Console.Error.WriteLine("sommelier: could not unpack the Visual Basic 6 runtime from Microsoft's installer");
                        return false;
                    }
                    from = Path.Combine(work, "msvbvm60.dll");
                    File.Delete(installer);
                }
                File.Copy(from, dest, overwrite: true);
            }
            finally
            {
                if (work != null)
                    Directory.Delete(work, recursive: true);
            }
            int rc = Bottle.RunWine(prefix, wine, new List<string> { $"C:\\windows\\{winDir}\\regsvr32.exe", "/s",
                $"C:\\windows\\{winDir}\\msvbvm60.dll" }, quiet: true);
            string source = shipped != null ? "from " + Path.GetRelativePath(gameDir, shipped) : "from Microsoft's installer";
            Console.WriteLine(rc == 0
                ? $"Put the Visual Basic 6 runtime in the bottle, {source}."
                : $"Put the Visual Basic 6 runtime in the bottle, {source}, but registering it failed.");
            return true;
        }

        // Registers the ActiveX controls (.ocx) a VB6 game ships, each copied into the bottle's 32-bit system folder
        // as the games' own installers and batch files do. A control already there (Wine's own, or another game's
        // copy) stays as it is.
        internal static void RegisterControls(string prefix, string wine, IEnumerable<string> files, string gameDir)
        {
            string system = SystemDir(prefix, out string winDir);
            var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach (string f in files.Where(f => f.EndsWith(".ocx", StringComparison.OrdinalIgnoreCase)))
            {
                string name = Path.GetFileName(f);
                string dest = Path.Combine(system, name);
                if (!seen.Add(name) || File.Exists(dest) || Setup.IsWineDll(f) || !Patcher.IsWindowsProgram(f))
                    continue;
                File.Copy(f, dest);
                int rc = Bottle.RunWine(prefix, wine, new List<string> { $"C:\\windows\\{winDir}\\regsvr32.exe", "/s",
                    $"C:\\windows\\{winDir}\\{name}" }, quiet: true);
                Console.WriteLine(rc == 0
                    ? $"Registered {name} in the bottle, from {Path.GetRelativePath(gameDir, f)}."
                    : $"Put {name} in the bottle, from {Path.GetRelativePath(gameDir, f)}, but registering it failed.");
            }
        }

        // ---- .NET Framework ----

        // A .NET Framework program: managed code in the exe itself, or a native stub that starts the runtime and says
        // which one in its .config (A Hero's Call, Tactical Battle). A .NET 5 or later program has neither.
        internal static bool IsDotNetFramework(string exe)
        {
            if (Patcher.IsDotNet(exe))
                return true;
            string config = exe + ".config";
            try
            {
                return File.Exists(config) && File.ReadAllText(config).Contains("<supportedRuntime", StringComparison.OrdinalIgnoreCase);
            }
            catch (IOException)
            {
                return false;
            }
        }

        // Microsoft's runtime is in the bottle when its clr.dll is (Wine Mono has none) and the registry says 4.8
        // (Wine Mono claims 4.7).
        internal static bool HasDotNet48(string prefix)
        {
            string clr = Path.Combine(prefix, "drive_c", "windows", "Microsoft.NET", "Framework", "v4.0.30319", "clr.dll");
            if (!File.Exists(clr) || Setup.IsWineDll(clr))
                return false;
            string reg = Path.Combine(prefix, "system.reg");
            string full = File.Exists(reg) ? Bottle.Section(File.ReadAllText(reg), @"[Software\\Microsoft\\NET Framework Setup\\NDP\\v4\\Full]") : null;
            return full != null && full.Contains("\"Version\"=\"4.8", StringComparison.Ordinal);
        }

        // Installs Microsoft's .NET Framework 4.8 into the bottle, as winetricks' dotnet48 does: Wine Mono's
        // registration out, then 4.0 (under Windows XP) and 4.8 (under Windows 7) from Microsoft's installers, with
        // Wine told to use Microsoft's mscoree.dll and every program the newest runtime. Nothing may run in the bottle
        // meanwhile. Says what it did; false when the bottle does not have 4.8 at the end.
        internal static bool InstallDotNet48(string prefix, string wine, string bottleName)
        {
            Console.WriteLine($"This is a .NET Framework program. Installing Microsoft's .NET Framework 4.8 into the bottle "
                + $"\"{bottleName}\": once for every game there, about 120 MB to download and several minutes.");
            if (!WaitIdle(prefix))
            {
                Console.Error.WriteLine($"sommelier: a game is running in the bottle \"{bottleName}\"; close it and set up again");
                return false;
            }
            string net40 = Fetch(DotNet40);
            string net48 = net40 == null ? null : Fetch(DotNet48);
            if (net48 == null)
                return false;
            RemoveWineMono(prefix, wine);
            string clr = Path.Combine(prefix, "drive_c", "windows", "Microsoft.NET", "Framework", "v4.0.30319", "clr.dll");
            if (!File.Exists(clr) || Setup.IsWineDll(clr))
            {
                Console.WriteLine("Installing .NET Framework 4.0...");
                int rc = WithWindowsVersion(prefix, wine, "winxp", () =>
                    Bottle.RunWine(prefix, wine, new List<string> { net40, "/q", "/c:install.exe /q" }, 1_800_000, "fusion=b", quiet: true));
                if (!Succeeded(rc) || !File.Exists(clr) || Setup.IsWineDll(clr))
                {
                    // wineboot puts Wine Mono's registration back, so .NET games run as they did before.
                    Bottle.RunWine(prefix, wine, new List<string> { "wineboot", "-u" }, 600_000, quiet: true);
                    Console.Error.WriteLine($"sommelier: the .NET Framework 4.0 installer failed ({rc}); the bottle still uses Wine Mono");
                    return false;
                }
                const string Full = @"HKLM\Software\Microsoft\NET Framework Setup\NDP\v4\Full";
                Reg(prefix, wine, "add", Full, "/v", "Install", "/t", "REG_DWORD", "/d", "1", "/f");
                Reg(prefix, wine, "add", Full, "/v", "Version", "/t", "REG_SZ", "/d", "4.0.30319", "/f");
                // A program asking for an older runtime gets the newest, and Wine stops asking about Mono on updates.
                Reg(prefix, wine, "add", @"HKLM\Software\Microsoft\.NETFramework", "/v", "OnlyUseLatestCLR", "/t", "REG_DWORD", "/d", "1", "/f");
                Reg(prefix, wine, "add", @"HKLM\Software\Wow6432Node\Microsoft\.NETFramework", "/v", "OnlyUseLatestCLR", "/t", "REG_DWORD", "/d", "1", "/f");
                Reg(prefix, wine, "add", @"HKCU\Software\Wine\DllOverrides", "/v", "mscoree", "/d", "native", "/f");
            }
            Console.WriteLine("Installing .NET Framework 4.8...");
            int rc48 = WithWindowsVersion(prefix, wine, "win7", () =>
                Bottle.RunWine(prefix, wine, new List<string> { net48, "/sfxlang:1027", "/q", "/norestart" }, 1_800_000, "fusion=b", quiet: true));
            Reg(prefix, wine, "add", @"HKCU\Software\Wine\DllOverrides", "/v", "mscoree", "/d", "native", "/f");
            WaitIdle(prefix);   // the registry reaches system.reg when the bottle's server stops
            if (!Succeeded(rc48) || !HasDotNet48(prefix))
            {
                Console.Error.WriteLine($"sommelier: the .NET Framework 4.8 installer failed ({rc48}); the bottle has .NET 4.0. "
                    + "Set the game up again to try again.");
                return false;
            }
            File.Delete(net40);
            File.Delete(net48);
            Console.WriteLine($"The bottle \"{bottleName}\" has .NET Framework 4.8.");
            return true;
        }

        // 3010 and 1641: installed, and Windows would restart.
        private static bool Succeeded(int rc) => rc == 0 || rc == 3010 || rc == 1641;

        // Wine Mono's entries in the bottle's installed programs (CrossOver's bottles have "Wine Mono Windows Support"),
        // removed so .NET's installers do not find them, with the registry keys and mscoree.dll Mono put there.
        private static void RemoveWineMono(string prefix, string wine)
        {
            string list = Capture(prefix, wine, new List<string> { "uninstaller", "--list" });
            bool removed = false;
            foreach (string line in list.Split('\n'))
            {
                if (!line.Contains("Wine Mono", StringComparison.Ordinal) || !line.Contains('|'))
                    continue;
                Bottle.RunWine(prefix, wine, new List<string> { "uninstaller", "--remove", line.Split('|')[0].Trim() }, quiet: true);
                removed = true;
            }
            if (!removed)
                return;
            Reg(prefix, wine, "delete", @"HKLM\Software\Microsoft\NET Framework Setup\NDP\v3.5", "/f");
            Reg(prefix, wine, "delete", @"HKLM\Software\Microsoft\NET Framework Setup\NDP\v4", "/f");
            foreach (string dir in new[] { "system32", "syswow64" })
            {
                string mscoree = Path.Combine(prefix, "drive_c", "windows", dir, "mscoree.dll");
                if (File.Exists(mscoree) && File.ReadAllBytes(mscoree).AsSpan().IndexOf("WINE_MONO_OVERRIDES"u8) >= 0)
                    File.Delete(mscoree);
            }
        }

        // Runs an installer with Wine reporting another Windows version, then puts the bottle's own back.
        private static int WithWindowsVersion(string prefix, string wine, string version, Func<int> run)
        {
            WaitIdle(prefix);
            string user = Path.Combine(prefix, "user.reg");
            string section = File.Exists(user) ? Bottle.Section(File.ReadAllText(user), @"[Software\\Wine]") : null;
            string old = section?.Split('\n').Select(l => l.Trim())
                .FirstOrDefault(l => l.StartsWith("\"Version\"=\"", StringComparison.Ordinal))?[11..^1];
            Reg(prefix, wine, "add", @"HKCU\Software\Wine", "/v", "Version", "/d", version, "/f");
            try
            {
                return run();
            }
            finally
            {
                if (old != null)
                    Reg(prefix, wine, "add", @"HKCU\Software\Wine", "/v", "Version", "/d", old, "/f");
                else
                    Reg(prefix, wine, "delete", @"HKCU\Software\Wine", "/v", "Version", "/f");
            }
        }

        private static void Reg(string prefix, string wine, params string[] args) =>
            Bottle.RunWine(prefix, wine, new List<string> { "reg" }.Concat(args).ToList(), quiet: true);

        // Waits up to half a minute for the bottle's Wine server to stop: true when nothing runs there.
        private static bool WaitIdle(string prefix)
        {
            var psi = new ProcessStartInfo(Path.Combine(CrossOverBin, "wineserver"), "-w") { UseShellExecute = false };
            psi.Environment["WINEPREFIX"] = prefix;
            using var p = Process.Start(psi);
            if (p.WaitForExit(30_000))
                return true;
            try { p.Kill(); } catch (InvalidOperationException) { }
            return false;
        }

        private static string Capture(string prefix, string wine, List<string> args)
        {
            var psi = new ProcessStartInfo(wine) { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true };
            foreach (string a in args)
                psi.ArgumentList.Add(a);
            psi.Environment["WINEPREFIX"] = prefix;
            psi.Environment["WINEDEBUG"] = "-all";
            using var p = Process.Start(psi);
            var err = p.StandardError.ReadToEndAsync();
            string output = p.StandardOutput.ReadToEnd();
            p.WaitForExit(120_000);
            return output + err.Result;
        }

        private static int Run(string program, string[] args)
        {
            var psi = new ProcessStartInfo(program) { UseShellExecute = false };
            foreach (string a in args)
                psi.ArgumentList.Add(a);
            using var p = Process.Start(psi);
            return p.WaitForExit(120_000) ? p.ExitCode : -1;
        }

        // ---- Downloads ----

        // The installer, downloaded into ~/Library/Caches/Sommelier unless a good copy is there; null, said why,
        // when it cannot be had.
        private static string Fetch(Download d)
        {
            Directory.CreateDirectory(Downloads);
            string path = Path.Combine(Downloads, d.File);
            if (File.Exists(path) && Sha256(path) == d.Sha256)
                return path;
            Console.WriteLine($"Downloading {d.What} from {d.From} ({d.Size})...");
            string tmp = path + ".part";
            // A long download that breaks off partway is tried again, twice.
            for (int attempt = 1; ; attempt++)
            {
                try
                {
                    using (var http = new HttpClient { Timeout = TimeSpan.FromMinutes(20) })
                    {
                        http.DefaultRequestHeaders.UserAgent.ParseAdd("Sommelier");
                        using var response = http.GetAsync(d.Url, HttpCompletionOption.ResponseHeadersRead).GetAwaiter().GetResult();
                        response.EnsureSuccessStatusCode();
                        using var body = response.Content.ReadAsStream();
                        using var file = File.Create(tmp);
                        body.CopyTo(file);
                    }
                    if (Sha256(tmp) != d.Sha256)
                    {
                        File.Delete(tmp);
                        Console.Error.WriteLine($"sommelier: the download of {d.What} was not Microsoft's file (its checksum differs)");
                        return null;
                    }
                    File.Move(tmp, path, overwrite: true);
                    return path;
                }
                catch (Exception ex) when (ex is HttpRequestException || ex is TaskCanceledException || ex is IOException)
                {
                    if (File.Exists(tmp))
                        File.Delete(tmp);
                    if (attempt < 3)
                    {
                        Console.WriteLine($"The download broke off ({ex.Message}); trying again...");
                        Thread.Sleep(3000);
                        continue;
                    }
                    Console.Error.WriteLine($"sommelier: could not download {d.What}: {ex.Message}");
                    return null;
                }
            }
        }

        private static string Sha256(string path)
        {
            using var f = File.OpenRead(path);
            return Convert.ToHexString(SHA256.HashData(f)).ToLowerInvariant();
        }
    }
}
