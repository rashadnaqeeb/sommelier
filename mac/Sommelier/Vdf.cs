// Steam's text KeyValues files (libraryfolders.vdf, appmanifest_<id>.acf, localconfig.vdf, loginusers.vdf), read
// into a tree that remembers where each token is, so `sommelier setup` can change one value in localconfig.vdf
// and leave every other byte as Steam wrote it.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;

namespace Sommelier
{
    internal sealed class VdfNode
    {
        public string Key;
        public string Value;                  // a string value; null for a block
        public int ValueStart, ValueEnd;      // the value token, quotes included
        public int BlockOpen = -1, BlockClose = -1;   // the braces of a block
        public readonly List<VdfNode> Children = new List<VdfNode>();

        public VdfNode Child(string key) =>
            Children.FirstOrDefault(c => string.Equals(c.Key, key, StringComparison.OrdinalIgnoreCase));

        public VdfNode Path(params string[] keys)
        {
            VdfNode node = this;
            foreach (string k in keys)
            {
                node = node?.Child(k);
                if (node == null)
                    return null;
            }
            return node;
        }

        public string this[string key] => Child(key)?.Value;
    }

    internal static class Vdf
    {
        private struct Token
        {
            public char Kind;   // 's' a string, '{' or '}'
            public string Text;
            public int Start, End;
        }

        // The root's children are the file's top-level keys. Throws FormatException on a file it cannot read.
        public static VdfNode Parse(string text)
        {
            var tokens = Tokenize(text);
            int i = 0;
            var root = new VdfNode { Key = "", BlockOpen = -1, BlockClose = text.Length };
            ParseBlock(tokens, ref i, root, topLevel: true);
            return root;
        }

        private static void ParseBlock(List<Token> tokens, ref int i, VdfNode block, bool topLevel)
        {
            while (i < tokens.Count)
            {
                Token t = tokens[i];
                if (t.Kind == '}')
                {
                    if (topLevel)
                        throw new FormatException("unbalanced }");
                    block.BlockClose = t.Start;
                    i++;
                    return;
                }
                if (t.Kind != 's' || i + 1 >= tokens.Count)
                    throw new FormatException("expected a key");
                var node = new VdfNode { Key = t.Text };
                Token v = tokens[i + 1];
                i += 2;
                if (v.Kind == '{')
                {
                    node.BlockOpen = v.Start;
                    ParseBlock(tokens, ref i, node, topLevel: false);
                    if (node.BlockClose < 0)
                        throw new FormatException("unclosed {");
                }
                else if (v.Kind == 's')
                {
                    node.Value = v.Text;
                    node.ValueStart = v.Start;
                    node.ValueEnd = v.End;
                }
                else
                    throw new FormatException("unexpected }");
                block.Children.Add(node);
            }
            if (!topLevel)
                throw new FormatException("unclosed {");
        }

        private static List<Token> Tokenize(string s)
        {
            var list = new List<Token>();
            int i = 0;
            while (i < s.Length)
            {
                char c = s[i];
                if (char.IsWhiteSpace(c))
                {
                    i++;
                    continue;
                }
                if (c == '/' && i + 1 < s.Length && s[i + 1] == '/')
                {
                    while (i < s.Length && s[i] != '\n')
                        i++;
                    continue;
                }
                if (c == '{' || c == '}')
                {
                    list.Add(new Token { Kind = c, Start = i, End = i + 1 });
                    i++;
                    continue;
                }
                int start = i;
                var sb = new StringBuilder();
                if (c == '"')
                {
                    i++;
                    while (i < s.Length && s[i] != '"')
                    {
                        if (s[i] == '\\' && i + 1 < s.Length)
                        {
                            char e = s[i + 1];
                            sb.Append(e switch { 'n' => '\n', 't' => '\t', _ => e });
                            i += 2;
                            continue;
                        }
                        sb.Append(s[i++]);
                    }
                    if (i >= s.Length)
                        throw new FormatException("unclosed string");
                    i++;
                }
                else
                {
                    while (i < s.Length && !char.IsWhiteSpace(s[i]) && s[i] != '"' && s[i] != '{' && s[i] != '}')
                        sb.Append(s[i++]);
                }
                list.Add(new Token { Kind = 's', Text = sb.ToString(), Start = start, End = i });
            }
            return list;
        }

        // A value as Steam writes it: in quotes, with backslashes and quotes escaped.
        public static string Quote(string value)
        {
            var sb = new StringBuilder("\"");
            foreach (char c in value)
            {
                if (c == '\\' || c == '"')
                    sb.Append('\\');
                sb.Append(c);
            }
            return sb.Append('"').ToString();
        }

        // The indentation of the line that holds position pos.
        public static string IndentAt(string text, int pos)
        {
            int lineStart = text.LastIndexOf('\n', Math.Max(0, pos - 1)) + 1;
            int end = lineStart;
            while (end < text.Length && (text[end] == '\t' || text[end] == ' '))
                end++;
            return text.Substring(lineStart, end - lineStart);
        }
    }
}
