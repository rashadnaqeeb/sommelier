// `sommelier bottle <bottle>`: give a Wine prefix Sommelier's SAPI and OneCore (CLAUDE.md, SAPI and OneCore) and
// its NVDA controller server. `--remove` takes them out.
//
// It copies sommelier_sapi.dll into the prefix (the 64-bit one into system32, the 32-bit one into syswow64) and runs
// each bitness's regsvr32 on it. The DLL's own registration does the rest, in that bitness's registry view: its
// classes, TreatAs and InprocServer32 on SAPI's SpVoice and SpFileStream, SpMemoryStream, the type library, the
// voices (Sommelier, the default, and stand-ins named Microsoft David, Zira and Mark), and the removal of Wine's
// voice, which cannot speak.
//
// It copies sommelier_nvda.exe into system32 (64-bit in a 64-bit prefix) and runs it with --install, which makes it
// an auto-start service and starts it: NVDA's controller server, for programs whose NVDA client is built in.
//
// The bottle is a CrossOver bottle's name, a prefix folder (one with drive_c), or a Steam game's compatdata folder.
// Wine runs from CrossOver, or for a Steam game's prefix from NotProton's runner, so the prefix is never touched by
// another Wine version than the one that runs it; --wine names another wineloader. --remove unregisters it, deletes
// the DLLs and has Wine's SAPI register itself again.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;

namespace Sommelier
{
    internal static class Bottle
    {
        internal const string DllName = "sommelier_sapi.dll";
        internal const string ServerName = "sommelier_nvda.exe";
        internal const string CrossOverWine = "/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin/wineloader";

        public static int Run(string[] args)
        {
            string target = null, dlls = null, wine = null;
            bool remove = false;
            for (int i = 1; i < args.Length; i++)
            {
                if (args[i] == "--remove")
                    remove = true;
                else if (args[i] == "--dlls" && i + 1 < args.Length)
                    dlls = args[++i];
                else if (args[i] == "--wine" && i + 1 < args.Length)
                    wine = args[++i];
                else if (target == null && !args[i].StartsWith("--", StringComparison.Ordinal))
                    target = args[i];
                else
                    return Usage();
            }
            if (target == null)
                return Usage();
            string prefix = FindPrefix(target);
            if (prefix == null)
            {
                Console.Error.WriteLine($"sommelier: \"{target}\" is not a CrossOver bottle or a Wine prefix (no drive_c)");
                return 1;
            }
            wine ??= DefaultWine(prefix);
            if (!File.Exists(wine))
            {
                Console.Error.WriteLine($"sommelier: no Wine at {wine}");
                return 1;
            }
            dlls ??= DefaultDllFolder();
            try
            {
                if (remove)
                    return Remove(prefix, wine);
                int rc = Add(prefix, wine, dlls);
                if (rc == 0)
                {
                    Console.WriteLine($"SAPI in {prefix} now speaks through Sommelier, and NVDA's controller is answered there.");
                    Console.WriteLine("Voices: Sommelier (the default: your Spoken Content voice), and Microsoft David, Zira and Mark,");
                    Console.WriteLine("which render with the Mac voices in voices.txt (`sommelier voices` lists them). Speech to the");
                    Console.WriteLine("speakers goes to your screen reader.");
                    Console.WriteLine("A CrossOver update, or wineboot -u, puts some of Wine's SAPI back: run this again after one.");
                }
                return rc;
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
            {
                Console.Error.WriteLine("sommelier: " + ex.Message);
                return 1;
            }
        }

        internal static string DefaultDllFolder() =>
            Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "win"));

        private static int Usage()
        {
            Console.Error.WriteLine("usage: sommelier bottle [--remove] [--wine <wineloader>] [--dlls <folder>] <bottle name or prefix folder>");
            return 2;
        }

        internal static string FindPrefix(string target)
        {
            string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            var candidates = new List<string> { target, Path.Combine(target, "pfx") };
            if (!target.Contains('/'))
                candidates.Add(Path.Combine(home, "Library", "Application Support", "CrossOver", "Bottles", target));
            foreach (string c in candidates)
                if (Directory.Exists(Path.Combine(c, "drive_c")))
                    return Path.GetFullPath(c);
            return null;
        }

        // NotProton's runner for a Steam game's prefix (the newest, if there are several), CrossOver's otherwise.
        internal static string DefaultWine(string prefix)
        {
            if (prefix.Contains("/compatdata/", StringComparison.Ordinal))
            {
                string runners = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),
                    "Library", "Application Support", "notproton", "runners");
                if (Directory.Exists(runners))
                {
                    string newest = Directory.GetDirectories(runners)
                        .Where(r => File.Exists(Path.Combine(r, "CrossOver", "bin", "wineloader")))
                        .OrderBy(r => VersionOf(Path.GetFileName(r)), Comparer<long[]>.Create(CompareVersions))
                        .Select(r => Path.Combine(r, "CrossOver", "bin", "wineloader"))
                        .LastOrDefault();
                    if (newest != null)
                        return newest;
                }
            }
            return CrossOverWine;
        }

        // The numbers in a runner's folder name ("crossover-26.3.0.39832"), compared number by number, so 26.10
        // comes after 26.3.
        private static long[] VersionOf(string name) =>
            System.Text.RegularExpressions.Regex.Matches(name, "[0-9]+")
                .Select(m => long.TryParse(m.Value, out long v) ? v : 0).ToArray();

        private static int CompareVersions(long[] a, long[] b)
        {
            for (int i = 0; i < Math.Min(a.Length, b.Length); i++)
                if (a[i] != b[i])
                    return a[i].CompareTo(b[i]);
            return a.Length.CompareTo(b.Length);
        }

        // The 64-bit DLL to system32 and the 32-bit one to syswow64; a 32-bit prefix has only system32.
        private static List<(string Source, string WinDir, string Dest)> Placements(string prefix, string dlls)
        {
            string windows = Path.Combine(prefix, "drive_c", "windows");
            var list = new List<(string, string, string)>();
            if (Directory.Exists(Path.Combine(windows, "syswow64")))
            {
                list.Add((Path.Combine(dlls, "x64", DllName), "system32", Path.Combine(windows, "system32", DllName)));
                list.Add((Path.Combine(dlls, "x86", DllName), "syswow64", Path.Combine(windows, "syswow64", DllName)));
            }
            else
            {
                list.Add((Path.Combine(dlls, "x86", DllName), "system32", Path.Combine(windows, "system32", DllName)));
            }
            return list;
        }

        // The server: one, in system32, of the prefix's own bitness. 32-bit programs reach it over ncalrpc too.
        private static (string Source, string Dest) ServerPlacement(string prefix, string dlls)
        {
            string windows = Path.Combine(prefix, "drive_c", "windows");
            string arch = Directory.Exists(Path.Combine(windows, "syswow64")) ? "x64" : "x86";
            return (Path.Combine(dlls, arch, ServerName), Path.Combine(windows, "system32", ServerName));
        }

        // Whether the prefix has Sommelier's SAPI, OneCore and NVDA server, each the same as the copy in dlls and
        // registered. False after a Sommelier update, after a CrossOver update, which puts Wine's SpVoice back, and
        // after a run of Add that stopped partway (the files copied, a registration or the service not done).
        internal static bool IsCurrent(string prefix, string dlls)
        {
            var files = Placements(prefix, dlls).Select(p => (p.Source, p.Dest)).ToList();
            files.Add(ServerPlacement(prefix, dlls));
            foreach (var (source, dest) in files)
                if (!File.Exists(dest) || !File.Exists(source) || !File.ReadAllBytes(source).AsSpan().SequenceEqual(File.ReadAllBytes(dest)))
                    return false;
            string reg = Path.Combine(prefix, "system.reg");
            if (!File.Exists(reg))
                return false;
            string text = File.ReadAllText(reg);
            // SpVoice's server in each registry view the prefix has, and the service.
            const string SpVoice = @"CLSID\\{96749377-3391-11D2-9EE3-00C04F797396}\\InprocServer32]";
            var views = new List<string> { @"[Software\\Classes\\" + SpVoice };
            if (Placements(prefix, dlls).Count > 1)
                views.Add(@"[Software\\Classes\\Wow6432Node\\" + SpVoice);
            foreach (string key in views)
                if (!(Section(text, key)?.Contains(DllName, StringComparison.OrdinalIgnoreCase) ?? false))
                    return false;
            // Wine keeps CurrentControlSet as a link to ControlSet001, where the service's key is written.
            return Section(text, @"\\Services\\SommelierNvda]")?.Contains(ServerName, StringComparison.OrdinalIgnoreCase) ?? false;
        }

        // A key's lines in a Wine registry file, or null.
        internal static string Section(string text, string key)
        {
            int at = text.IndexOf(key, StringComparison.OrdinalIgnoreCase);
            if (at < 0)
                return null;
            int end = text.IndexOf("\n[", at + 1, StringComparison.Ordinal);
            return end < 0 ? text.Substring(at) : text.Substring(at, end - at);
        }

        // Gives the prefix Sommelier's SAPI, OneCore and NVDA server. Says only what failed.
        internal static int Add(string prefix, string wine, string dlls)
        {
            var places = Placements(prefix, dlls);
            var server = ServerPlacement(prefix, dlls);
            foreach (string source in places.Select(p => p.Source).Append(server.Source))
                if (!File.Exists(source))
                {
                    Console.Error.WriteLine($"sommelier: {source} is missing; run mac/install.sh (or pass --dlls)");
                    return 1;
                }
            foreach (var p in places)
            {
                string tmp = p.Dest + ".sommelier-new";
                File.Copy(p.Source, tmp, overwrite: true);
                File.Move(tmp, p.Dest, overwrite: true);
                if (RegSvr32(prefix, wine, p.WinDir, register: true) != 0)
                {
                    Console.Error.WriteLine($"sommelier: registering the {Bits(p.WinDir, places)} SAPI failed; see the output above");
                    return 1;
                }
            }
            // A server already running keeps its old code until it is stopped, so a changed one is stopped first.
            bool same = File.Exists(server.Dest)
                && File.ReadAllBytes(server.Source).AsSpan().SequenceEqual(File.ReadAllBytes(server.Dest));
            if (File.Exists(server.Dest) && !same)
                RunWine(prefix, wine, new List<string> { $"C:\\windows\\system32\\{ServerName}", "--remove" });
            if (!same)
            {
                string tmp = server.Dest + ".sommelier-new";
                File.Copy(server.Source, tmp, overwrite: true);
                File.Move(tmp, server.Dest, overwrite: true);
            }
            if (RunWine(prefix, wine, new List<string> { $"C:\\windows\\system32\\{ServerName}", "--install" }) != 0)
            {
                Console.Error.WriteLine("sommelier: installing the NVDA controller service failed; see the output above");
                return 1;
            }
            return 0;
        }

        internal static int Remove(string prefix, string wine)
        {
            string serverDest = ServerPlacement(prefix, "").Dest;
            if (File.Exists(serverDest))
            {
                if (RunWine(prefix, wine, new List<string> { $"C:\\windows\\system32\\{ServerName}", "--remove" }) != 0)
                {
                    Console.Error.WriteLine("sommelier: removing the NVDA controller service failed");
                    return 1;
                }
                File.Delete(serverDest);
            }
            var places = Placements(prefix, "");
            int failures = 0;
            foreach (var p in places)
            {
                if (!File.Exists(p.Dest))
                    continue;
                if (RegSvr32(prefix, wine, p.WinDir, register: false) != 0)
                {
                    Console.Error.WriteLine($"sommelier: unregistering the {Bits(p.WinDir, places)} SAPI failed");
                    failures++;
                    continue;
                }
            }
            if (failures > 0)
                return 1;
            foreach (var p in places)
                if (File.Exists(p.Dest))
                    File.Delete(p.Dest);
            // Wine's SAPI registers itself again, its voice included, as a prefix update would.
            foreach (var p in places)
                RunWine(prefix, wine, new List<string> { $"C:\\windows\\{p.WinDir}\\regsvr32.exe", "/s",
                    "C:\\windows\\system32\\Speech\\Common\\sapi.dll" });
            Console.WriteLine($"Sommelier's SAPI and NVDA server are gone from {prefix}; Wine's SAPI is back.");
            return 0;
        }

        private static string Bits(string winDir, List<(string Source, string WinDir, string Dest)> places) =>
            winDir == "syswow64" || places.Count == 1 ? "32-bit" : "64-bit";

        private static int RegSvr32(string prefix, string wine, string winDir, bool register)
        {
            string dll = $"C:\\windows\\{winDir}\\{DllName}";
            var args = new List<string> { $"C:\\windows\\{winDir}\\regsvr32.exe", "/s" };
            if (!register)
                args.Add("/u");
            args.Add(dll);
            return RunWine(prefix, wine, args);
        }

        // Runs a program in the prefix to the end: two minutes unless timeout says otherwise, with Wine's DLL overrides
        // set when overrides is given, and its output dropped when quiet (installers list every file they unpack).
        internal static int RunWine(string prefix, string program, List<string> args, int timeout = 120_000, string overrides = null,
            bool quiet = false)
        {
            var psi = new ProcessStartInfo(program) { UseShellExecute = false, RedirectStandardOutput = quiet, RedirectStandardError = quiet };
            foreach (string a in args)
                psi.ArgumentList.Add(a);
            psi.Environment["WINEPREFIX"] = prefix;
            psi.Environment["WINEDEBUG"] = "-all";
            if (overrides != null)
                psi.Environment["WINEDLLOVERRIDES"] = overrides;
            using var process = Process.Start(psi);
            if (quiet)
            {
                process.OutputDataReceived += (_, _) => { };
                process.ErrorDataReceived += (_, _) => { };
                process.BeginOutputReadLine();
                process.BeginErrorReadLine();
            }
            if (!process.WaitForExit(timeout))
            {
                Console.Error.WriteLine($"sommelier: {Path.GetFileName(program)} {string.Join(" ", args)} did not finish in {timeout / 60_000} minutes");
                try { process.Kill(); } catch (InvalidOperationException) { }
                return -1;
            }
            return process.ExitCode;
        }
    }
}
