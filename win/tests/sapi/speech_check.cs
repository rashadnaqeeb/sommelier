// System.Speech against the registered voices: list, speak, cancel, rate, volume, render to a stream.
// Build inside a test prefix with wine-mono's compiler (see register_tone.sh). Selects the voice named on the
// command line, "Sommelier" by default ("Spike Tone" for the tone voice).
using System;
using System.Diagnostics;
using System.IO;
using System.Speech.Synthesis;
using System.Speech.AudioFormat;

class SpeechCheck
{
    static void Step(string label, Action a)
    {
        var sw = Stopwatch.StartNew();
        try { a(); Console.WriteLine("{0,-44} ok ({1} ms)", label, sw.ElapsedMilliseconds); }
        catch (Exception e) { Console.WriteLine("{0,-44} FAIL {1}: {2}", label, e.GetType().Name, e.Message); }
    }

    static void Main(string[] args)
    {
        string voice = args.Length > 0 ? args[0] : "Sommelier";
        Console.WriteLine("{0}-bit", IntPtr.Size * 8);
        var s = new SpeechSynthesizer();
        Step("GetInstalledVoices", () => {
            foreach (var v in s.GetInstalledVoices())
                Console.WriteLine("  {0} enabled={1} culture={2}", v.VoiceInfo.Name, v.Enabled, v.VoiceInfo.Culture);
        });
        Step("default voice", () => Console.WriteLine("  {0}", s.Voice.Name));
        Step("SelectVoice(" + voice + ")", () => s.SelectVoice(voice));
        Step("SetOutputToDefaultAudioDevice", () => s.SetOutputToDefaultAudioDevice());
        Step("Speak to speakers (~1 s)", () => s.Speak("system speech speakers"));
        Step("SpeakAsync + SpeakAsyncCancelAll", () => {
            var p = s.SpeakAsync("a long line for the cancel test, about four seconds of tone");
            System.Threading.Thread.Sleep(500);
            var sw = Stopwatch.StartNew();
            s.SpeakAsyncCancelAll();
            while (!p.IsCompleted && sw.ElapsedMilliseconds < 5000) System.Threading.Thread.Sleep(10);
            Console.WriteLine("  completed={0} after cancel in {1} ms", p.IsCompleted, sw.ElapsedMilliseconds);
        });
        Step("Rate=5 Volume=40 Speak", () => { s.Rate = 5; s.Volume = 40; s.Speak("rate and volume"); s.Rate = 0; s.Volume = 100; });
        Step("SetOutputToWaveStream + Speak", () => {
            var ms = new MemoryStream();
            s.SetOutputToWaveStream(ms);
            s.Speak("render one");
            Console.WriteLine("  {0} bytes", ms.Length);
        });
        Step("SetOutputToAudioStream 16k + Speak", () => {
            var ms = new MemoryStream();
            s.SetOutputToAudioStream(ms, new SpeechAudioFormatInfo(16000, AudioBitsPerSample.Sixteen, AudioChannel.Mono));
            s.Speak("render one");
            Console.WriteLine("  {0} bytes", ms.Length);
        });
        s.SetOutputToNull();
        s.Dispose();
        Console.WriteLine("end");
    }
}
