// `sommelier uninstall --yes`: take Sommelier out of everything it set up, then delete its own files. Without
// --yes it says what it would do and changes nothing.
//
// First Steam: sommelier-run comes out of every game's launch options in every account's localconfig.vdf, installed
// or not; every installed game's folder that setup patched is unpatched; and every prefix in every library's
// compatdata with Sommelier's SAPI or NVDA server gets `bottle --remove`. Then each game in games.json (its launcher,
// its folder), and every CrossOver bottle with Sommelier's SAPI or NVDA server, whichever way it got them. Only when
// all of that worked are the files deleted, because launch options and launchers left behind would point at a
// sommelier-run that is gone: the command's link in ~/.local/bin, Steam's settings backups, the log, the download
// cache, and last ~/Library/Application Support/Sommelier itself, settings included. It refuses while a game runs
// with Sommelier, and while Steam is open when launch options need changing (Steam rewrites them when it quits).
//
// Games, their saves and the bottles stay, with what setup put in a bottle for its games (the Visual Basic 6
// runtime, a game's controls, .NET Framework 4.8): those are Microsoft's runtimes, which the games go on needing.
//
// For tests: --steam <folder> names another Steam folder, and SOMMELIER_STEAM_RUNNING=0 or 1 says whether to treat
// Steam as running.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;

namespace Sommelier
{
    internal static class Uninstall
    {
        private static string Home => Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
        private static string Support => Path.Combine(Home, "Library", "Application Support", "Sommelier");
        private const string ProfileLines = "\n# Added by Sommelier\nexport PATH=\"$HOME/.local/bin:$PATH\"\n";

        public static int Run(string[] args)
        {
            string steam = null;
            bool yes = false;
            for (int i = 1; i < args.Length; i++)
            {
                if (args[i] == "--yes")
                    yes = true;
                else if (args[i] == "--steam" && i + 1 < args.Length)
                    steam = args[++i];
                else
                    return Usage();
            }
            if (!yes)
            {
                Console.Error.WriteLine("sommelier uninstall --yes takes Sommelier out of every game and bottle it set up (Steam");
                Console.Error.WriteLine("launch options, game folders, launchers, Wine prefixes, CrossOver bottles), then deletes its");
                Console.Error.WriteLine("files, voices.txt and the game list included, its log and this command. Games, saves and");
                Console.Error.WriteLine("bottles stay. Nothing was changed.");
                return Usage();
            }
            steam ??= Path.Combine(Home, "Library", "Application Support", "Steam");
            try
            {
                return Remove(steam);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is FormatException
                || ex is InvalidOperationException || ex is System.ComponentModel.Win32Exception)
            {
                Console.Error.WriteLine("sommelier: " + ex.Message);
                Console.Error.WriteLine("sommelier: uninstalling stopped there; Sommelier's files are kept. Run it again once that is fixed.");
                return 1;
            }
        }

        private static int Usage()
        {
            Console.Error.WriteLine("usage: sommelier uninstall --yes [--steam <Steam folder>]");
            return 2;
        }

        private static int Remove(string steam)
        {
            if (GameRunning())
            {
                Console.Error.WriteLine("sommelier: a game is running with Sommelier; quit it, then uninstall");
                return 1;
            }
            bool hasSteam = Directory.Exists(Path.Combine(steam, "steamapps"));
            var configs = LocalConfigs(steam);
            if (Setup.SteamRunning() && configs.Any(c => Strip(File.ReadAllText(c), out _) != null))
            {
                Console.Error.WriteLine("sommelier: Steam is open, and Sommelier has to take itself out of games' launch options,"
                    + " which Steam rewrites when it quits; quit Steam, then uninstall");
                return 1;
            }
            var exeGames = Games.Load(strict: true);

            int failures = 0;
            if (hasSteam)
            {
                var names = Setup.FindSteamGames(steam).GroupBy(g => g.Id).ToDictionary(g => g.Key, g => g.First().Name);
                foreach (string config in configs)
                {
                    string text = File.ReadAllText(config);
                    string edited = Strip(text, out var apps);
                    if (edited == null)
                        continue;
                    string tmp = config + ".sommelier-new";
                    File.WriteAllText(tmp, edited, new UTF8Encoding(false));
                    File.Move(tmp, config, overwrite: true);
                    foreach (string id in apps)
                        Console.WriteLine($"Took sommelier-run out of {(names.TryGetValue(id, out string n) ? n : "app " + id)}'s launch options.");
                }
                foreach (var g in Setup.FindSteamGames(steam))
                    if (File.Exists(Path.Combine(g.Folder, "sommelier-patch.txt")))
                    {
                        Console.WriteLine(g.Name);
                        if (Patcher.Unpatch(g.Folder) != 0)
                            failures++;
                    }
                foreach (string lib in Setup.SteamLibraries(steam))
                {
                    string compat = Path.Combine(lib, "steamapps", "compatdata");
                    if (!Directory.Exists(compat))
                        continue;
                    foreach (string app in Directory.GetDirectories(compat).OrderBy(d => d, StringComparer.Ordinal))
                    {
                        string prefix = Path.Combine(app, "pfx");
                        if (!HasSommelier(prefix))
                            continue;
                        string id = Path.GetFileName(app);
                        Console.WriteLine($"The Wine prefix of {(names.TryGetValue(id, out string n) ? n : "app " + id)}");
                        failures += RemoveFromPrefix(prefix, Bottle.DefaultWine(prefix));
                    }
                }
            }
            foreach (Games.ExeGame g in exeGames)
            {
                Console.WriteLine(g.Exe);
                if (Setup.RemoveExeGame(g.Exe) != 0)
                    failures++;
            }
            foreach (string prefix in BottlesWithSommelier())
            {
                Console.WriteLine($"The CrossOver bottle \"{Path.GetFileName(prefix)}\"");
                failures += RemoveFromPrefix(prefix, Bottle.CrossOverWine);
            }
            if (failures > 0)
            {
                Console.Error.WriteLine($"sommelier: {failures} of those could not be undone (see above), so Sommelier's files are"
                    + " kept: what is left still uses them. Run uninstall again once that is fixed.");
                return 1;
            }
            // A game started while that ran would lose its helper with the files.
            if (GameRunning())
            {
                Console.Error.WriteLine("sommelier: a game started with Sommelier meanwhile, so its files are kept;"
                    + " quit the game, then uninstall again");
                return 1;
            }

            try
            {
                DeleteFiles(steam, configs);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
            {
                Console.Error.WriteLine("sommelier: " + ex.Message);
                Console.Error.WriteLine("sommelier: Sommelier is out of every game and bottle, but deleting its files stopped partway."
                    + $" Delete what is left of {Support} and ~/Library/Caches/Sommelier yourself.");
                return 1;
            }
            Console.WriteLine("Sommelier is uninstalled. Your games, their saves and your CrossOver bottles are as they were,"
                + " with the runtimes setup put in the bottles for their games.");
            if (Directory.Exists(Path.Combine(Home, "Library", "Application Support", "CrossOver", "Bottles", Setup.DefaultBottle)))
                Console.WriteLine($"The bottle \"{Setup.DefaultBottle}\", which Sommelier made for games outside Steam, holds their"
                    + " Windows-side settings and saves; delete it in CrossOver if you no longer want them.");
            return 0;
        }

        // Whether any account's launch options name sommelier-run, for `games --json`. A file Steam is halfway
        // through writing counts as no.
        internal static bool LaunchOptionsNameSommelier(string steam)
        {
            try
            {
                return LocalConfigs(steam).Any(c => Strip(File.ReadAllText(c), out _) != null);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is FormatException)
            {
                return false;
            }
        }

        // Every account's localconfig.vdf.
        private static List<string> LocalConfigs(string steam)
        {
            string userdata = Path.Combine(steam, "userdata");
            return Directory.Exists(userdata)
                ? Directory.GetDirectories(userdata)
                    .Select(d => Path.Combine(d, "config", "localconfig.vdf"))
                    .Where(File.Exists)
                    .OrderBy(f => f, StringComparer.Ordinal)
                    .ToList()
                : new List<string>();
        }

        // The file with sommelier-run taken out of every game's launch options, and the games changed; null when
        // none names it.
        private static string Strip(string text, out List<string> apps)
        {
            apps = new List<string>();
            while (true)
            {
                var list = Vdf.Parse(text).Path("UserLocalConfigStore", "Software", "Valve", "Steam", "apps");
                var app = list?.Children.FirstOrDefault(a => a.Value == null && LaunchOptions.HasRun(a.Child("LaunchOptions")?.Value));
                if (app == null)
                    return apps.Count > 0 ? text : null;
                string edited = Setup.SetLaunchOptions(text, app.Key, LaunchOptions.Remove(app.Child("LaunchOptions").Value));
                if (edited == null || edited == text)
                    throw new FormatException($"sommelier-run could not be taken out of app {app.Key}'s launch options");
                text = edited;
                apps.Add(app.Key);
            }
        }

        // A helper running for a game refreshes its marker every two seconds.
        private static bool GameRunning() =>
            Directory.Exists(Support)
            && Directory.EnumerateFiles(Support, "listening-*")
                .Any(f => !f.EndsWith(".tmp", StringComparison.Ordinal) && DateTime.UtcNow - File.GetLastWriteTimeUtc(f) < TimeSpan.FromSeconds(10));

        private static bool HasSommelier(string prefix)
        {
            string windows = Path.Combine(prefix, "drive_c", "windows");
            return File.Exists(Path.Combine(windows, "system32", Bottle.DllName))
                || File.Exists(Path.Combine(windows, "syswow64", Bottle.DllName))
                || File.Exists(Path.Combine(windows, "system32", Bottle.ServerName));
        }

        // CrossOver bottles with Sommelier's SAPI or NVDA server in them.
        private static List<string> BottlesWithSommelier()
        {
            string bottles = Path.Combine(Home, "Library", "Application Support", "CrossOver", "Bottles");
            if (!Directory.Exists(bottles))
                return new List<string>();
            return Directory.GetDirectories(bottles).Where(HasSommelier).OrderBy(b => b, StringComparer.OrdinalIgnoreCase).ToList();
        }

        // 0 when Sommelier is out of the prefix, or there is no Wine to run it with (then its games are silent rather
        // than broken, and the bottle is no longer one anything can run); 1 when removing failed.
        private static int RemoveFromPrefix(string prefix, string wine)
        {
            if (!File.Exists(wine))
            {
                Console.WriteLine($"There is no Wine at {wine}, so this prefix keeps Sommelier's SAPI and NVDA server;"
                    + " its games speak through nothing until it is set up for another screen reader.");
                return 0;
            }
            try
            {
                return Bottle.Remove(prefix, wine) == 0 ? 0 : 1;
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is System.ComponentModel.Win32Exception)
            {
                Console.Error.WriteLine("sommelier: " + ex.Message);
                return 1;
            }
        }

        private static void DeleteFiles(string steam, List<string> configs)
        {
            foreach (string config in configs)
                DeleteFile(config + ".sommelier-backup");
            DeleteFile(Path.Combine(Home, "Library", "Logs", "Sommelier.log"));
            DeleteFile(Path.Combine(Home, "Library", "Logs", "Sommelier.log.old"));
            DeleteFolder(Path.Combine(Home, "Library", "Caches", "Sommelier"));
            // The helper runs from Support and the command lives there, so both go last, the link after the folder:
            // a failure before then leaves a command that can run uninstall again.
            DeleteFolder(Support);
            // The command's link, when it is Sommelier's; and the PATH line link-command.sh added, when the folder it put
            // on the PATH is left empty.
            string bin = Path.Combine(Home, ".local", "bin");
            var link = new FileInfo(Path.Combine(bin, "sommelier"));
            if (link.LinkTarget != null && Path.GetFullPath(link.LinkTarget, bin).StartsWith(Support + "/", StringComparison.Ordinal))
            {
                link.Delete();
                Console.WriteLine($"Removed {link.FullName}");
                if (!Directory.EnumerateFileSystemEntries(bin).Any())
                {
                    Directory.Delete(bin);
                    string profile = Path.Combine(Home, ".zprofile");
                    string text = File.Exists(profile) ? File.ReadAllText(profile) : "";
                    if (text.Contains(ProfileLines, StringComparison.Ordinal))
                    {
                        File.WriteAllText(profile, text.Replace(ProfileLines, ""));
                        Console.WriteLine("Took ~/.local/bin back off the PATH in ~/.zprofile.");
                    }
                }
            }
        }

        private static void DeleteFile(string path)
        {
            if (!File.Exists(path))
                return;
            File.Delete(path);
            Console.WriteLine($"Removed {path}");
        }

        private static void DeleteFolder(string path)
        {
            if (!Directory.Exists(path))
                return;
            Directory.Delete(path, recursive: true);
            Console.WriteLine($"Removed {path}");
        }
    }
}
