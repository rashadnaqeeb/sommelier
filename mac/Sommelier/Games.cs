// `sommelier games --json`: every game Sommelier can set up or has set up, with its state, for the Sommelier app.
// Steam's Windows games come from Steam's libraries; games outside Steam from games.json, which `sommelier setup`
// writes when it sets one up and `setup --remove` takes it out of again.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Sommelier
{
    internal static class Games
    {
        // A game set up outside Steam, as setup was given it.
        internal sealed class ExeGame
        {
            public string Exe;
            public List<string> Args = new List<string>();
            public bool AddNvda;
            public string Bottle;
        }

        private static string Home => Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);

        public static string RegistryPath => Path.Combine(Home, "Library", "Application Support", "Sommelier", "games.json");

        // Steam's own tools, which are not games.
        private static readonly HashSet<string> SteamTools = new HashSet<string> { "228980" };

        // The games in games.json. An entry that cannot be read is skipped; a file that cannot be read at all is copied
        // to games.json.unreadable first, so the next save, which writes only what was read, loses nothing for good.
        // strict: a file or entry that cannot be read throws instead (uninstall must not miss a game).
        public static List<ExeGame> Load(bool strict = false)
        {
            var list = new List<ExeGame>();
            if (!File.Exists(RegistryPath))
                return list;
            JsonArray array;
            try
            {
                array = JsonNode.Parse(File.ReadAllText(RegistryPath)) as JsonArray
                    ?? throw new JsonException("it is not a list");
            }
            catch (Exception ex) when (ex is IOException || ex is JsonException || ex is UnauthorizedAccessException)
            {
                if (strict)
                    throw new IOException($"{RegistryPath} could not be read ({ex.Message})", ex);
                string kept = RegistryPath + ".unreadable";
                try
                {
                    File.Copy(RegistryPath, kept, overwrite: true);
                }
                catch (Exception copy) when (copy is IOException || copy is UnauthorizedAccessException)
                {
                }
                Console.Error.WriteLine($"sommelier: {RegistryPath} could not be read ({ex.Message}); a copy is in {kept}");
                return list;
            }
            foreach (JsonNode n in array)
            {
                try
                {
                    if (n?["exe"]?.GetValue<string>() is not string exe)
                        continue;
                    list.Add(new ExeGame
                    {
                        Exe = exe,
                        Args = (n["args"] as JsonArray)?.Select(a => a?.GetValue<string>()).Where(a => a != null).ToList()
                            ?? new List<string>(),
                        AddNvda = n["addNvda"]?.GetValue<bool>() ?? false,
                        Bottle = n["bottle"]?.GetValue<string>(),
                    });
                }
                catch (Exception ex) when (ex is InvalidOperationException || ex is FormatException)
                {
                    if (strict)
                        throw new IOException($"an entry in {RegistryPath} could not be read ({ex.Message})", ex);
                    Console.Error.WriteLine($"sommelier: an entry in {RegistryPath} could not be read ({ex.Message}); skipped");
                }
            }
            return list;
        }

        private static void Save(List<ExeGame> games)
        {
            var array = new JsonArray();
            foreach (ExeGame g in games.OrderBy(g => g.Exe, StringComparer.OrdinalIgnoreCase))
                array.Add(new JsonObject
                {
                    ["exe"] = g.Exe,
                    ["args"] = new JsonArray(g.Args.Select(a => (JsonNode)a).ToArray()),
                    ["addNvda"] = g.AddNvda,
                    ["bottle"] = g.Bottle,
                });
            Directory.CreateDirectory(Path.GetDirectoryName(RegistryPath));
            string tmp = $"{RegistryPath}.{Environment.ProcessId}.new";
            File.WriteAllText(tmp, array.ToJsonString(new JsonSerializerOptions { WriteIndented = true }) + "\n");
            File.Move(tmp, RegistryPath, overwrite: true);
        }

        public static void Record(ExeGame game)
        {
            var games = Load().Where(g => !SameFile(g.Exe, game.Exe)).ToList();
            games.Add(game);
            Save(games);
        }

        public static void Forget(string exe)
        {
            var games = Load();
            if (games.RemoveAll(g => SameFile(g.Exe, exe)) > 0)
                Save(games);
        }

        private static bool SameFile(string a, string b) => string.Equals(a, b, StringComparison.OrdinalIgnoreCase);

        public static int Run(string[] args)
        {
            try
            {
                return RunVerb(args);
            }
            catch (Exception ex) when (IsFileProblem(ex))
            {
                Console.Error.WriteLine("sommelier: " + ex.Message);
                return 1;
            }
        }

        private static int RunVerb(string[] args)
        {
            bool json = false;
            string steam = null;
            if (args.Length == 3 && args[1] == "--forget")
            {
                Forget(Path.GetFullPath(args[2]));
                Console.WriteLine($"{args[2]} is off Sommelier's list of games.");
                return 0;
            }
            for (int i = 1; i < args.Length; i++)
            {
                if (args[i] == "--json")
                    json = true;
                else if (args[i] == "--steam" && i + 1 < args.Length)
                    steam = args[++i];
                else
                    return Usage();
            }
            if (!json)
                return Usage();
            steam ??= Path.Combine(Home, "Library", "Application Support", "Steam");
            string dlls = Bottle.DefaultDllFolder();
            var list = new JsonArray();
            bool steamFound = Directory.Exists(Path.Combine(steam, "steamapps"));
            string steamProblem = null;
            if (steamFound)
            {
                // Steam's files are Steam's, and may be half written while it runs: one that cannot be read leaves the
                // Steam games out, with the reason, rather than the whole list.
                try
                {
                    foreach (JsonObject g in SteamGames(steam, dlls).ToList())
                        list.Add(g);
                }
                catch (Exception ex) when (IsFileProblem(ex))
                {
                    steamProblem = ex.Message;
                }
            }
            foreach (ExeGame g in Load())
            {
                try
                {
                    list.Add(Describe(g, dlls));
                }
                catch (Exception ex) when (IsFileProblem(ex))
                {
                    Console.Error.WriteLine($"sommelier: {g.Exe} could not be checked: {ex.Message}");
                }
            }
            var result = new JsonObject
            {
                ["steamFound"] = steamFound,
                ["steamRunning"] = Setup.SteamRunning(),
                ["steamProblem"] = steamProblem,
                // Whether any account's launch options, for any game, installed or not, name sommelier-run: uninstalling
                // then needs Steam closed.
                ["steamOptionsNameSommelier"] = steamFound && Uninstall.LaunchOptionsNameSommelier(steam),
                ["games"] = list,
            };
            Console.WriteLine(result.ToJsonString());
            return 0;
        }

        private static bool IsFileProblem(Exception ex) =>
            ex is IOException || ex is UnauthorizedAccessException || ex is FormatException;

        private static int Usage()
        {
            Console.Error.WriteLine("usage: sommelier games --json [--steam <Steam folder>]");
            Console.Error.WriteLine("       sommelier games --forget <game exe>   (take a game outside Steam off the list)");
            return 2;
        }

        // States: "not-set-up", "set-up", "outdated" (set up with an older Sommelier, or a CrossOver update undid
        // part of it), "partly" (some of setup is there, not all), "needs-first-launch" (a Steam game with no Wine
        // prefix yet), "missing" (a game outside Steam whose exe is gone).
        private static IEnumerable<JsonObject> SteamGames(string steam, string dlls)
        {
            string config = Setup.LocalConfig(steam, quiet: true);
            VdfNode apps = null;
            try
            {
                if (config != null)
                    apps = Vdf.Parse(File.ReadAllText(config)).Path("UserLocalConfigStore", "Software", "Valve", "Steam", "apps");
            }
            catch (Exception ex) when (ex is IOException || ex is FormatException)
            {
            }
            foreach (var g in Setup.FindSteamGames(steam).OrderBy(g => g.Name, StringComparer.OrdinalIgnoreCase))
            {
                if (SteamTools.Contains(g.Id) || !Directory.Exists(g.Folder))
                    continue;
                string prefix = Path.Combine(g.Library, "steamapps", "compatdata", g.Id, "pfx");
                bool hasPrefix = Directory.Exists(Path.Combine(prefix, "drive_c"));
                if (!hasPrefix && (!Has(g.Folder, "*.exe", files: true) || Has(g.Folder, "*.app", files: false)))
                    continue;   // a game Steam runs natively on the Mac
                string options = apps?.Child(g.Id)?.Child("LaunchOptions")?.Value ?? "";
                bool hasRun = options.Contains("sommelier-run", StringComparison.Ordinal);
                bool hasSapi = hasPrefix && File.Exists(Path.Combine(prefix, "drive_c", "windows", "system32", "sommelier_sapi.dll"));
                bool patched = File.Exists(Path.Combine(g.Folder, "sommelier-patch.txt"));
                string state = !hasPrefix ? "needs-first-launch"
                    : hasRun && hasSapi ? (Bottle.IsCurrent(prefix, dlls) ? "set-up" : "outdated")
                    : hasRun || hasSapi || patched ? "partly"
                    : "not-set-up";
                yield return new JsonObject
                {
                    ["kind"] = "steam",
                    ["id"] = g.Id,
                    ["name"] = g.Name,
                    ["folder"] = g.Folder,
                    ["state"] = state,
                    ["launchOptions"] = options,
                    // Something of Sommelier's is there to remove, whatever the state.
                    ["removable"] = hasRun || hasSapi || patched,
                };
            }
        }

        private static JsonObject Describe(ExeGame g, string dlls)
        {
            string dir = Path.GetDirectoryName(g.Exe);
            string app = Path.Combine(dir, Path.GetFileNameWithoutExtension(g.Exe) + ".app");
            string bottle = g.Bottle ?? Setup.DefaultBottle;
            string prefix = Bottle.FindPrefix(bottle);
            string state = !File.Exists(g.Exe) ? "missing"
                : !Directory.Exists(app) ? "not-set-up"
                : prefix != null && Bottle.IsCurrent(prefix, dlls) ? "set-up"
                : "outdated";
            return new JsonObject
            {
                ["removable"] = true,
                ["kind"] = "exe",
                ["id"] = g.Exe,
                ["name"] = Path.GetFileNameWithoutExtension(g.Exe).Replace('_', ' '),
                ["folder"] = dir,
                ["state"] = state,
                ["exe"] = g.Exe,
                ["args"] = new JsonArray(g.Args.Select(a => (JsonNode)a).ToArray()),
                ["addNvda"] = g.AddNvda,
                ["bottle"] = bottle,
                ["launcher"] = app,
            };
        }

        // Whether a folder holds a file (a Windows program) or folder (a Mac app) matching the pattern near its top.
        // A Windows game's install folder has the one; a Mac game's has the other, though it may carry a Windows
        // launcher too.
        private static bool Has(string folder, string pattern, bool files)
        {
            try
            {
                var options = new EnumerationOptions
                {
                    RecurseSubdirectories = true,
                    MaxRecursionDepth = 2,
                    IgnoreInaccessible = true,
                    MatchCasing = MatchCasing.CaseInsensitive,
                    AttributesToSkip = FileAttributes.ReparsePoint,
                };
                return files ? Directory.EnumerateFiles(folder, pattern, options).Any()
                    : Directory.EnumerateDirectories(folder, pattern, options).Any();
            }
            catch (IOException)
            {
                return false;
            }
        }
    }
}
