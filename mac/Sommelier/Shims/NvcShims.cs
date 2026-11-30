// The speech code under Speech/ is copied from Non-Visual Calculus, where it runs inside BepInEx. These two
// stand-ins give it the logger and the backend interface it was written against, so the copied files stay
// unchanged and can be refreshed from that repo.
using System;

namespace BepInEx.Logging
{
    public sealed class ManualLogSource
    {
        public void LogInfo(object message) => Sommelier.Log.Write("info", message);
        public void LogWarning(object message)
        {
            string text = message?.ToString() ?? "";
            // MacSpeechBackend's only sign that a screen reader stopped taking speech; Program chooses again.
            if (text.StartsWith("Prism: output returned", StringComparison.Ordinal)
                || text.StartsWith("Prism: speak failed", StringComparison.Ordinal))
                Sommelier.Log.OutputFailed = true;
            Sommelier.Log.Write("warn", text);
        }
        public void LogError(object message) => Sommelier.Log.Write("error", message);
    }
}

namespace NonVisualCalculus.Core.Speech
{
    public interface ISpeechBackend
    {
        bool IsAvailable { get; }
        void Speak(string text, bool interrupt);
        void Stop();
    }
}

namespace Sommelier
{
    // One line per message on stderr, which sommelier-run sends to ~/Library/Logs/Sommelier.log. Spoken
    // text is logged only with --verbose (the speech backend's own warnings can quote a line). Control characters
    // become spaces, so a game's text cannot forge log lines or send escape sequences to a terminal.
    public static class Log
    {
        private static readonly object Gate = new object();

        /// <summary>Set when the backend reported that a line was not spoken; cleared by the speech thread.</summary>
        public static volatile bool OutputFailed;

        public static void Write(string level, object message)
        {
            var text = new System.Text.StringBuilder(message?.ToString() ?? "");
            for (int i = 0; i < text.Length; i++)
                if (char.IsControl(text[i]))
                    text[i] = ' ';
            lock (Gate)
                Console.Error.WriteLine($"{DateTime.Now:yyyy-MM-dd HH:mm:ss.fff} {level} {text}");
        }
    }
}
