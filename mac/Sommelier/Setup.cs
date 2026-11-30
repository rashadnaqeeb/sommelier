// `sommelier setup`: prepare a Windows game for Sommelier in one step (CLAUDE.md, sommelier setup).
//
//   sommelier setup [--remove] <Steam game name or app id>
//     Finds the game in Steam's libraries, patches its folder (`sommelier patch`), gives its NotProton prefix
//     Sommelier's SAPI, OneCore and NVDA server (`sommelier bottle`), and puts sommelier-run into its launch options:
//     on the clipboard while Steam runs (Steam rewrites its config when it quits), straight into localconfig.vdf
//     otherwise, after a backup. --remove undoes all three.
//
//   sommelier setup [--remove] [--add-nvda] [--bottle <name>] <game exe> [-- arguments]
//     For a game outside Steam: one shared CrossOver bottle ("Sommelier Games" unless --bottle names another), made
//     the first time and given Sommelier's pieces whenever its copy is out of date; the game's folder patched; the
//     Visual Basic 6 runtime put in the bottle, and DirectX for Visual Basic and a VB6 game's ActiveX controls from
//     the game's own copies when it uses them; Microsoft's .NET Framework 4.8 installed there for a .NET Framework
//     game (Extras); and a launcher, <exe name>.app, next to the exe. --remove deletes the launcher and unpatches the
//     folder; the bottle stays.
//
// For tests: --steam <folder> names another Steam folder, and SOMMELIER_STEAM_RUNNING=0 or 1 says whether to treat
// Steam as running.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Security;
using System.Text;

namespace Sommelier
{
    internal static class Setup
    {
        internal const string DefaultBottle = "Sommelier Games";
        private const string CrossOverBin = "/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin";
        private const string LauncherKey = "SommelierLauncher";
        private const long SteamId64Base = 76561197960265728;

        private static string Home => Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        private static string RunPath => Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "sommelier-run"));

        public static int Run(string[] args)
        {
            bool remove = false, addNvda = false;
            string target = null, dlls = null, bottle = null, steam = null;
            var gameArgs = new List<string>();
            for (int i = 1; i < args.Length; i++)
            {
                string a = args[i];
                if (a == "--")
                {
                    gameArgs.AddRange(args.Skip(i + 1));
                    break;
                }
                if (a == "--remove")
                    remove = true;
                else if (a == "--add-nvda")
                    addNvda = true;
                else if (a == "--dlls" && i + 1 < args.Length)
                    dlls = args[++i];
                else if (a == "--bottle" && i + 1 < args.Length)
                    bottle = args[++i];
                else if (a == "--steam" && i + 1 < args.Length)
                    steam = args[++i];
                else if (target == null && !a.StartsWith("--", StringComparison.Ordinal))
                    target = a;
                else
                    return Usage();
            }
            if (target == null)
                return Usage();
            dlls ??= Bottle.DefaultDllFolder();
            try
            {
                if (File.Exists(target))
                {
                    string exe = Path.GetFullPath(target);
                    return SetUpExe(exe, gameArgs, remove, addNvda, dlls, bottle ?? BottleHolding(exe) ?? DefaultBottle);
                }
                if (target.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
                {
                    Console.Error.WriteLine($"sommelier: no file {target}");
                    return 1;
                }
                if (gameArgs.Count > 0 || addNvda || bottle != null)
                {
                    Console.Error.WriteLine("sommelier: --add-nvda, --bottle and game arguments are for games outside Steam;"
                        + " a Steam game's arguments go in its launch options");
                    return 2;
                }
                return SetUpSteamGame(steam ?? Path.Combine(Home, "Library", "Application Support", "Steam"), target, remove, dlls);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is FormatException
                || ex is System.ComponentModel.Win32Exception)
            {
                Console.Error.WriteLine("sommelier: " + ex.Message);
                return 1;
            }
        }

        private static int Usage()
        {
            Console.Error.WriteLine("usage: sommelier setup [--remove] <Steam game name or app id>");
            Console.Error.WriteLine("       sommelier setup [--remove] [--add-nvda] [--bottle <CrossOver bottle>] <game exe> [-- arguments]");
            return 2;
        }

        // ---- Steam games ----

        internal sealed class SteamGame
        {
            public string Id, Name, Folder, Library;
        }

        private static int SetUpSteamGame(string steam, string target, bool remove, string dlls)
        {
            var games = FindSteamGames(steam);
            if (games.Count == 0)
            {
                Console.Error.WriteLine($"sommelier: no Steam games found under {steam}");
                return 1;
            }
            List<SteamGame> matches = target.All(char.IsDigit)
                ? games.Where(g => g.Id == target).ToList()
                : games.Where(g => g.Name.Equals(target, StringComparison.OrdinalIgnoreCase)).ToList();
            if (matches.Count == 0 && !target.All(char.IsDigit))
                matches = games.Where(g => g.Name.Contains(target, StringComparison.OrdinalIgnoreCase)).ToList();
            if (matches.Count == 0)
            {
                Console.Error.WriteLine($"sommelier: no installed Steam game is called \"{target}\"");
                return 1;
            }
            if (matches.Count > 1)
            {
                Console.Error.WriteLine($"sommelier: \"{target}\" matches more than one game; give its app id instead:");
                foreach (var g in matches.OrderBy(g => g.Name, StringComparer.OrdinalIgnoreCase))
                    Console.Error.WriteLine($"  {g.Id}  {g.Name}");
                return 1;
            }
            var game = matches[0];
            if (!Directory.Exists(game.Folder))
            {
                Console.Error.WriteLine($"sommelier: {game.Name} is not installed at {game.Folder}");
                return 1;
            }
            string prefix = Path.Combine(game.Library, "steamapps", "compatdata", game.Id, "pfx");
            bool hasPrefix = Directory.Exists(Path.Combine(prefix, "drive_c"));
            string config = LocalConfig(steam);
            if (config == null)
                return 1;
            string text = File.ReadAllText(config);
            string current = Vdf.Parse(text).Path("UserLocalConfigStore", "Software", "Valve", "Steam", "apps", game.Id, "LaunchOptions")?.Value ?? "";

            Console.WriteLine($"{game.Name} (app {game.Id}), in {game.Folder}");
            if (remove)
            {
                string removed = LaunchOptions.Remove(current);
                int rc = removed == current
                    ? Report("Its launch options have nothing of Sommelier's; left as they are.")
                    : ApplyLaunchOptions(config, text, game, current, removed);
                if (File.Exists(Path.Combine(game.Folder, "sommelier-patch.txt")))
                    rc |= Patcher.Unpatch(game.Folder);
                if (hasPrefix && File.Exists(Path.Combine(prefix, "drive_c", "windows", "system32", "sommelier_sapi.dll")))
                {
                    string removeWine = Bottle.DefaultWine(prefix);
                    if (File.Exists(removeWine))
                        rc |= Bottle.Remove(prefix, removeWine);
                    else
                    {
                        Console.Error.WriteLine($"sommelier: no Wine at {removeWine}, so the prefix keeps Sommelier's SAPI and NVDA server");
                        rc |= 1;
                    }
                }
                return rc;
            }

            if (!hasPrefix)
            {
                Console.Error.WriteLine($"sommelier: {game.Name} has no Wine prefix yet ({prefix}).");
                Console.Error.WriteLine("In Steam, set it to NotProton (Properties, Compatibility), launch it once, quit it, and run setup again.");
                Console.Error.WriteLine("A game Steam runs natively on the Mac has no prefix and needs no Sommelier.");
                return 1;
            }
            var overrides = new List<string>();
            if (Patcher.Patch(game.Folder, dlls, addNvda: false, overrides) != 0)
                return 1;
            string wine = Bottle.DefaultWine(prefix);
            if (!File.Exists(wine))
            {
                Console.Error.WriteLine($"sommelier: no Wine at {wine}");
                return 1;
            }
            if (Bottle.Add(prefix, wine, dlls) != 0)
                return 1;
            Console.WriteLine("Its prefix has Sommelier's SAPI, OneCore and NVDA server.");
            return ApplyLaunchOptions(config, text, game, current, LaunchOptions.Add(current, RunPath, overrides));
        }

        // Every installed game in every Steam library.
        internal static List<SteamGame> FindSteamGames(string steam)
        {
            var games = new List<SteamGame>();
            foreach (string lib in SteamLibraries(steam))
            {
                string apps = Path.Combine(lib, "steamapps");
                if (!Directory.Exists(apps))
                    continue;
                foreach (string acf in Directory.EnumerateFiles(apps, "appmanifest_*.acf"))
                {
                    VdfNode state;
                    try
                    {
                        state = Vdf.Parse(File.ReadAllText(acf)).Child("AppState");
                    }
                    catch (FormatException)
                    {
                        continue;
                    }
                    if (state?["appid"] is not string id || state["installdir"] is not string dir)
                        continue;
                    games.Add(new SteamGame
                    {
                        Id = id,
                        Name = state["name"] ?? id,
                        Folder = Path.Combine(apps, "common", dir),
                        Library = lib,
                    });
                }
            }
            return games;
        }

        // Every Steam library folder, Steam's own first.
        internal static List<string> SteamLibraries(string steam)
        {
            var libraries = new List<string>();
            string folders = Path.Combine(steam, "steamapps", "libraryfolders.vdf");
            if (File.Exists(folders))
                foreach (var lib in Vdf.Parse(File.ReadAllText(folders)).Child("libraryfolders")?.Children ?? new List<VdfNode>())
                    if (lib["path"] is string p && Directory.Exists(p))
                        libraries.Add(p);
            if (!libraries.Any(l => Path.GetFullPath(l).TrimEnd('/') == Path.GetFullPath(steam).TrimEnd('/')))
                libraries.Insert(0, steam);
            return libraries;
        }

        // The signed-in account's localconfig.vdf: the only account, or the one loginusers.vdf marks most recent.
        internal static string LocalConfig(string steam, bool quiet = false)
        {
            string userdata = Path.Combine(steam, "userdata");
            var accounts = Directory.Exists(userdata)
                ? Directory.GetDirectories(userdata)
                    .Where(d => Path.GetFileName(d).All(char.IsDigit) && File.Exists(Path.Combine(d, "config", "localconfig.vdf")))
                    .ToList()
                : new List<string>();
            string chosen = accounts.Count == 1 ? accounts[0] : null;
            if (chosen == null && accounts.Count > 1)
            {
                string login = Path.Combine(steam, "config", "loginusers.vdf");
                var users = File.Exists(login) ? Vdf.Parse(File.ReadAllText(login)).Child("users")?.Children : null;
                var recent = users?.FirstOrDefault(u => u["MostRecent"] == "1");
                if (recent != null && long.TryParse(recent.Key, out long id64))
                    chosen = accounts.FirstOrDefault(a => Path.GetFileName(a) == (id64 - SteamId64Base).ToString());
            }
            if (chosen == null)
            {
                if (quiet)
                    return null;
                Console.Error.WriteLine(accounts.Count == 0
                    ? $"sommelier: no Steam account's settings under {userdata}; sign in to Steam once first"
                    : "sommelier: several Steam accounts here and none marked as the last one signed in");
                return null;
            }
            return Path.Combine(chosen, "config", "localconfig.vdf");
        }

        private static int Report(string line)
        {
            Console.WriteLine(line);
            return 0;
        }

        private static int ApplyLaunchOptions(string config, string text, SteamGame game, string current, string wanted)
        {
            if (wanted == current)
                return Report($"Its launch options are already right: {wanted}");
            Console.WriteLine("Launch options: " + (wanted.Length == 0 ? "(none)" : wanted));
            if (SteamRunning())
            {
                if (wanted.Length > 0 && !ToClipboard(wanted))
                {
                    Console.Error.WriteLine("sommelier: could not put them on the clipboard; type them in by hand");
                    return 1;
                }
                Console.WriteLine(wanted.Length == 0
                    ? $"Steam is running, so nothing was written. In Steam, clear the launch options in {game.Name}'s Properties, General."
                    : $"Steam is running, so they are on the clipboard. In Steam, open {game.Name}'s Properties, General, and paste them"
                        + " into Launch Options in place of what is there.");
                return 0;
            }
            string edited = SetLaunchOptions(text, game.Id, wanted);
            if (edited == null)
            {
                Console.Error.WriteLine($"sommelier: {config} has no list of games to add launch options to;"
                    + " launch the game from Steam once, quit Steam, and run setup again");
                return 1;
            }
            File.Copy(config, config + ".sommelier-backup", overwrite: true);
            string tmp = config + ".sommelier-new";
            File.WriteAllText(tmp, edited, new UTF8Encoding(false));
            File.Move(tmp, config, overwrite: true);
            Console.WriteLine($"Written to Steam's settings (the previous file is {Path.GetFileName(config)}.sommelier-backup).");
            return 0;
        }

        // localconfig.vdf with the game's launch options set, every other byte as it was; null when it has no apps list.
        internal static string SetLaunchOptions(string text, string appId, string value)
        {
            var apps = Vdf.Parse(text).Path("UserLocalConfigStore", "Software", "Valve", "Steam", "apps");
            if (apps == null || apps.BlockOpen < 0)
                return null;
            var app = apps.Child(appId);
            if (app != null && app.Value == null)
            {
                var options = app.Child("LaunchOptions");
                if (options?.Value != null)
                    return text.Substring(0, options.ValueStart) + Vdf.Quote(value) + text.Substring(options.ValueEnd);
                return InsertBeforeClose(text, app.BlockClose, i => i + "\t\"LaunchOptions\"\t\t" + Vdf.Quote(value) + "\n");
            }
            if (app != null)
                return null;   // a value where a block belongs: not a file this understands
            return InsertBeforeClose(text, apps.BlockClose, i =>
                i + "\t" + Vdf.Quote(appId) + "\n"
                + i + "\t{\n"
                + i + "\t\t\"LaunchOptions\"\t\t" + Vdf.Quote(value) + "\n"
                + i + "\t}\n");
        }

        // Inserts lines just above a block's closing brace; lines gets the brace's indentation.
        private static string InsertBeforeClose(string text, int close, Func<string, string> lines)
        {
            int lineStart = text.LastIndexOf('\n', Math.Max(0, close - 1)) + 1;
            return text.Substring(0, lineStart) + lines(Vdf.IndentAt(text, close)) + text.Substring(lineStart);
        }

        internal static bool SteamRunning()
        {
            string forced = Environment.GetEnvironmentVariable("SOMMELIER_STEAM_RUNNING");
            if (forced == "0" || forced == "1")
                return forced == "1";
            return RunTool("/usr/bin/pgrep", new[] { "-x", "steam_osx" }, null, quiet: true) == 0;
        }

        private static bool ToClipboard(string text) => RunTool("/usr/bin/pbcopy", Array.Empty<string>(), text) == 0;

        // ---- Games outside Steam ----

        // DLLs a Visual Basic 6 game may need in the bottle. Wine has no VB6 runtime and no DirectX 7 for VB, and its
        // DirectX 8 for VB cannot create the DirectX8 object. A program needs the runtime when it imports
        // it by name, and DirectX for VB when it holds the class ID of DirectX7 or DirectX8, the object every use of
        // them starts from (VB6 keeps the class IDs it creates in binary; the DLLs' names appear in no game's exe).
        // The runtime goes in every bottle whether a game names it or not (Extras.PutVb6Runtime).
        private static readonly (string Dll, Guid? Class, string What)[] Runtimes =
        {
            ("msvbvm60.dll", null, "the Visual Basic 6 runtime"),
            ("dx7vb.dll", new Guid("E1211353-8E94-11D1-8808-00C04FC2C602"), "DirectX 7 for Visual Basic"),
            ("dx8vb.dll", new Guid("E7FF1300-96A5-11D3-AC85-00C04FC2C602"), "DirectX 8 for Visual Basic"),
        };

        private static int SetUpExe(string exe, List<string> gameArgs, bool remove, bool addNvda, string dlls, string bottleName)
        {
            string dir = Path.GetDirectoryName(exe);
            string stem = Path.GetFileNameWithoutExtension(exe);
            string app = Path.Combine(dir, stem + ".app");
            if (remove)
                return RemoveExeGame(exe);
            if (!Patcher.IsWindowsProgram(exe))
            {
                Console.Error.WriteLine($"sommelier: {exe} is not a Windows program");
                return 1;
            }
            if (Patcher.RefuseCatchAll(dir))
                return 1;
            if (Directory.Exists(app) && !IsLauncher(app))
            {
                Console.Error.WriteLine($"sommelier: {app} exists and is not a Sommelier launcher; left alone");
                return 1;
            }
            string wine = Path.Combine(CrossOverBin, "wineloader");
            if (!File.Exists(wine))
            {
                Console.Error.WriteLine("sommelier: CrossOver is not in /Applications");
                return 1;
            }
            string prefix = EnsureBottle(bottleName);
            if (prefix == null)
                return 1;
            if (!Bottle.IsCurrent(prefix, dlls))
            {
                if (Bottle.Add(prefix, wine, dlls) != 0)
                    return 1;
                Console.WriteLine($"The bottle \"{bottleName}\" has Sommelier's SAPI, OneCore and NVDA server.");
            }
            var overrides = new List<string>();
            if (Patcher.Patch(dir, dlls, addNvda, overrides) != 0)
                return 1;
            var missing = PutRuntimes(dir, prefix, wine);
            if (Extras.IsDotNetFramework(exe) && !Extras.HasDotNet48(prefix) && !Extras.InstallDotNet48(prefix, wine, bottleName))
                missing.Add("the game needs Microsoft's .NET Framework, which the bottle does not have yet (see above). Until it "
                    + "does, the game runs on Wine Mono, which runs many .NET games but not all.");
            WriteLauncher(app, exe, dir, gameArgs, overrides, bottleName);
            Games.Record(new Games.ExeGame { Exe = exe, Args = gameArgs, AddNvda = addNvda, Bottle = bottleName });
            foreach (string m in missing)
                Console.WriteLine("Warning: " + m);
            Console.WriteLine($"Open {app} to play with speech.");
            return 0;
        }

        // Deletes a game's launcher, unpatches its folder unless another launcher there uses it, and takes it off the
        // list. A game whose folder is gone has nothing left to take out but its entry.
        internal static int RemoveExeGame(string exe)
        {
            string dir = Path.GetDirectoryName(exe);
            int removed = Directory.Exists(dir)
                ? RemoveExe(dir, Path.Combine(dir, Path.GetFileNameWithoutExtension(exe) + ".app"))
                : 0;
            if (removed == 0)
                Games.Forget(exe);
            return removed;
        }

        private static int RemoveExe(string dir, string app)
        {
            if (Directory.Exists(app) && IsLauncher(app))
            {
                Directory.Delete(app, recursive: true);
                Console.WriteLine($"Removed {Path.GetFileName(app)}");
            }
            else
                Console.WriteLine($"No Sommelier launcher at {app}.");
            var others = Directory.EnumerateDirectories(dir, "*.app").Where(IsLauncher).Select(Path.GetFileName).ToList();
            if (others.Count > 0)
            {
                Console.WriteLine($"The folder stays patched for {string.Join(", ", others)}.");
                return 0;
            }
            return File.Exists(Path.Combine(dir, "sommelier-patch.txt")) ? Patcher.Unpatch(dir) : 0;
        }

        // The CrossOver bottle a game was installed into (its exe under that bottle's drive_c), or null. Such a game
        // runs in its own bottle, where its installer left what it needs, rather than in the shared one.
        private static string BottleHolding(string exe)
        {
            string bottles = Path.Combine(Home, "Library", "Application Support", "CrossOver", "Bottles") + "/";
            if (!exe.StartsWith(bottles, StringComparison.OrdinalIgnoreCase))
                return null;
            string[] parts = exe.Substring(bottles.Length).Split('/');
            return parts.Length > 2 && parts[1].Equals("drive_c", StringComparison.OrdinalIgnoreCase) ? parts[0] : null;
        }

        // The bottle's prefix, made with cxbottle the first time.
        internal static string EnsureBottle(string name)
        {
            string prefix = Path.Combine(Home, "Library", "Application Support", "CrossOver", "Bottles", name);
            if (Directory.Exists(Path.Combine(prefix, "drive_c")))
                return prefix;
            string cxbottle = Path.Combine(CrossOverBin, "cxbottle");
            if (!File.Exists(cxbottle))
            {
                Console.Error.WriteLine("sommelier: CrossOver is not in /Applications");
                return null;
            }
            Console.WriteLine($"Making the CrossOver bottle \"{name}\" (Windows 10, 64-bit)...");
            int rc = RunTool(cxbottle, new[] { "--bottle", name, "--create", "--template", "win10_64",
                "--description", "Windows games set up by Sommelier" }, null);
            if (rc != 0 || !Directory.Exists(Path.Combine(prefix, "drive_c")))
            {
                Console.Error.WriteLine($"sommelier: cxbottle could not make the bottle \"{name}\"");
                return null;
            }
            return prefix;
        }

        // Puts in the bottle what Visual Basic 6 games need and Wine lacks: the VB6 runtime (always; the game's copy
        // or Microsoft's), DirectX for VB from the game's own copies for each one its programs name, and, for a VB6
        // game, the ActiveX controls it ships. Returns what is still missing, as warnings.
        private static List<string> PutRuntimes(string dir, string prefix, string wine)
        {
            var files = Directory.EnumerateFiles(dir, "*", new EnumerationOptions
            {
                RecurseSubdirectories = true,
                IgnoreInaccessible = true,
                AttributesToSkip = FileAttributes.ReparsePoint,
            }).ToList();
            var programs = files.Where(f => (f.EndsWith(".exe", StringComparison.OrdinalIgnoreCase)
                    || f.EndsWith(".dll", StringComparison.OrdinalIgnoreCase)
                    || f.EndsWith(".ocx", StringComparison.OrdinalIgnoreCase))
                && !Runtimes.Any(r => Path.GetFileName(f).Equals(r.Dll, StringComparison.OrdinalIgnoreCase))
                && new FileInfo(f).Length < 64L * 1024 * 1024).ToList();
            string windows = Path.Combine(prefix, "drive_c", "windows");
            string winDir = Directory.Exists(Path.Combine(windows, "syswow64")) ? "syswow64" : "system32";
            var needed = new HashSet<string>();
            foreach (string p in programs)
            {
                byte[] data;
                try
                {
                    data = File.ReadAllBytes(p);
                }
                catch (IOException)
                {
                    continue;
                }
                foreach (var r in Runtimes)
                    if (!needed.Contains(r.Dll) && (r.Class is Guid g ? data.AsSpan().IndexOf(g.ToByteArray()) >= 0 : Names(data, r.Dll)))
                        needed.Add(r.Dll);
            }
            var missing = new List<string>();
            const string Vb6 = "msvbvm60.dll";
            string shippedVb6 = files.FirstOrDefault(f => Path.GetFileName(f).Equals(Vb6, StringComparison.OrdinalIgnoreCase)
                && !IsWineDll(f) && Patcher.IsWindowsProgram(f));
            if (!Extras.PutVb6Runtime(prefix, wine, shippedVb6, dir) && needed.Contains(Vb6))
                missing.Add($"the game uses the Visual Basic 6 runtime ({Vb6}), which the bottle does not have yet (see above). "
                    + "Set the game up again to try again.");
            foreach (var r in Runtimes)
            {
                if (r.Dll == Vb6 || !needed.Contains(r.Dll))
                    continue;
                string dest = Path.Combine(windows, winDir, r.Dll);
                if (File.Exists(dest) && !IsWineDll(dest))
                    continue;
                string shipped = files.FirstOrDefault(f => Path.GetFileName(f).Equals(r.Dll, StringComparison.OrdinalIgnoreCase)
                    && !IsWineDll(f) && Patcher.IsWindowsProgram(f));
                if (shipped == null)
                {
                    missing.Add($"the game uses {r.What} ({r.Dll}), which Wine lacks and the bottle does not have yet. Copy "
                        + $"{r.Dll} into the game's folder from a game that ships it (or the runtime's installer), and run setup again.");
                    continue;
                }
                File.Copy(shipped, dest, overwrite: true);
                int rc = Bottle.RunWine(prefix, wine, new List<string> { $"C:\\windows\\{winDir}\\regsvr32.exe", "/s",
                    $"C:\\windows\\{winDir}\\{r.Dll}" }, quiet: true);
                Console.WriteLine(rc == 0
                    ? $"Put {r.What} in the bottle, from {Path.GetRelativePath(dir, shipped)}."
                    : $"Put {r.What} in the bottle, from {Path.GetRelativePath(dir, shipped)}, but registering it failed.");
            }
            if (needed.Contains(Vb6))
                Extras.RegisterControls(prefix, wine, files, dir);
            return missing;
        }

        // Whether the program's bytes name this DLL in ASCII, ignoring case, as an import does.
        private static bool Names(byte[] data, string name)
        {
            byte[] n = Encoding.ASCII.GetBytes(name.ToLowerInvariant());
            for (int i = 0; i + n.Length <= data.Length; i++)
            {
                int j = 0;
                while (j < n.Length && (data[i + j] | 0x20) == n[j])
                    j++;
                if (j == n.Length)
                    return true;
            }
            return false;
        }

        // Wine's own DLLs and the placeholders it puts in system32 say so in their DOS header.
        internal static bool IsWineDll(string path)
        {
            try
            {
                using var f = File.OpenRead(path);
                var head = new byte[Math.Min(128, f.Length)];
                f.ReadExactly(head);
                string s = Encoding.ASCII.GetString(head);
                return s.Contains("Wine builtin DLL", StringComparison.Ordinal) || s.Contains("Wine placeholder DLL", StringComparison.Ordinal);
            }
            catch (IOException)
            {
                return false;
            }
        }

        private static bool IsLauncher(string app)
        {
            string plist = Path.Combine(app, "Contents", "Info.plist");
            return File.Exists(plist) && File.ReadAllText(plist).Contains("<key>" + LauncherKey + "</key>", StringComparison.Ordinal);
        }

        // An app bundle whose program is a shell script: sommelier-run, then CrossOver's wine in the bottle, waiting for
        // the game and anything it starts, from the game's folder, with a native-first override for each proxy DLL.
        private static void WriteLauncher(string app, string exe, string dir, List<string> gameArgs, List<string> overrides,
            string bottleName)
        {
            string name = Path.GetFileNameWithoutExtension(app);
            string tmp = app + ".sommelier-new";
            if (Directory.Exists(tmp))
                Directory.Delete(tmp, recursive: true);
            Directory.CreateDirectory(Path.Combine(tmp, "Contents", "MacOS"));
            // CrossOver's wine command replaces WINEDLLOVERRIDES with its own --dll option, so the overrides go there
            // rather than through sommelier-run's --dll.
            var cmd = new List<string> { Sh(RunPath), Sh(Path.Combine(CrossOverBin, "wine")), "--bottle " + Sh(bottleName) };
            if (overrides.Count > 0)
                cmd.Add("--dll " + Sh(string.Join(";", overrides.Select(o => o + "=n,b"))));
            cmd.Add("--wait-children");
            cmd.Add("--workdir " + Sh(dir));
            cmd.Add(Sh(exe));   // its Mac path: wine turns an argument naming a Mac file into a Windows path
            cmd.AddRange(gameArgs.Select(Sh));
            string script = "#!/bin/sh\n"
                + $"# Written by `sommelier setup`: runs {Path.GetFileName(exe)} in the CrossOver bottle \"{bottleName}\", speaking\n"
                + "# through Sommelier. Run setup again to change it; `sommelier setup --remove` with the exe deletes it.\n"
                + "cd " + Sh(dir) + " || exit 1\n"
                + "exec " + string.Join(" ", cmd) + "\n";
            string program = Path.Combine(tmp, "Contents", "MacOS", "launch");
            File.WriteAllText(program, script);
            File.SetUnixFileMode(program, UnixFileMode.UserRead | UnixFileMode.UserWrite | UnixFileMode.UserExecute
                | UnixFileMode.GroupRead | UnixFileMode.GroupExecute | UnixFileMode.OtherRead | UnixFileMode.OtherExecute);
            string id = new string(name.Select(c => char.IsAsciiLetterOrDigit(c) ? c : '-').ToArray());
            string plist = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                + "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                + "<plist version=\"1.0\">\n<dict>\n"
                + Entry("CFBundleExecutable", "launch")
                + Entry("CFBundleIdentifier", "local.sommelier.launcher." + id)
                + Entry("CFBundleName", name)
                + Entry("CFBundlePackageType", "APPL")
                + Entry("CFBundleShortVersionString", "1.0")
                + "\t<key>LSUIElement</key>\n\t<true/>\n"
                + Entry(LauncherKey, exe)
                + "</dict>\n</plist>\n";
            File.WriteAllText(Path.Combine(tmp, "Contents", "Info.plist"), plist);
            if (Directory.Exists(app))
                Directory.Delete(app, recursive: true);
            Directory.Move(tmp, app);
        }

        private static string Entry(string key, string value) =>
            $"\t<key>{SecurityElement.Escape(key)}</key>\n\t<string>{SecurityElement.Escape(value)}</string>\n";

        // In single quotes, for a shell.
        private static string Sh(string s) => "'" + s.Replace("'", "'\\''") + "'";

        // Runs a Mac program to the end; its output is shown unless quiet.
        private static int RunTool(string program, IEnumerable<string> args, string stdin, bool quiet = false)
        {
            var psi = new ProcessStartInfo(program)
            {
                UseShellExecute = false,
                RedirectStandardInput = stdin != null,
                RedirectStandardOutput = quiet,
                RedirectStandardError = quiet,
            };
            foreach (string a in args)
                psi.ArgumentList.Add(a);
            try
            {
                using var p = Process.Start(psi);
                if (stdin != null)
                {
                    p.StandardInput.Write(stdin);
                    p.StandardInput.Close();
                }
                if (quiet)
                {
                    p.StandardOutput.ReadToEnd();
                    p.StandardError.ReadToEnd();
                }
                if (!p.WaitForExit(300_000))
                {
                    try { p.Kill(); } catch (InvalidOperationException) { }
                    return -1;
                }
                return p.ExitCode;
            }
            catch (System.ComponentModel.Win32Exception)
            {
                return -1;
            }
        }
    }
}
