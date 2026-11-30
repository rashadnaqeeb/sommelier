// `sommelier install [--bottle <name>] <installer or archive>`: install a Windows game from its installer without
// any of the installer's windows, then set it up (CLAUDE.md, sommelier install).
//
// An Inno Setup, NSIS or Windows Installer file runs in its silent mode in the CrossOver bottle ("Sommelier Games"
// unless --bottle names another), into C:\Program Files (x86)\<the game's name> (a Windows Installer file chooses its
// own folder). An installer that opens a window anyway (it wants a click, which a player without a screen reader
// in Wine cannot give), runs for an hour, or fails, is stopped; an Inno Setup or NSIS one is then unpacked into the
// same folder instead (innoextract, 7-Zip). A 7z, RAR or zip archive, self-extracting or not, is unpacked; when all
// it holds is an installer, that is installed in turn.
//
// The game's program is the one the installer's new Start menu or desktop shortcuts point at, or else the one
// program in the folder that is not an uninstaller, a setup or a runtime's installer, nearest the top. That one is
// set up as `sommelier setup <exe>` would. When it cannot tell, it says where the game went and returns 3, and the
// player picks the program.
//
// The last lines say "Installed into <folder>." and "The game's program is <exe>." (the app reads them).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;

namespace Sommelier
{
    internal static class Install
    {
        private enum Kind { Inno, Nsis, Msi, Archive, Unknown }

        private enum Outcome { Done, Asked, TimedOut, Failed }

        private const string ProgramFiles = "Program Files (x86)";
        private const int Unsure = 3;
        private static readonly TimeSpan Limit = TimeSpan.FromHours(1);

        // Programs that come with a game but are not it.
        private static readonly Regex NotTheGame = new Regex(
            @"^(unins\d*|uninst.*|.*setup.*|.*install.*|.*updat.*|vc_?redist.*|vcredist.*|dxsetup|dxwebsetup|dotnet.*|ndp\d.*|" +
            @".*crash.*|unitycrashhandler.*|.*redist.*|oalinst|physx.*|directx.*|python[w\d.]*|.*helper)\.exe$",
            RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        private static readonly Regex Installerish = new Regex(@"(setup|install).*\.exe$|\.msi$", RegexOptions.IgnoreCase);

        public static int Run(string[] args)
        {
            string file = null, bottle = null;
            for (int i = 1; i < args.Length; i++)
            {
                if (args[i] == "--bottle" && i + 1 < args.Length)
                    bottle = args[++i];
                else if (file == null && !args[i].StartsWith("--", StringComparison.Ordinal))
                    file = args[i];
                else
                    return Usage();
            }
            if (file == null)
                return Usage();
            if (!File.Exists(file))
            {
                Console.Error.WriteLine($"sommelier: no file {file}");
                return 1;
            }
            try
            {
                return InstallFile(Path.GetFullPath(file), bottle ?? Setup.DefaultBottle, nameHint: null);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException
                || ex is System.ComponentModel.Win32Exception || ex is InvalidOperationException)
            {
                Console.Error.WriteLine("sommelier: " + ex.Message);
                return 1;
            }
        }

        private static int Usage()
        {
            Console.Error.WriteLine("usage: sommelier install [--bottle <CrossOver bottle>] <installer or archive>");
            return 2;
        }

        // nameHint: for an installer found in an archive, the archive's name, which says more than "setup.exe".
        private static int InstallFile(string file, string bottleName, string nameHint)
        {
            if (Tool("innoextract") == null || Tool("7zz") == null)
            {
                Console.Error.WriteLine("sommelier: Sommelier's unpacking tools (innoextract, 7zz) are missing; install Sommelier again");
                return 1;
            }
            Kind kind = Identify(file, out string name, out bool named);
            if (nameHint != null && !named)
                name = nameHint;
            string fileName = Path.GetFileName(file);
            if (kind == Kind.Unknown)
            {
                Console.Error.WriteLine($"sommelier: {fileName} is not an installer Sommelier can run without its windows (Inno Setup, "
                    + "NSIS or Windows Installer) or an archive (7z, RAR, zip). Its windows would need clicking, which a screen "
                    + "reader cannot reach in Wine. If it is the game's own program, add it as a non-Steam game instead; if it is an "
                    + "installer, install it in CrossOver with sighted help, then add the game's program.");
                return 1;
            }
            if (!File.Exists(Bottle.CrossOverWine))
            {
                Console.Error.WriteLine("sommelier: CrossOver is not in /Applications");
                return 1;
            }
            string prefix = Setup.EnsureBottle(bottleName);
            if (prefix == null)
                return 1;
            string driveC = Path.Combine(prefix, "drive_c");

            string dir;
            var shortcuts = new List<string>();
            if (kind == Kind.Archive)
            {
                Console.WriteLine($"Unpacking {fileName}...");
                string work = Unpack(kind, file, driveC);
                if (work == null)
                    return 1;
                try
                {
                    string root = SingleFolder(work);
                    // A folder the archive keeps everything in names the game better than the archive's file name.
                    if (root != work && Clean(Path.GetFileName(root)) is { Length: > 0 } folder)
                        name = folder;
                    var installers = Directory.EnumerateFiles(root, "*", new EnumerationOptions { RecurseSubdirectories = true, IgnoreInaccessible = true })
                        .Where(f => Installerish.IsMatch(Path.GetFileName(f))).ToList();
                    var programs = Programs(root).Where(p => !NotTheGame.IsMatch(Path.GetFileName(p))).ToList();
                    // A lone program may be an installer with a plain name ("Manamon.exe").
                    if (programs.Count == 1 && Identify(programs[0], out _, out _) is Kind.Inno or Kind.Nsis or Kind.Msi)
                    {
                        installers.Insert(0, programs[0]);
                        programs.Clear();
                    }
                    if (programs.Count == 0)
                    {
                        // An archive that only carries an installer: install that (once; not an installer in it).
                        if (installers.Count == 0 || nameHint != null)
                        {
                            Console.Error.WriteLine($"sommelier: {fileName} holds no Windows program");
                            return 1;
                        }
                        string inner = installers.OrderBy(f => f.Count(c => c == '/')).ThenBy(f => f.Length).First();
                        Console.WriteLine($"{fileName} holds an installer, {Path.GetFileName(inner)}; installing that.");
                        return InstallFile(inner, bottleName, nameHint: name);
                    }
                    dir = FreeFolder(Path.Combine(driveC, ProgramFiles, name));
                    MoveInto(root, dir);
                }
                finally
                {
                    DeleteQuietly(work);
                }
            }
            else
            {
                // Inno Setup takes the folder from /DIR=. NSIS reads /D= only when it is not quoted, and Wine quotes an
                // argument with a space, so it, like Windows Installer, goes where it likes and the new files say where.
                dir = kind == Kind.Inno ? Path.Combine(driveC, ProgramFiles, name) : null;
                string win = dir == null ? null : @"C:\" + ProgramFiles + @"\" + name;
                string what = kind switch { Kind.Inno => "an Inno Setup installer", Kind.Nsis => "an NSIS installer", _ => "a Windows Installer package" };
                Console.WriteLine($"Installing {fileName} ({what}) in the bottle \"{bottleName}\", with its windows hidden...");
                // Installers keep their files' modification times, so what they wrote is told by the change time, which
                // nothing can set: every file outside C:\windows changed since this marker.
                string marker = Path.Combine(prefix, ".sommelier-install-start");
                File.WriteAllText(marker, "");
                var args = kind switch
                {
                    Kind.Inno => new List<string> { file, "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/SP-", "/DIR=" + win },
                    Kind.Nsis => new List<string> { file, "/S" },
                    _ => new List<string> { "msiexec", "/i", WindowsPath(file, driveC), "/qn", "/norestart" },
                };
                Outcome outcome = RunSilently(prefix, args, marker, out int code);
                var added = ChangedSince(driveC, marker);
                File.Delete(marker);
                shortcuts = added.Where(f => f.EndsWith(".lnk", StringComparison.OrdinalIgnoreCase)).ToList();
                if (dir == null)
                    dir = CommonFolder(added.Where(f => f.EndsWith(".exe", StringComparison.OrdinalIgnoreCase)
                        && !f.Contains("/Temp/", StringComparison.OrdinalIgnoreCase)), driveC);
                bool hasPrograms = dir != null && Directory.Exists(dir) && Programs(dir).Any();
                if (outcome != Outcome.Done || !hasPrograms)
                {
                    string why = outcome switch
                    {
                        Outcome.Asked => "The installer opened a window wanting an answer, which it should not do when installing silently, so Sommelier stopped it.",
                        Outcome.TimedOut => $"The installer was still running after {Limit.TotalMinutes:0} minutes, so Sommelier stopped it.",
                        Outcome.Failed => $"The installer failed (exit code {code}).",
                        _ => "The installer finished but put no program in the bottle.",
                    };
                    Console.WriteLine(why);
                    if (kind == Kind.Msi)
                    {
                        Console.Error.WriteLine("sommelier: " + why + " A Windows Installer package cannot be unpacked instead.");
                        return 1;
                    }
                    Console.WriteLine($"Unpacking {fileName} instead...");
                    string work = Unpack(kind, file, driveC);
                    if (work == null)
                        return 1;
                    try
                    {
                        string root = kind == Kind.Inno ? Path.Combine(work, "app") : NsisRoot(work);
                        if (!Directory.Exists(root) || !Programs(root).Any())
                        {
                            Console.Error.WriteLine($"sommelier: {fileName} holds no Windows program once unpacked");
                            return 1;
                        }
                        dir ??= FreeFolder(Path.Combine(driveC, ProgramFiles, name));
                        MoveInto(root, dir);
                    }
                    finally
                    {
                        DeleteQuietly(work);
                    }
                }
            }

            Console.WriteLine($"Installed into {dir}.");
            string exe = ChooseProgram(dir, shortcuts, driveC, name, out var others);
            if (exe == null)
            {
                Console.WriteLine("Sommelier could not tell which program is the game. The folder holds:");
                foreach (string p in others)
                    Console.WriteLine("  " + Path.GetRelativePath(dir, p));
                Console.WriteLine("Set up the game's program with `sommelier setup <exe>`, or Add a Non-Steam Game in the app.");
                return Unsure;
            }
            Console.WriteLine($"The game's program is {exe}.");
            return Setup.Run(new[] { "setup", exe });
        }

        // ---- What the file is ----

        // named: the name is the one the installer gives the game, not one made from the file's name.
        private static Kind Identify(string file, out string name, out bool named)
        {
            name = NameFrom(file);
            named = false;
            var head = new byte[8];
            using (var f = File.OpenRead(file))
                f.ReadAtLeast(head, head.Length, throwOnEndOfStream: false);
            if (file.EndsWith(".msi", StringComparison.OrdinalIgnoreCase)
                || head.AsSpan().SequenceEqual(new byte[] { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 }))
                return Kind.Msi;
            var (code, output) = Capture(Tool("innoextract"), new[] { "--info", file }, TimeSpan.FromMinutes(2));
            if (code == 0)
            {
                var m = Regex.Match(output, "Inspecting \"(.+?)\"");
                if (m.Success && Clean(m.Groups[1].Value) is { Length: > 0 } app)
                {
                    name = app;
                    named = true;
                }
                return Kind.Inno;
            }
            // innoextract 1.9 reads Inno Setup up to 6.2; a newer one still runs silently, and says what it is in
            // its setup data's header or its loader's manifest.
            if (Contains(file, 64 << 20, "Inno Setup Setup Data ("u8.ToArray(), "<description>Inno Setup</description>"u8.ToArray()))
                return Kind.Inno;
            (code, output) = Capture(Tool("7zz"), new[] { "l", "-slt", "--", file }, TimeSpan.FromMinutes(2));
            if (code != 0)
                return Kind.Unknown;
            // The archive's own description comes before the first entry's.
            string header = output.Split("\n----------", 2)[0];
            var types = Regex.Matches(header, @"^Type = (\S+)", RegexOptions.Multiline).Select(t => t.Groups[1].Value).ToList();
            if (types.Contains("Nsis"))
                return Kind.Nsis;
            if (types.Any(t => t is "7z" or "Rar" or "Rar5" or "zip" or "Cab"))
                return Kind.Archive;
            return Kind.Unknown;
        }

        // Whether any of these byte strings is in the file's first limit bytes.
        private static bool Contains(string file, int limit, params byte[][] needles)
        {
            int longest = needles.Max(n => n.Length);
            var buffer = new byte[(1 << 20) + longest];
            using var f = File.OpenRead(file);
            int kept = 0;
            for (long read = 0; read < limit;)
            {
                int n = f.Read(buffer, kept, buffer.Length - kept);
                if (n <= 0)
                    break;
                read += n;
                var span = buffer.AsSpan(0, kept + n);
                foreach (byte[] needle in needles)
                    if (span.IndexOf(needle) >= 0)
                        return true;
                kept = Math.Min(longest - 1, span.Length);
                span[^kept..].CopyTo(buffer);
            }
            return false;
        }

        // The file's name without the words installers add to it: "manamon_installer.exe" is "manamon".
        private static string NameFrom(string file)
        {
            string stem = Path.GetFileNameWithoutExtension(file).Replace('_', ' ');
            stem = Regex.Replace(stem, @"[\s.-]*(setup|installer|install|win32|win64|windows|x86|x64)\b", "", RegexOptions.IgnoreCase);
            stem = Clean(stem);
            return stem.Length > 0 ? stem : "Game";
        }

        // A name that works as a folder name on both sides.
        private static string Clean(string s)
        {
            s = Regex.Replace(s, @"[<>:""/\\|?*\x00-\x1f]", " ");
            return Regex.Replace(s, @"\s+", " ").Trim().Trim('.').Trim();
        }

        // ---- Running the installer ----

        // Runs the installer in the bottle, watching every two seconds for a window from one of the bottle's Wine
        // processes that started since: one that stays for six seconds is a question nobody can answer, so the
        // installer is stopped. A window from a program the install just wrote is the game, started by the installer
        // at its end; that is closed, and so is such a program still running once the installer has finished.
        private static Outcome RunSilently(string prefix, List<string> args, string marker, out int code)
        {
            code = 0;
            string driveC = Path.Combine(prefix, "drive_c");
            string server = ServerFolder(prefix);
            var before = WineProcesses().Keys.ToHashSet();
            Dictionary<int, string> Fresh() => Ours(WineProcesses().Where(p => !before.Contains(p.Key)), server);
            var psi = new ProcessStartInfo(Bottle.CrossOverWine)
            {
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
            };
            foreach (string a in args)
                psi.ArgumentList.Add(a);
            psi.Environment["WINEPREFIX"] = prefix;
            psi.Environment["WINEDEBUG"] = "-all";
            using var process = Process.Start(psi);
            process.OutputDataReceived += (_, _) => { };
            process.ErrorDataReceived += (_, _) => { };
            process.BeginOutputReadLine();
            process.BeginErrorReadLine();
            var started = DateTime.UtcNow;
            int asking = 0;
            while (!process.WaitForExit(2000))
            {
                var fresh = Fresh();
                var showing = ScreenWindows.Owners(fresh.Keys);
                var games = showing.Where(pid => IsInstalledProgram(fresh[pid], driveC, marker)).ToList();
                foreach (int pid in games)
                {
                    Console.WriteLine("The installer started the game at its end; closing it.");
                    Kill(pid);
                }
                asking = showing.Count > games.Count ? asking + 1 : 0;
                if (asking >= 3 || DateTime.UtcNow - started > Limit)
                {
                    Kill(process.Id);
                    foreach (var p in fresh.Where(p => !p.Value.StartsWith(@"C:\windows\", StringComparison.OrdinalIgnoreCase)))
                        Kill(p.Key);
                    process.WaitForExit(10_000);
                    return asking >= 3 ? Outcome.Asked : Outcome.TimedOut;
                }
            }
            code = process.ExitCode;
            // A game started without the installer waiting for it outlives the installer.
            Thread.Sleep(1000);
            foreach (var p in Fresh().Where(p => IsInstalledProgram(p.Value, driveC, marker)))
            {
                Console.WriteLine("The installer started the game at its end; closing it.");
                Kill(p.Key);
            }
            return code == 0 ? Outcome.Done : Outcome.Failed;
        }

        // Whether a Wine process runs a program the install just wrote (outside Temp and C:\windows): the game, or a
        // tool of the game's, which nothing waits for.
        private static bool IsInstalledProgram(string command, string driveC, string marker)
        {
            var m = Regex.Match(command, @"^([A-Za-z]:\\.*?\.exe)\b", RegexOptions.IgnoreCase);
            if (!m.Success || Regex.IsMatch(m.Groups[1].Value, @"^C:\\windows\\|\\Temp\\", RegexOptions.IgnoreCase))
                return false;
            string win = m.Groups[1].Value;
            string mac = char.ToUpperInvariant(win[0]) == 'C'
                ? Path.Combine(driveC, win[3..].Replace('\\', '/'))
                : char.ToUpperInvariant(win[0]) == 'Z' ? win[2..].Replace('\\', '/') : null;
            if (mac == null || !File.Exists(mac))
                return false;
            var (code, output) = Capture("/usr/bin/find", new[] { mac, "-cnewer", marker }, TimeSpan.FromSeconds(10));
            return code == 0 && output.Trim().Length > 0;
        }

        // Every Wine process keeps files open in its wineserver's folder, /tmp/.wine-<uid>/server-<device>-<inode>/,
        // named after the prefix's device and inode in hex: that ties a process to this bottle, not another bottle
        // or a Steam game's prefix. Null when the prefix cannot be read.
        private static string ServerFolder(string prefix)
        {
            var (code, output) = Capture("/usr/bin/stat", new[] { "-f", "%d %i", prefix }, TimeSpan.FromSeconds(10));
            var parts = output.Trim().Split(' ');
            return code == 0 && parts.Length == 2 && ulong.TryParse(parts[0], out ulong dev) && ulong.TryParse(parts[1], out ulong ino)
                ? $"/server-{dev:x}-{ino:x}/"
                : null;
        }

        // The ones of these processes that belong to the bottle (all of them when that cannot be told).
        private static Dictionary<int, string> Ours(IEnumerable<KeyValuePair<int, string>> processes, string server)
        {
            var all = processes.ToDictionary(p => p.Key, p => p.Value);
            if (server == null || all.Count == 0)
                return all;
            var (code, output) = Capture("/usr/sbin/lsof", new[] { "-a", "-p", string.Join(",", all.Keys), "-Fn" }, TimeSpan.FromSeconds(10));
            if (output.Trim().Length == 0)
                return code == 0 ? new Dictionary<int, string>() : all;
            var ours = new HashSet<int>();
            int pid = 0;
            foreach (string line in output.Split('\n'))
            {
                if (line.StartsWith('p'))
                    int.TryParse(line[1..], out pid);
                else if (line.StartsWith('n') && line.Contains(server, StringComparison.Ordinal))
                    ours.Add(pid);
            }
            return all.Where(p => ours.Contains(p.Key)).ToDictionary(p => p.Key, p => p.Value);
        }

        // Wine's processes, by pid: a Windows program shows its Windows path as its command (C:\..., Z:\...), and
        // start.exe runs one given by its Mac path.
        private static Dictionary<int, string> WineProcesses()
        {
            var result = new Dictionary<int, string>();
            var (code, output) = Capture("/bin/ps", new[] { "-A", "-o", "pid=,command=" }, TimeSpan.FromSeconds(10));
            if (code != 0)
                return result;
            foreach (string line in output.Split('\n'))
            {
                var m = Regex.Match(line, @"^\s*(\d+)\s+(.*)$");
                if (!m.Success)
                    continue;
                string command = m.Groups[2].Value;
                if (Regex.IsMatch(command, @"^[A-Za-z]:\\") || command.StartsWith("start.exe", StringComparison.OrdinalIgnoreCase))
                    result[int.Parse(m.Groups[1].Value)] = command;
            }
            return result;
        }

        private static void Kill(int pid)
        {
            try
            {
                using var p = Process.GetProcessById(pid);
                p.Kill();
            }
            catch (Exception ex) when (ex is ArgumentException || ex is InvalidOperationException
                || ex is System.ComponentModel.Win32Exception)
            {
            }
        }

        // A Mac path as Wine in this bottle sees it: C:\ inside its drive_c, Z:\ (the Mac's root) anywhere else.
        private static string WindowsPath(string macPath, string driveC)
        {
            return macPath.StartsWith(driveC + "/", StringComparison.Ordinal)
                ? @"C:\" + macPath[(driveC.Length + 1)..].Replace('/', '\\')
                : "Z:" + macPath.Replace('/', '\\');
        }

        private static List<string> ChangedSince(string driveC, string marker)
        {
            var (code, output) = Capture("/usr/bin/find", new[] { driveC, "-path", Path.Combine(driveC, "windows"), "-prune",
                "-o", "-type", "f", "-cnewer", marker, "-print" }, TimeSpan.FromMinutes(10));
            return code == 0 ? output.Split('\n', StringSplitOptions.RemoveEmptyEntries).ToList() : new List<string>();
        }

        // The deepest folder holding every one of these files, below drive_c's top folders; null for none.
        private static string CommonFolder(IEnumerable<string> files, string driveC)
        {
            string common = null;
            foreach (string f in files)
            {
                string d = Path.GetDirectoryName(f);
                if (common == null)
                    common = d;
                else
                    while (!(d + "/").StartsWith(common + "/", StringComparison.OrdinalIgnoreCase))
                        common = Path.GetDirectoryName(common);
            }
            if (common == null)
                return null;
            string rel = Path.GetRelativePath(driveC, common);
            return rel == "." || !rel.Contains('/') ? null : common;
        }

        // ---- Unpacking ----

        // Unpacks the file into a new folder in the bottle (on the same disk, so moving out of it is quick); null,
        // said why, when the tool failed.
        private static string Unpack(Kind kind, string file, string driveC)
        {
            string work = Path.Combine(driveC, ".sommelier-unpack-" + Guid.NewGuid().ToString("N")[..8]);
            Directory.CreateDirectory(work);
            var (code, output) = kind == Kind.Inno
                ? Capture(Tool("innoextract"), new[] { "--silent", "--output-dir", work, "--", file }, Limit)
                : Capture(Tool("7zz"), new[] { "x", "-y", "-bd", "-o" + work, "--", file }, Limit);
            if (code == 0)
                return work;
            DeleteQuietly(work);
            string last = output.Split('\n').Select(l => l.Trim()).LastOrDefault(l => l.Length > 0) ?? $"exit code {code}";
            Console.Error.WriteLine($"sommelier: could not unpack {Path.GetFileName(file)}: {last}");
            return null;
        }

        // 7-Zip unpacks an NSIS installer's files for $INSTDIR into the top folder, or into one called $INSTDIR, and
        // its own plugins into $PLUGINSDIR.
        private static string NsisRoot(string work)
        {
            string instdir = Path.Combine(work, "$INSTDIR");
            if (Directory.Exists(instdir))
                return instdir;
            foreach (string d in Directory.GetDirectories(work).Where(d => Path.GetFileName(d).StartsWith('$')))
                DeleteQuietly(d);
            foreach (string f in Directory.GetFiles(work, "[NSIS]*"))
                File.Delete(f);
            return work;
        }

        // An archive whose files all sit in one folder: that folder.
        private static string SingleFolder(string work)
        {
            string root = work;
            while (Directory.GetFiles(root).Length == 0 && Directory.GetDirectories(root) is { Length: 1 } only)
                root = only[0];
            return root;
        }

        // A folder of that name that does not exist yet: "Name", else "Name 2", "Name 3"...
        private static string FreeFolder(string dir)
        {
            string candidate = dir;
            for (int n = 2; Directory.Exists(candidate) || File.Exists(candidate); n++)
                candidate = $"{dir} {n}";
            return candidate;
        }

        // Moves everything in source into dest, replacing files already there.
        private static void MoveInto(string source, string dest)
        {
            Directory.CreateDirectory(dest);
            foreach (string f in Directory.GetFiles(source))
                File.Move(f, Path.Combine(dest, Path.GetFileName(f)), overwrite: true);
            foreach (string d in Directory.GetDirectories(source))
            {
                string target = Path.Combine(dest, Path.GetFileName(d));
                if (Directory.Exists(target))
                    MoveInto(d, target);
                else
                    Directory.Move(d, target);
            }
        }

        private static void DeleteQuietly(string dir)
        {
            try
            {
                if (Directory.Exists(dir))
                    Directory.Delete(dir, recursive: true);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
            {
            }
        }

        // ---- The game's program ----

        private static IEnumerable<string> Programs(string dir) =>
            Directory.EnumerateFiles(dir, "*", new EnumerationOptions { RecurseSubdirectories = true, IgnoreInaccessible = true })
                .Where(f => f.EndsWith(".exe", StringComparison.OrdinalIgnoreCase));

        // The program the new shortcuts point at, when they point at one; else, of those (or of every program in the
        // folder that is not an uninstaller, a setup or a runtime's installer), the one named like the game or its
        // folder, or the one nearest the top. Null when that leaves more than one.
        private static string ChooseProgram(string dir, List<string> shortcuts, string driveC, string name, out List<string> all)
        {
            all = Programs(dir).OrderBy(p => p, StringComparer.OrdinalIgnoreCase).ToList();
            var games = all.Where(p => !NotTheGame.IsMatch(Path.GetFileName(p))).ToList();
            var links = shortcuts
                .Select(s => (name: Path.GetFileNameWithoutExtension(s), target: LinkTarget(s, driveC)))
                .Select(l => (l.name, target: games.FirstOrDefault(g => g.Equals(l.target, StringComparison.OrdinalIgnoreCase))))
                .Where(l => l.target != null).ToList();
            var pointed = links.Select(l => l.target).Distinct(StringComparer.OrdinalIgnoreCase).ToList();
            var pool = pointed.Count > 0 ? pointed : games;
            if (pool.Count <= 1)
                return pool.FirstOrDefault();

            var keys = new[] { Letters(name), Letters(Path.GetFileName(dir)) }.Where(k => k.Length >= 3).Distinct().ToList();
            List<string> NamesOf(string p) => links.Where(l => l.target.Equals(p, StringComparison.OrdinalIgnoreCase))
                .Select(l => Letters(l.name)).Append(Letters(Path.GetFileNameWithoutExtension(p))).Where(n => n.Length >= 3).ToList();
            var exact = pool.Where(p => NamesOf(p).Any(n => keys.Contains(n))).ToList();
            if (exact.Count == 1)
                return exact[0];
            var partial = pool.Where(p => NamesOf(p).Any(n => keys.Any(k => n.Contains(k) || k.Contains(n)))).ToList();
            if (partial.Count == 1)
                return partial[0];
            int top = pool.Min(Depth);
            var nearest = pool.Where(p => Depth(p) == top).ToList();
            return nearest.Count == 1 ? nearest[0] : null;
        }

        private static string Letters(string s) => new string(s.Where(char.IsLetterOrDigit).Select(char.ToLowerInvariant).ToArray());

        private static int Depth(string path) => path.Count(c => c == '/');

        // A Windows shortcut's target, as a path in the bottle: the local path in its LinkInfo (MS-SHLLINK 2.3).
        internal static string LinkTarget(string lnk, string driveC)
        {
            try
            {
                byte[] b = File.ReadAllBytes(lnk);
                if (b.Length < 0x4C || BitConverter.ToUInt32(b, 0) != 0x4C)
                    return null;
                uint flags = BitConverter.ToUInt32(b, 0x14);
                int pos = 0x4C;
                if ((flags & 1) != 0)
                    pos += 2 + BitConverter.ToUInt16(b, pos);
                if ((flags & 2) == 0 || pos + 0x1C > b.Length)
                    return null;
                int info = pos;
                uint headerSize = BitConverter.ToUInt32(b, info + 4);
                uint infoFlags = BitConverter.ToUInt32(b, info + 8);
                if ((infoFlags & 1) == 0)
                    return null;
                string path = headerSize >= 0x24 && BitConverter.ToUInt32(b, info + 28) is var u and > 0
                    ? Utf16Z(b, info + (int)u)
                    : AnsiZ(b, info + (int)BitConverter.ToUInt32(b, info + 16));
                path += AnsiZ(b, info + (int)BitConverter.ToUInt32(b, info + 24));
                if (!Regex.IsMatch(path, @"^[Cc]:\\"))
                    return null;
                return Path.Combine(driveC, path[3..].Replace('\\', '/'));
            }
            catch (Exception ex) when (ex is IOException || ex is ArgumentException || ex is IndexOutOfRangeException
                || ex is UnauthorizedAccessException)
            {
                return null;
            }
        }

        private static string AnsiZ(byte[] b, int at)
        {
            int end = Array.IndexOf(b, (byte)0, at);
            return Encoding.Latin1.GetString(b, at, (end < 0 ? b.Length : end) - at);
        }

        private static string Utf16Z(byte[] b, int at)
        {
            int end = at;
            while (end + 1 < b.Length && (b[end] != 0 || b[end + 1] != 0))
                end += 2;
            return Encoding.Unicode.GetString(b, at, end - at);
        }

        // ---- Tools ----

        // innoextract and 7zz ship in the payload's tools folder (build-payload.sh); a build run from the source
        // tree uses Homebrew's.
        private static string Tool(string name)
        {
            foreach (string dir in new[] { Path.Combine(AppContext.BaseDirectory, "..", "tools"), "/opt/homebrew/bin", "/usr/local/bin" })
            {
                string path = Path.GetFullPath(Path.Combine(dir, name));
                if (File.Exists(path))
                    return path;
            }
            return null;
        }

        private static (int, string) Capture(string program, IEnumerable<string> args, TimeSpan timeout)
        {
            var psi = new ProcessStartInfo(program) { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true };
            foreach (string a in args)
                psi.ArgumentList.Add(a);
            using var p = Process.Start(psi);
            var err = p.StandardError.ReadToEndAsync();
            var output = p.StandardOutput.ReadToEndAsync();
            if (!p.WaitForExit((int)timeout.TotalMilliseconds))
            {
                try { p.Kill(entireProcessTree: true); } catch (InvalidOperationException) { }
                return (-1, "timed out");
            }
            p.WaitForExit();
            return (p.ExitCode, output.Result + err.Result);
        }
    }

    // The Mac's on-screen windows, for telling when an installer shows one (CGWindowListCopyWindowInfo). Owner and
    // size need no permission; titles would.
    internal static class ScreenWindows
    {
        private const string CG = "/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics";
        private const string CF = "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation";
        private const uint OnScreenOnly = 1, ExcludeDesktop = 16;
        private const long DoubleType = 13;

        [DllImport(CG)] private static extern IntPtr CGWindowListCopyWindowInfo(uint option, uint relativeToWindow);
        [DllImport(CF)] private static extern long CFArrayGetCount(IntPtr array);
        [DllImport(CF)] private static extern IntPtr CFArrayGetValueAtIndex(IntPtr array, long index);
        [DllImport(CF)] private static extern IntPtr CFDictionaryGetValue(IntPtr dict, IntPtr key);
        [DllImport(CF)] [return: MarshalAs(UnmanagedType.I1)] private static extern bool CFNumberGetValue(IntPtr number, long type, out double value);
        [DllImport(CF)] private static extern IntPtr CFStringCreateWithCString(IntPtr alloc, [MarshalAs(UnmanagedType.LPUTF8Str)] string s, uint encoding);
        [DllImport(CF)] private static extern void CFRelease(IntPtr obj);

        // Which of these processes have a normal window on screen bigger than a speck (Inno Setup keeps a 1x1 one).
        public static List<int> Owners(IEnumerable<int> pids)
        {
            var wanted = pids.ToHashSet();
            var found = new List<int>();
            if (wanted.Count == 0)
                return found;
            IntPtr list = CGWindowListCopyWindowInfo(OnScreenOnly | ExcludeDesktop, 0);
            if (list == IntPtr.Zero)
                return found;
            IntPtr kPid = Key("kCGWindowOwnerPID"), kLayer = Key("kCGWindowLayer"), kBounds = Key("kCGWindowBounds"),
                kWidth = Key("Width"), kHeight = Key("Height");
            try
            {
                for (long i = 0, n = CFArrayGetCount(list); i < n; i++)
                {
                    IntPtr w = CFArrayGetValueAtIndex(list, i);
                    int pid = (int)Number(w, kPid);
                    if (!wanted.Contains(pid) || Number(w, kLayer) != 0)
                        continue;
                    IntPtr bounds = CFDictionaryGetValue(w, kBounds);
                    if (bounds == IntPtr.Zero || Number(bounds, kWidth) < 50 || Number(bounds, kHeight) < 50)
                        continue;
                    if (!found.Contains(pid))
                        found.Add(pid);
                }
            }
            finally
            {
                foreach (IntPtr k in new[] { kPid, kLayer, kBounds, kWidth, kHeight })
                    CFRelease(k);
                CFRelease(list);
            }
            return found;
        }

        private static IntPtr Key(string s) => CFStringCreateWithCString(IntPtr.Zero, s, 0x08000100);

        private static double Number(IntPtr dict, IntPtr key)
        {
            IntPtr n = CFDictionaryGetValue(dict, key);
            return n != IntPtr.Zero && CFNumberGetValue(n, DoubleType, out double v) ? v : -1;
        }
    }
}
