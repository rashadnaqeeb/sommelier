// `sommelier patch <game folder>` and `sommelier unpatch <game folder>`: put Sommelier's Windows DLLs into a
// game, and take them out again.
//
// patch:
//   - next to every prism.dll that has an Orca backend, the Prism Orca forwarder of the same bitness;
//   - every NVDA controller client DLL (nvdaControllerClient32.dll, 64, or unsuffixed) is replaced by the
//     stand-in of the same name and bitness, and the original kept beside it as <name>.orig;
//   - with --add-nvda, the stand-in also goes next to each exe in the game folder that has none (BGT and NVGT
//     games that ship no NVDA client);
//   - reports the DLL overrides the game looks like it needs (a doorstop winhttp.dll, a proxy version.dll),
//     and the Steam launch options that set them.
// Everything it changes is listed in sommelier-patch.txt in the game folder. Patching again refreshes the DLLs
// (and redoes a replacement a game update undid); unpatch reads the list, puts every original back, and
// removes the list.
//
// Sommelier's own DLLs carry the string "SOMMELIER-DLL", which is how patch and unpatch tell them from the game's.
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;

namespace Sommelier
{
    internal static class Patcher
    {
        private const string ListName = "sommelier-patch.txt";
        private const string Forwarder = "prism_orca_bridge.dll";
        private static readonly byte[] Marker = Encoding.ASCII.GetBytes("SOMMELIER-DLL");
        private static readonly string[] NvdaNames = { "nvdaControllerClient32.dll", "nvdaControllerClient64.dll", "nvdaControllerClient.dll" };

        // Windows DLLs that Wine has its own builtin copy of, and that mod loaders ship a proxy of. Wine loads
        // its builtin first, so the proxy only loads with a native-first override.
        private static readonly string[] ProxyNames = { "winhttp", "version", "winmm", "xinput1_3", "xinput1_4", "xinput9_1_0", "dinput8", "dsound" };

        // The Prism build in the Prismatoid package (Eliza Access, Blindfold): under Wine it picks NVDA and never
        // reaches the forwarder.
        private const string PrismatoidSha256 = "25e90d2e3a1aba6d54072ba4079eac209bf752f2a6e267be446b584416efb648";

        private enum Arch { Unknown, X86, X64 }

        private sealed class Entry
        {
            public string Kind;   // "added" or "replaced"
            public string Path;   // relative to the game folder, with '/'
        }

        public static int Run(string[] args)
        {
            string verb = args[0];
            string folder = null, dlls = null;
            bool addNvda = false;
            for (int i = 1; i < args.Length; i++)
            {
                if (args[i] == "--add-nvda" && verb == "patch")
                    addNvda = true;
                else if (args[i] == "--dlls" && i + 1 < args.Length)
                    dlls = args[++i];
                else if (folder == null && !args[i].StartsWith("--", StringComparison.Ordinal))
                    folder = args[i];
                else
                    return Usage();
            }
            if (folder == null)
                return Usage();
            folder = Path.GetFullPath(folder);
            if (!Directory.Exists(folder))
            {
                Console.Error.WriteLine($"sommelier: no folder {folder}");
                return 1;
            }
            try
            {
                return verb == "patch" ? Patch(folder, dlls ?? DefaultDllFolder(), addNvda, null) : Unpatch(folder);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
            {
                Console.Error.WriteLine("sommelier: " + ex.Message);
                return 1;
            }
        }

        private static int Usage()
        {
            Console.Error.WriteLine("usage: sommelier patch [--add-nvda] [--dlls <folder>] <game folder>");
            Console.Error.WriteLine("       sommelier unpatch <game folder>");
            return 2;
        }

        // Folders that hold many things besides one game: the home folder and its usual folders, a disk's top, and a
        // Windows drive's top or Program Files. A game exe saved straight into one of them would have every game
        // below it patched.
        internal static bool RefuseCatchAll(string folder)
        {
            if (!IsCatchAll(folder))
                return false;
            Console.Error.WriteLine($"sommelier: {folder} holds more than one game's files, and Sommelier changes everything"
                + " under the game's folder. Move the game into a folder of its own and try again.");
            return true;
        }

        private static bool IsCatchAll(string folder)
        {
            string dir = Path.TrimEndingDirectorySeparator(Path.GetFullPath(folder));
            string home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            if (dir.Length <= 1 || string.Equals(dir, home, StringComparison.OrdinalIgnoreCase))
                return true;
            string parent = Path.GetDirectoryName(dir);
            string name = Path.GetFileName(dir);
            if (string.Equals(parent, home, StringComparison.OrdinalIgnoreCase)
                && new[] { "Desktop", "Documents", "Downloads", "Applications", "Library" }.Contains(name, StringComparer.OrdinalIgnoreCase))
                return true;
            if (string.Equals(parent, "/Volumes", StringComparison.Ordinal)
                || new[] { "/Applications", "/Users", "/Users/Shared" }.Contains(dir, StringComparer.OrdinalIgnoreCase))
                return true;
            // A Windows user's Desktop, Documents or Downloads inside a bottle.
            if (dir.Contains("/drive_c/", StringComparison.OrdinalIgnoreCase)
                && string.Equals(Path.GetFileName(Path.GetDirectoryName(parent)), "users", StringComparison.OrdinalIgnoreCase)
                && new[] { "Desktop", "Documents", "Downloads" }.Contains(name, StringComparer.OrdinalIgnoreCase))
                return true;
            return new[] { "drive_c", "Program Files", "Program Files (x86)", "windows", "users" }
                .Contains(name, StringComparer.OrdinalIgnoreCase)
                && dir.Contains("/drive_c", StringComparison.OrdinalIgnoreCase);
        }

        // Installed: <Sommelier>/helper/Sommelier, with the DLLs in <Sommelier>/win/{x86,x64}.
        private static string DefaultDllFolder() =>
            Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "win"));

        // Patches root. With overrideNames, the DLL overrides the game needs are added to it instead of printed as
        // Steam launch options (`sommelier setup` makes those itself).
        internal static int Patch(string root, string dllFolder, bool addNvda, List<string> overrideNames)
        {
            if (RefuseCatchAll(root))
                return 1;
            foreach (string arch in new[] { "x86", "x64" })
                foreach (string name in new[] { Forwarder, "nvdaControllerClient.dll" })
                    if (!File.Exists(Path.Combine(dllFolder, arch, name)))
                    {
                        Console.Error.WriteLine($"sommelier: {Path.Combine(dllFolder, arch, name)} is missing (run mac/install.sh)");
                        return 1;
                    }

            var list = ReadList(root);
            var warnings = new List<string>();
            var changed = new List<string>();
            var overrides = new SortedDictionary<string, string>(StringComparer.Ordinal);
            var files = Directory.EnumerateFiles(root, "*", new EnumerationOptions
            {
                RecurseSubdirectories = true,
                IgnoreInaccessible = true,
                AttributesToSkip = FileAttributes.ReparsePoint,
            }).ToList();
            var exeFolders = new HashSet<string>(files
                .Where(f => f.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
                .Select(Path.GetDirectoryName));

            foreach (string file in files)
            {
                string name = Path.GetFileName(file);
                string dir = Path.GetDirectoryName(file);
                if (name.Equals("prism.dll", StringComparison.OrdinalIgnoreCase))
                {
                    byte[] data = File.ReadAllBytes(file);
                    Arch arch = PeArch(data);
                    if (arch == Arch.Unknown)
                    {
                        warnings.Add($"{Rel(root, file)}: not a Windows DLL Sommelier knows; skipped");
                        continue;
                    }
                    if (CheckPrism(root, file, data, warnings))
                        Place(root, Path.Combine(dir, Forwarder), Path.Combine(dllFolder, ArchDir(arch), Forwarder), list, changed);
                }
                else if (NvdaNames.Any(n => n.Equals(name, StringComparison.OrdinalIgnoreCase)))
                {
                    Arch arch = PeArch(File.ReadAllBytes(file));
                    if (arch == Arch.Unknown)
                    {
                        warnings.Add($"{Rel(root, file)}: not a Windows DLL Sommelier knows; skipped");
                        continue;
                    }
                    Place(root, file, Path.Combine(dllFolder, ArchDir(arch), "nvdaControllerClient.dll"), list, changed);
                }
                else if (name.EndsWith(".dll", StringComparison.OrdinalIgnoreCase) && exeFolders.Contains(dir))
                {
                    string stem = Path.GetFileNameWithoutExtension(name).ToLowerInvariant();
                    if (!ProxyNames.Contains(stem) || IsOurs(file) || overrides.ContainsKey(stem))
                        continue;
                    string why = stem == "winhttp" && File.Exists(Path.Combine(dir, "doorstop_config.ini"))
                        ? "Doorstop (BepInEx and other Unity loaders)"
                        : "a proxy loader";
                    overrides[stem] = $"{Rel(root, file)}, {why}";
                }
            }

            if (addNvda)
                AddNvda(root, dllFolder, list, changed, warnings);

            WriteList(root, list);
            foreach (string line in changed)
                Console.WriteLine(line);
            if (changed.Count == 0)
                Console.WriteLine(list.Count > 0
                    ? "Already patched; nothing changed."
                    : "Nothing in the game folder needs patching.");
            foreach (string w in warnings)
                Console.WriteLine("Warning: " + w);
            if (list.Count > 0)
                Console.WriteLine($"The changes are listed in {ListName}; `sommelier unpatch` undoes them.");
            foreach (var kv in overrides)
                Console.WriteLine($"Needs a DLL override for {kv.Key}: {kv.Value}.");
            if (overrideNames != null)
            {
                overrideNames.AddRange(overrides.Keys);
                return 0;
            }
            string run = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "sommelier-run"));
            string dllOption = overrides.Count > 0 ? " --dll " + string.Join(",", overrides.Keys) : "";
            Console.WriteLine("Steam launch options, in front of anything already there:");
            Console.WriteLine($"  \"{run}\"{dllOption} %command%");
            return 0;
        }

        // Puts Sommelier's DLL at target. An existing DLL that is not Sommelier's is kept as <target>.orig. The
        // change is listed (and the list saved) before any file moves, so a patch that fails partway can still be
        // undone: unpatch copes with a listed change that never happened.
        private static void Place(string root, string target, string source, List<Entry> list, List<string> changed)
        {
            string rel = Rel(root, target);
            byte[] ours = File.ReadAllBytes(source);
            if (File.Exists(target))
            {
                byte[] current = File.ReadAllBytes(target);
                if (Contains(current, Marker))
                {
                    Record(root, list, rel, File.Exists(target + ".orig") ? "replaced" : "added", keepKind: true);
                    if (!current.AsSpan().SequenceEqual(ours))
                    {
                        Write(target, ours);
                        changed.Add($"Updated {rel}");
                    }
                    return;
                }
                // The game's own copy, perhaps put back by a game update: it becomes the original.
                Record(root, list, rel, "replaced", keepKind: false);
                File.Move(target, target + ".orig", overwrite: true);
                Write(target, ours);
                changed.Add($"Replaced {rel} (the original is now {Path.GetFileName(target)}.orig)");
                return;
            }
            Record(root, list, rel, "added", keepKind: true);
            Write(target, ours);
            changed.Add($"Added {rel}");
        }

        // Lists rel as kind (an existing entry keeps its kind when keepKind) and saves the list if that changed it.
        private static void Record(string root, List<Entry> list, string rel, string kind, bool keepKind)
        {
            var entry = list.FirstOrDefault(e => e.Path.Equals(rel, StringComparison.OrdinalIgnoreCase));
            if (entry == null)
                list.Add(new Entry { Kind = kind, Path = rel });
            else if (!keepKind && entry.Kind != kind)
                entry.Kind = kind;
            else
                return;
            WriteList(root, list);
        }

        private static void AddNvda(string root, string dllFolder, List<Entry> list, List<string> changed, List<string> warnings)
        {
            var exes = Directory.EnumerateFiles(root, "*.exe", new EnumerationOptions { MatchCasing = MatchCasing.CaseInsensitive }).ToList();
            // A game that ships its own client already has the stand-in in its place.
            if (NvdaNames.Any(n => File.Exists(Path.Combine(root, n))
                    && list.FirstOrDefault(e => e.Path.Equals(n, StringComparison.OrdinalIgnoreCase))?.Kind != "added"))
                return;
            Arch unsuffixed = Arch.Unknown;
            foreach (string exe in exes)
            {
                Arch arch = PeArch(ReadHead(exe));
                if (arch == Arch.Unknown)
                    continue;
                string suffixed = arch == Arch.X86 ? "nvdaControllerClient32.dll" : "nvdaControllerClient64.dll";
                string source = Path.Combine(dllFolder, ArchDir(arch), "nvdaControllerClient.dll");
                if (!File.Exists(Path.Combine(root, suffixed)))
                    Place(root, Path.Combine(root, suffixed), source, list, changed);
                if (unsuffixed == Arch.Unknown)
                {
                    unsuffixed = arch;
                    if (!File.Exists(Path.Combine(root, "nvdaControllerClient.dll")))
                        Place(root, Path.Combine(root, "nvdaControllerClient.dll"), source, list, changed);
                }
                else if (unsuffixed != arch)
                {
                    string w = $"the game folder has both 32 and 64-bit exes; nvdaControllerClient.dll is the {ArchDir(unsuffixed)} one";
                    if (!warnings.Contains(w))
                        warnings.Add(w);
                }
            }
        }

        // Warns about Prism builds that do not reach the forwarder, and says how they speak instead. False for a build
        // with no Orca backend at all, which has no use for the forwarder.
        private static bool CheckPrism(string root, string file, byte[] data, List<string> warnings)
        {
            string rel = Rel(root, file);
            const string Bottle = "in a bottle (or Steam prefix) given Sommelier's pieces by `sommelier bottle` or `sommelier setup`";
            if (Convert.ToHexString(SHA256.HashData(data)).Equals(PrismatoidSha256, StringComparison.OrdinalIgnoreCase))
            {
                warnings.Add($"{rel} is the Prismatoid package's Prism build, which picks NVDA under Wine. It speaks through "
                    + $"Sommelier's NVDA server {Bottle}; Prism 0.18.3 or later would use the forwarder.");
                return true;
            }
            string version = PrismVersion(data);
            if (version is "0.18.0" or "0.18.1" or "0.18.2")
            {
                warnings.Add($"{rel} is Prism {version}, whose Windows build leaves out the backend the forwarder serves. It "
                    + $"falls back to SAPI, which speaks through Sommelier {Bottle}; Prism 0.18.3 or later would use the forwarder.");
                return true;
            }
            if (!Contains(data, Encoding.ASCII.GetBytes("Orca")) && !Contains(data, Encoding.Unicode.GetBytes("Orca"))
                && !Contains(data, Encoding.ASCII.GetBytes("orca_bridge")) && !Contains(data, Encoding.Unicode.GetBytes("orca_bridge")))
            {
                warnings.Add($"{rel} is an old Prism build with no Orca backend, so the forwarder is of no use to it. Under Wine "
                    + $"it picks NVDA, and speaks through Sommelier's NVDA server {Bottle}.");
                return false;
            }
            return true;
        }

        // Prism keeps its version as a string of its own, such as "0.18.4".
        private static string PrismVersion(byte[] data)
        {
            var pattern = new Regex(@"^0\.1\d\.\d{1,3}$");
            for (int i = 1; i + 6 < data.Length; i++)
            {
                if (data[i - 1] != 0 || data[i] != (byte)'0' || data[i + 1] != (byte)'.' || data[i + 2] != (byte)'1')
                    continue;
                int end = i;
                while (end < data.Length && end - i < 12 && data[end] != 0)
                    end++;
                if (end < data.Length && data[end] == 0)
                {
                    string s = Encoding.ASCII.GetString(data, i, end - i);
                    if (pattern.IsMatch(s))
                        return s;
                }
            }
            return null;
        }

        internal static int Unpatch(string root)
        {
            var list = ReadList(root);
            if (list.Count == 0)
            {
                Console.WriteLine($"Nothing to undo: no {ListName} in {root}.");
                return 0;
            }
            int problems = 0;
            foreach (var e in list)
            {
                string path = Path.Combine(root, e.Path.Replace('/', Path.DirectorySeparatorChar));
                string orig = path + ".orig";
                bool ours = File.Exists(path) && IsOurs(path);
                if (e.Kind == "added")
                {
                    if (ours)
                    {
                        File.Delete(path);
                        Console.WriteLine($"Removed {e.Path}");
                    }
                    else if (File.Exists(path))
                        Console.WriteLine($"Left {e.Path}: it is no longer Sommelier's");
                }
                else if (File.Exists(orig))
                {
                    if (ours || !File.Exists(path))
                    {
                        File.Move(orig, path, overwrite: true);
                        Console.WriteLine($"Restored {e.Path}");
                    }
                    else
                    {
                        // A game update put its own copy back; the kept one is older.
                        File.Delete(orig);
                        Console.WriteLine($"Kept {e.Path} (the game's own, from an update) and removed the older {Path.GetFileName(orig)}");
                    }
                }
                else if (ours)
                {
                    Console.WriteLine($"Could not restore {e.Path}: {Path.GetFileName(orig)} is gone. Verify the game's files in Steam to get it back.");
                    problems++;
                }
            }
            File.Delete(Path.Combine(root, ListName));
            Console.WriteLine(problems == 0 ? "The game is as it was before patching." : "Done, with the problems above.");
            return problems == 0 ? 0 : 1;
        }

        private static List<Entry> ReadList(string root)
        {
            var list = new List<Entry>();
            string path = Path.Combine(root, ListName);
            if (!File.Exists(path))
                return list;
            foreach (string line in File.ReadAllLines(path))
            {
                int space = line.IndexOf(' ');
                if (line.StartsWith('#') || space <= 0)
                    continue;
                string kind = line.Substring(0, space), rel = line.Substring(space + 1);
                // Only paths inside the game folder.
                if ((kind != "added" && kind != "replaced") || rel.Length == 0 || rel.StartsWith('/') || rel.Split('/').Contains(".."))
                    continue;
                if (!list.Any(e => e.Path.Equals(rel, StringComparison.OrdinalIgnoreCase)))
                    list.Add(new Entry { Kind = kind, Path = rel });
            }
            return list;
        }

        private static void WriteList(string root, List<Entry> list)
        {
            string path = Path.Combine(root, ListName);
            if (list.Count == 0)
            {
                File.Delete(path);
                return;
            }
            var sb = new StringBuilder();
            sb.Append("# Written by sommelier patch. `sommelier unpatch` reads it to undo these changes:\n");
            sb.Append("# added: a Sommelier DLL put here. replaced: a Sommelier DLL in place of the game's, kept as <name>.orig.\n");
            foreach (var e in list)
                sb.Append(e.Kind).Append(' ').Append(e.Path).Append('\n');
            File.WriteAllText(path, sb.ToString());
        }

        private static void Write(string path, byte[] data)
        {
            string tmp = path + ".sommelier-tmp";
            try
            {
                File.WriteAllBytes(tmp, data);
                File.Move(tmp, path, overwrite: true);
            }
            catch
            {
                File.Delete(tmp);
                throw;
            }
        }

        private static string Rel(string root, string path) =>
            Path.GetRelativePath(root, path).Replace(Path.DirectorySeparatorChar, '/');

        // Whether the file is a .NET program: its PE header names a CLI header.
        internal static bool IsDotNet(string path)
        {
            byte[] data = ReadHead(path);
            if (PeArch(data) == Arch.Unknown)
                return false;
            int pe = BitConverter.ToInt32(data, 0x3C);
            int opt = pe + 24;
            if (opt + 2 > data.Length)
                return false;
            ushort magic = BitConverter.ToUInt16(data, opt);
            int dirs = opt + (magic == 0x20b ? 112 : 96);   // the data directories, PE32+ or PE32
            int cli = dirs + 14 * 8;                         // the 15th: the CLI header
            return cli + 8 <= data.Length && BitConverter.ToUInt32(data, cli) != 0;
        }

        internal static bool IsWindowsProgram(string path) => File.Exists(path) && PeArch(ReadHead(path)) != Arch.Unknown;

        private static string ArchDir(Arch arch) => arch == Arch.X86 ? "x86" : "x64";

        private static bool IsOurs(string path) => Contains(File.ReadAllBytes(path), Marker);

        private static bool Contains(byte[] data, byte[] needle) => data.AsSpan().IndexOf(needle) >= 0;

        private static byte[] ReadHead(string path)
        {
            using var f = File.OpenRead(path);
            var buf = new byte[Math.Min(4096, f.Length)];
            f.ReadExactly(buf);
            return buf;
        }

        // The machine field of the PE header.
        private static Arch PeArch(byte[] data)
        {
            if (data.Length < 0x40 || data[0] != 'M' || data[1] != 'Z')
                return Arch.Unknown;
            int pe = BitConverter.ToInt32(data, 0x3C);
            if (pe < 0 || pe + 6 > data.Length || data[pe] != 'P' || data[pe + 1] != 'E' || data[pe + 2] != 0 || data[pe + 3] != 0)
                return Arch.Unknown;
            return BitConverter.ToUInt16(data, pe + 4) switch
            {
                0x14c => Arch.X86,
                0x8664 => Arch.X64,
                _ => Arch.Unknown,
            };
        }
    }
}
