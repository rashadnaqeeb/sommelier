// A Steam game's launch options, with sommelier-run put in or taken out (`sommelier setup`; CLAUDE.md, sommelier setup).
//
// Steam hands the options to a shell, with %command% standing for the game's own command; options with no
// %command% are arguments added after it. sommelier-run goes in front of the game's command and after any leading
// NAME=value settings, so another wrapper already there (Grim Dawn's sh -c) still runs, under it. Every edit is
// made in the text, so whatever the options held besides stays as written, spaces included.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;

namespace Sommelier
{
    internal static class LaunchOptions
    {
        private const string Command = "%command%";

        private struct Word
        {
            public string Value;   // with the shell's quoting taken out
            public int Start, End;
        }

        // Words as a shell splits them. Expansions are left as they are.
        private static List<Word> Split(string s)
        {
            var words = new List<Word>();
            int i = 0;
            while (i < s.Length)
            {
                if (char.IsWhiteSpace(s[i]))
                {
                    i++;
                    continue;
                }
                int start = i;
                var sb = new StringBuilder();
                while (i < s.Length && !char.IsWhiteSpace(s[i]))
                {
                    char c = s[i];
                    if (c == '\'')
                    {
                        int close = s.IndexOf('\'', i + 1);
                        if (close < 0)
                            close = s.Length;
                        sb.Append(s, i + 1, close - i - 1);
                        i = Math.Min(s.Length, close + 1);
                    }
                    else if (c == '"')
                    {
                        i++;
                        while (i < s.Length && s[i] != '"')
                        {
                            if (s[i] == '\\' && i + 1 < s.Length && "\"\\$`".IndexOf(s[i + 1]) >= 0)
                                i++;
                            sb.Append(s[i++]);
                        }
                        i = Math.Min(s.Length, i + 1);
                    }
                    else if (c == '\\' && i + 1 < s.Length)
                    {
                        sb.Append(s[i + 1]);
                        i += 2;
                    }
                    else
                    {
                        sb.Append(c);
                        i++;
                    }
                }
                words.Add(new Word { Value = sb.ToString(), Start = start, End = i });
            }
            return words;
        }

        private static readonly Regex Assignment = new Regex(@"^[A-Za-z_][A-Za-z0-9_]*=");

        private static bool IsRun(Word w) => w.Value == "sommelier-run" || w.Value.EndsWith("/sommelier-run", StringComparison.Ordinal);

        // For a shell, in double quotes when it needs any.
        public static string ShellQuote(string s) =>
            s.Length > 0 && s.All(c => char.IsLetterOrDigit(c) || "/._-+,:=@%".IndexOf(c) >= 0)
                ? s
                : "\"" + Regex.Replace(s, "([\"\\\\$`])", "\\$1") + "\"";

        // The options with sommelier-run in them, loading the game's own copy of the DLLs named. Options that already
        // run it keep it where it is; its --dll list gains any DLL missing from it and loses none.
        public static string Add(string current, string run, IReadOnlyCollection<string> dlls)
        {
            current ??= "";
            var words = Split(current);
            int at = words.FindIndex(IsRun);
            if (at >= 0)
            {
                int spanStart = words[at].End, spanEnd = words[at].End;
                var list = new List<string>();
                if (at + 2 < words.Count && words[at + 1].Value == "--dll")
                {
                    list.AddRange(words[at + 2].Value.Split(',', StringSplitOptions.RemoveEmptyEntries));
                    spanEnd = words[at + 2].End;
                }
                var missing = dlls.Where(d => !list.Contains(d, StringComparer.OrdinalIgnoreCase)).ToList();
                if (missing.Count == 0)
                    return current;
                list.AddRange(missing);
                return current.Substring(0, spanStart) + " --dll " + string.Join(",", list) + current.Substring(spanEnd);
            }
            string runPart = ShellQuote(run) + (dlls.Count > 0 ? " --dll " + string.Join(",", dlls) : "");
            if (!words.Any(w => w.Value.Contains(Command, StringComparison.Ordinal)))
            {
                string args = current.Trim();
                return runPart + " " + Command + (args.Length > 0 ? " " + args : "");
            }
            int k = 0;
            while (k < words.Count && Assignment.IsMatch(current.Substring(words[k].Start, words[k].End - words[k].Start)))
                k++;
            int insertAt = k < words.Count ? words[k].Start : current.Length;
            return current.Substring(0, insertAt) + runPart + " " + current.Substring(insertAt);
        }

        // The options with sommelier-run, its own options and the SOMMELIER_ settings taken out. Options that are then
        // only the game's command and arguments go back to the plain arguments Steam adds after it, as they were before
        // Add, and nothing at all when there are none.
        public static string Remove(string current)
        {
            current ??= "";
            var words = Split(current);
            int at = words.FindIndex(IsRun);
            if (at < 0)
                return current;
            var cuts = new List<(int Start, int End)>();
            int j = at + 1;
            while (j < words.Count)
            {
                if (words[j].Value == "--dll" && j + 1 < words.Count)
                    j += 2;
                else if (words[j].Value == "--")
                {
                    j++;
                    break;
                }
                else
                    break;
            }
            cuts.Add((words[at].Start, j < words.Count ? words[j].Start : current.Length));
            for (int k = 0; k < at; k++)
            {
                string raw = current.Substring(words[k].Start, words[k].End - words[k].Start);
                if (!Assignment.IsMatch(raw))
                    break;
                if (raw.StartsWith("SOMMELIER_", StringComparison.Ordinal))
                    cuts.Add((words[k].Start, words[k + 1].Start));
            }
            var sb = new StringBuilder(current);
            foreach (var (start, end) in cuts.OrderByDescending(c => c.Start))
                sb.Remove(start, end - start);
            string result = sb.ToString();
            var rest = Split(result);
            if (rest.Count > 0 && rest[0].Value == Command && !rest.Skip(1).Any(w => w.Value.Contains(Command, StringComparison.Ordinal)))
                return result.Substring(rest[0].End).Trim();
            return result;
        }

        public static bool HasRun(string current) => Split(current ?? "").Any(IsRun);
    }
}
