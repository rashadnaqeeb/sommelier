// Which Mac voice, and how fast, speaks for each Windows voice: voices.txt where it says, the Spoken Content
// settings where it does not. Rendered speech (Renderer) asks here for every render, and the system voice, when no
// screen reader is running, speaks with the Sommelier voice's choice. `sommelier voices` lists both sides.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using NonVisualCalculus.Speech;
using NonVisualCalculus.Speech.Mac;

namespace Sommelier
{
    // One voices.txt line: the Mac voice (null when the line sets only a rate) and the rate on AVSpeech's 0 to 1
    // scale (null when it sets none).
    internal sealed class VoiceEntry
    {
        public string Voice;
        public float? Rate01;
    }

    // ~/Library/Application Support/Sommelier/voices.txt: one "Windows name = Mac voice, rate N" line per Windows
    // voice ("Microsoft Zira = Samantha, rate 60"). Either half may be left out ("Microsoft Zira = Samantha",
    // "Sommelier = rate 60"); the rate runs from 0 to 100, 50 being normal speed, the scale Spoken Content keeps.
    // "Sommelier" is the default voice. # starts a comment; Windows names match whole, in any case. Read again
    // whenever the file changes, so an edit takes effect on the next line.
    internal static class VoiceMap
    {
        public const string DefaultName = "Sommelier";

        public static readonly string FilePath = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),
            "Library", "Application Support", "Sommelier", "voices.txt");

        private static readonly Regex RatePart = new Regex(@"^(?:(?<voice>.*?)[\s,]+)?rate\s+(?<n>[0-9]+(?:\.[0-9]+)?)\s*%?$",
            RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);

        private static Dictionary<string, VoiceEntry> s_map = new Dictionary<string, VoiceEntry>(StringComparer.OrdinalIgnoreCase);
        private static DateTime s_stamp = DateTime.MinValue;
        private static int s_version;

        /// <summary>The line for a Windows voice name, or null when voices.txt has none.</summary>
        public static VoiceEntry Lookup(string windowsName)
        {
            Refresh();
            return s_map.TryGetValue(windowsName.Trim(), out VoiceEntry e) ? e : null;
        }

        /// <summary>The Windows names voices.txt has lines for, in no order.</summary>
        public static IEnumerable<string> Names
        {
            get
            {
                Refresh();
                return s_map.Keys.ToList();
            }
        }

        /// <summary>Changes whenever voices.txt is read again.</summary>
        public static int Version
        {
            get
            {
                Refresh();
                return s_version;
            }
        }

        /// <summary>The right-hand side of a line, or null with the reason when it cannot be read.</summary>
        internal static VoiceEntry Parse(string text, out string problem)
        {
            problem = null;
            text = text.Trim();
            Match m = RatePart.Match(text);
            if (!m.Success)
                return text.Length > 0 ? new VoiceEntry { Voice = text } : Fail("no voice or rate", out problem);
            string voice = m.Groups["voice"].Success ? m.Groups["voice"].Value.Trim() : "";
            double n = double.Parse(m.Groups["n"].Value, CultureInfo.InvariantCulture);
            if (n > 100)
                return Fail("the rate is over 100", out problem);
            return new VoiceEntry { Voice = voice.Length > 0 ? voice : null, Rate01 = (float)(n / 100) };
        }

        private static VoiceEntry Fail(string why, out string problem)
        {
            problem = why;
            return null;
        }

        private static void Refresh()
        {
            DateTime stamp;
            try
            {
                stamp = File.Exists(FilePath) ? File.GetLastWriteTimeUtc(FilePath) : DateTime.MinValue;
            }
            catch (Exception)
            {
                return;
            }
            if (stamp == s_stamp)
                return;
            s_stamp = stamp;
            s_version++;
            var map = new Dictionary<string, VoiceEntry>(StringComparer.OrdinalIgnoreCase);
            if (stamp != DateTime.MinValue)
            {
                try
                {
                    int number = 0;
                    foreach (string raw in File.ReadAllLines(FilePath))
                    {
                        number++;
                        int hash = raw.IndexOf('#');
                        string line = (hash >= 0 ? raw.Substring(0, hash) : raw).Trim();
                        if (line.Length == 0)
                            continue;
                        int eq = line.IndexOf('=');
                        string windows = eq > 0 ? line.Substring(0, eq).Trim() : "";
                        string problem = windows.Length == 0 ? "it is not \"Windows name = Mac voice, rate N\"" : null;
                        VoiceEntry entry = problem == null ? Parse(line.Substring(eq + 1), out problem) : null;
                        if (entry == null)
                        {
                            Log.Write("warn", $"voices.txt line {number} is ignored: {problem}");
                            continue;
                        }
                        map[windows] = entry;
                    }
                }
                catch (Exception ex)
                {
                    Log.Write("warn", "could not read voices.txt: " + ex.Message);
                }
            }
            s_map = map;
        }
    }

    // The Mac voice and rate a Windows voice speaks with, and where the rate came from.
    internal readonly struct VoiceChoice
    {
        public readonly string Identifier;   // an AVSpeech voice identifier; null for AVSpeech's own default
        public readonly float Rate01;
        public readonly string RateFrom;

        public VoiceChoice(string identifier, float rate01, string rateFrom)
        {
            Identifier = identifier;
            Rate01 = rate01;
            RateFrom = rateFrom;
        }
    }

    internal static class Voices
    {
        private static List<VoiceInfo> s_installed;   // read once, on first use
        private static readonly HashSet<string> Warned = new HashSet<string>();
        private static MacSystemVoice s_appliedTo;
        private static int s_appliedVersion;

        public static List<VoiceInfo> Installed => s_installed ??= MacSystemVoice.InstalledVoices();

        /// <summary>The Sommelier voice: voices.txt's "Sommelier" line, else the Spoken Content voice and rate.
        /// A Mac voice with no rate of its own gets the Spoken Content rate.</summary>
        public static VoiceChoice Default(bool quiet = false)
        {
            VoiceEntry e = VoiceMap.Lookup(VoiceMap.DefaultName);
            string system = MacSpokenContent.DefaultVoiceIdentifier();
            string id = null;
            if (e?.Voice != null)
            {
                id = Find(e.Voice);
                if (id == null && !quiet)
                    WarnOnce($"voices.txt gives Sommelier the voice \"{e.Voice}\", which is not installed; using the Spoken Content voice");
            }
            id ??= system;
            if (e?.Rate01 != null)
                return new VoiceChoice(id, e.Rate01.Value, "voices.txt");
            float rate = Stored(id);
            if (rate < 0 && id != system)
                rate = Stored(system);
            return rate >= 0 ? new VoiceChoice(id, rate, "Spoken Content") : new VoiceChoice(id, 0.5f, "normal speed");
        }

        /// <summary>The voice a client named (empty or "Sommelier" for the default): the Mac voice voices.txt maps
        /// it to, or the name itself, matched to an installed voice by identifier or by name (any case); the
        /// Sommelier voice when that is not installed. The rate is voices.txt's, else the Mac voice's own Spoken
        /// Content rate, else the Sommelier voice's.</summary>
        public static VoiceChoice For(string name, bool quiet = false)
        {
            name = (name ?? "").Trim();
            if (name.Length == 0 || string.Equals(name, VoiceMap.DefaultName, StringComparison.OrdinalIgnoreCase))
                return Default(quiet);
            VoiceEntry e = VoiceMap.Lookup(name);
            string want = e?.Voice ?? name;
            string id = Find(want);
            if (id == null && !quiet && (e == null || e.Voice != null))
                WarnOnce(e != null
                    ? $"voices.txt gives \"{name}\" the voice \"{want}\", which is not installed; using the Sommelier voice"
                    : $"no voice named \"{name}\" is installed or in voices.txt; using the Sommelier voice");
            if (e?.Rate01 != null)
                return new VoiceChoice(id ?? Default(quiet).Identifier, e.Rate01.Value, "voices.txt");
            float stored = id == null ? -1f : Stored(id);
            if (stored >= 0)
                return new VoiceChoice(id, stored, "Spoken Content");
            VoiceChoice d = Default(quiet);
            return new VoiceChoice(id ?? d.Identifier, d.Rate01, "the Sommelier voice");
        }

        /// <summary>Before the system voice speaks: give it the Sommelier voice's choice, again whenever voices.txt
        /// changes or the system voice is started anew.</summary>
        public static void ApplyTo(MacSpeechBackend backend)
        {
            MacSystemVoice voice = backend.SystemVoice;
            if (voice == null)
                return;
            int version = VoiceMap.Version;
            if (ReferenceEquals(voice, s_appliedTo) && version == s_appliedVersion)
                return;
            s_appliedTo = voice;
            s_appliedVersion = version;
            VoiceChoice c = Default();
            if (c.Identifier == voice.VoiceIdentifier && Math.Abs(c.Rate01 - voice.Rate01) < 0.001f)
                return;
            voice.UseVoice(c.Identifier, c.Rate01);
            Log.Write("info", $"the system voice speaks as {NameOf(c.Identifier)} at rate {Percent(c.Rate01)} ({c.RateFrom})");
        }

        // An installed voice by identifier, by name and language as `sommelier voices` lists it ("Eddy (en-GB)"),
        // or by name alone, which picks the one in the Spoken Content voice's language when several share it.
        private static string Find(string want)
        {
            foreach (VoiceInfo v in Installed)
                if (v.Identifier == want || string.Equals(Listed(v), want, StringComparison.OrdinalIgnoreCase))
                    return v.Identifier;
            var named = Installed.Where(v => string.Equals(v.Name, want, StringComparison.OrdinalIgnoreCase)).ToList();
            if (named.Count > 1)
            {
                string system = MacSpokenContent.DefaultVoiceIdentifier();
                string language = Installed.FirstOrDefault(v => v.Identifier == system)?.Language;
                VoiceInfo same = named.FirstOrDefault(v => v.Language == language);
                if (same != null)
                    return same.Identifier;
            }
            return named.FirstOrDefault()?.Identifier;
        }

        private static string Listed(VoiceInfo v) => $"{v.Name} ({v.Language ?? "no language"})";

        private static float Stored(string id) => id == null ? -1f : MacSpokenContent.DefaultVoiceRate(id, quiet: true);

        private static void WarnOnce(string message)
        {
            if (Warned.Add(message))
                Log.Write("warn", message);
        }

        public static string NameOf(string id)
        {
            VoiceInfo v = id == null ? null : Installed.FirstOrDefault(i => i.Identifier == id);
            return id == null ? "the system's default voice" : v != null ? Listed(v) : id;
        }

        public static string Percent(float rate01) => (rate01 * 100).ToString("0.#", CultureInfo.InvariantCulture);

        // ---- sommelier voices ----

        // The Windows voices `sommelier bottle` registers (win/sapi/main.c), the default first.
        private static readonly string[] WindowsVoices = { VoiceMap.DefaultName, "Microsoft David", "Microsoft Zira", "Microsoft Mark" };

        public static int Run(string[] args)
        {
            bool all = false, json = false;
            string set = null, setVoice = null, rate = null;
            for (int i = 1; i < args.Length; i++)
            {
                string a = args[i];
                if (a == "--all")
                    all = true;
                else if (a == "--json")
                    json = true;
                else if (a == "--set" && i + 1 < args.Length)
                    set = args[++i];
                else if (a == "--voice" && i + 1 < args.Length)
                    setVoice = args[++i];
                else if (a == "--rate" && i + 1 < args.Length)
                    rate = args[++i];
                else
                    return VoicesUsage();
            }
            try
            {
                if (set != null)
                    return Set(set, setVoice, rate);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
            {
                Console.Error.WriteLine("sommelier: voices.txt could not be changed: " + ex.Message);
                return 1;
            }
            if (setVoice != null || rate != null)
                return VoicesUsage();
            if (json)
                return Json();
            string system = MacSpokenContent.DefaultVoiceIdentifier();
            string tilde = VoiceMap.FilePath.Replace(
                Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "~", StringComparison.Ordinal);
            Console.WriteLine($"Windows voices, as {tilde} and Spoken Content set them:");
            var names = WindowsVoices.Concat(VoiceMap.Names.Where(n =>
                !WindowsVoices.Contains(n, StringComparer.OrdinalIgnoreCase)).OrderBy(n => n, StringComparer.OrdinalIgnoreCase));
            foreach (string name in names)
            {
                VoiceChoice c = For(name, quiet: true);
                VoiceEntry e = VoiceMap.Lookup(name);
                string voice = NameOf(c.Identifier);
                if (c.Identifier == system && (e?.Voice == null || Find(e.Voice) == null))
                    voice += " (the Spoken Content voice)";
                if (e?.Voice != null && Find(e.Voice) == null)
                    voice += $", because \"{e.Voice}\" is not installed";
                Console.WriteLine($"- {name}: {voice}, rate {Percent(c.Rate01)}, from {c.RateFrom}");
            }
            string language = VoiceSelection.PrimaryLanguage(Installed.FirstOrDefault(v => v.Identifier == system)?.Language);
            var macVoices = Installed
                .Where(v => all || language.Length == 0 || VoiceSelection.PrimaryLanguage(v.Language) == language)
                .OrderBy(v => v.Name, StringComparer.OrdinalIgnoreCase).ThenBy(v => v.Language, StringComparer.Ordinal)
                .ToList();
            Console.WriteLine();
            Console.WriteLine(all || language.Length == 0
                ? $"Mac voices ({macVoices.Count}):"
                : $"Mac voices in your Spoken Content voice's language ({macVoices.Count}; --all lists every language):");
            foreach (VoiceInfo v in macVoices)
                Console.WriteLine("- " + Listed(v));
            Console.WriteLine();
            Console.WriteLine("To change one, edit voices.txt: a line such as \"Microsoft David = Daniel, rate 60\". Rates run");
            Console.WriteLine("from 0 to 100, 50 being normal speed; leave the rate out to follow Spoken Content. A \"Sommelier\"");
            Console.WriteLine("line changes the default voice, which also speaks when no screen reader is running.");
            return 0;
        }

        private static int VoicesUsage()
        {
            Console.Error.WriteLine("usage: sommelier voices [--all]");
            Console.Error.WriteLine("       sommelier voices --json");
            Console.Error.WriteLine("       sommelier voices --set <Windows voice> [--voice <Mac voice>] [--rate <0 to 100>]");
            Console.Error.WriteLine("       (an empty --voice or --rate takes that part out of the voice's line)");
            return 2;
        }

        // For the Sommelier app: each Windows voice as voices.txt sets it and as it speaks, and every installed voice.
        private static int Json()
        {
            string system = MacSpokenContent.DefaultVoiceIdentifier();
            var voices = new JsonArray();
            foreach (string name in WindowsVoices.Concat(VoiceMap.Names.Where(n =>
                !WindowsVoices.Contains(n, StringComparer.OrdinalIgnoreCase)).OrderBy(n => n, StringComparer.OrdinalIgnoreCase)))
            {
                VoiceChoice c = For(name, quiet: true);
                VoiceEntry e = VoiceMap.Lookup(name);
                voices.Add(new JsonObject
                {
                    ["name"] = name,
                    ["setVoice"] = e?.Voice == null ? null : Find(e.Voice) ?? e.Voice,
                    ["setVoiceInstalled"] = e?.Voice == null || Find(e.Voice) != null,
                    ["setRate"] = e?.Rate01 == null ? null : (JsonNode)Math.Round(e.Rate01.Value * 100, 1),
                    ["voiceId"] = c.Identifier,
                    ["voiceName"] = NameOf(c.Identifier),
                    ["rate"] = Math.Round(c.Rate01 * 100, 1),
                    ["rateFrom"] = c.RateFrom,
                });
            }
            var installed = new JsonArray();
            foreach (VoiceInfo v in Installed.OrderBy(v => v.Name, StringComparer.OrdinalIgnoreCase).ThenBy(v => v.Language, StringComparer.Ordinal))
                installed.Add(new JsonObject
                {
                    ["id"] = v.Identifier,
                    ["name"] = v.Name,
                    ["language"] = v.Language,
                    ["primaryLanguage"] = VoiceSelection.PrimaryLanguage(v.Language),
                    ["listed"] = Listed(v),
                });
            var result = new JsonObject
            {
                ["file"] = VoiceMap.FilePath,
                ["systemVoice"] = system,
                ["systemLanguage"] = VoiceSelection.PrimaryLanguage(Installed.FirstOrDefault(v => v.Identifier == system)?.Language),
                ["voices"] = voices,
                ["installed"] = installed,
            };
            Console.WriteLine(result.ToJsonString());
            return 0;
        }

        // Rewrites one Windows voice's line in voices.txt, keeping every other line as it is. voice and rate are null
        // to keep that part, empty to take it out; a line left with neither is removed.
        private static int Set(string name, string voice, string rate)
        {
            name = name.Trim();
            if (name.Length == 0 || name.Contains('=') || name.Contains('#'))
            {
                Console.Error.WriteLine("sommelier: a Windows voice name cannot be empty or hold = or #");
                return 2;
            }
            VoiceEntry e = VoiceMap.Lookup(name) ?? new VoiceEntry();
            string newVoice = voice == null ? e.Voice : voice.Trim().Length == 0 ? null : voice.Trim();
            float? newRate = e.Rate01;
            if (rate != null)
            {
                if (rate.Trim().Length == 0)
                    newRate = null;
                else if (double.TryParse(rate, NumberStyles.Float, CultureInfo.InvariantCulture, out double n) && n >= 0 && n <= 100)
                    newRate = (float)(n / 100);
                else
                {
                    Console.Error.WriteLine("sommelier: the rate runs from 0 to 100");
                    return 2;
                }
            }
            // A voice already in the file is kept as written, installed or not; only a new one is checked.
            if (voice != null && newVoice != null)
            {
                VoiceInfo v = Installed.FirstOrDefault(i => i.Identifier == Find(newVoice));
                if (v == null)
                {
                    Console.Error.WriteLine($"sommelier: no voice \"{newVoice}\" is installed (sommelier voices --all lists them)");
                    return 1;
                }
                newVoice = Listed(v);
                if (newVoice.Contains('#'))
                {
                    Console.Error.WriteLine("sommelier: voices.txt cannot hold a voice name with # in it; give its identifier");
                    return 1;
                }
            }
            string line = newVoice == null && newRate == null ? null
                : $"{name} = " + string.Join(", ", new[]
                {
                    newVoice,
                    newRate == null ? null : "rate " + Percent(newRate.Value),
                }.Where(p => p != null));
            var lines = File.Exists(VoiceMap.FilePath) ? File.ReadAllLines(VoiceMap.FilePath).ToList() : new List<string>();
            bool placed = false;
            for (int i = 0; i < lines.Count; i++)
            {
                int hash = lines[i].IndexOf('#');
                string body = hash >= 0 ? lines[i].Substring(0, hash) : lines[i];
                int eq = body.IndexOf('=');
                if (eq <= 0 || !string.Equals(body.Substring(0, eq).Trim(), name, StringComparison.OrdinalIgnoreCase))
                    continue;
                if (line != null && !placed)
                {
                    lines[i] = line;
                    placed = true;
                }
                else
                    lines.RemoveAt(i--);
            }
            if (line != null && !placed)
                lines.Add(line);
            Directory.CreateDirectory(Path.GetDirectoryName(VoiceMap.FilePath));
            string tmp = $"{VoiceMap.FilePath}.{Environment.ProcessId}.new";
            File.WriteAllText(tmp, string.Join("\n", lines) + "\n");
            File.Move(tmp, VoiceMap.FilePath, overwrite: true);
            Console.WriteLine(line ?? $"{name} follows the defaults (no line in voices.txt)");
            return 0;
        }
    }
}
