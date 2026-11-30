// Sommelier: the Mac side of speech for Windows games running under CrossOver.
//
// Windows-side forwarders (prism_orca_bridge.dll, later Tolk and NVDA client replacements) connect to
// 127.0.0.1:47800 and send frames: 1 byte type, 4 byte little-endian length, payload.
//   'A' the token from the marker file; must be the first frame, within two seconds
//   'S' speak (UTF-8 text, queued)
//   'X' stop
//   'W' also stay alive for this Mac process id (ASCII digits); sent by a second helper started while this
//       one runs, so speech lasts until both games have exited. Answered with 'K' and the same digits.
//   'V' the client's protocol version (u32); answered with 'V': this helper's version (u32) and capabilities
//       (u32, bit 0: rendering; bit 1: 'Q'). The helper sends nothing unasked, so a client that never reads stays correct.
//   'Q' (no payload) whether the 'S' and 'X' frames sent earlier on this connection are done; answered with 'Q'
//       and a u32, 0 when they are, 1 while any is queued or being said. Lets SAPI wait for a line (Speak
//       without SVSFlagsAsync, WaitUntilDone, the end-of-stream event). The system voice and a screen reader whose
//       plugin reports speaking say when they are done; for any other reader the end is estimated from the text.
//   'R' render (see Renderer.cs): u32 request id, u32 samples per second, u16 bits per sample (8 or 16), u16
//       channels (1 or 2), i32 rate (SAPI's -10 to 10), u16 voice name length and the UTF-8 name (empty for
//       the Spoken Content voice), then the UTF-8 text. Answered in order with 'P' frames, u32 id and a piece
//       of PCM, ended by a 'P' with the id alone; or with 'E', u32 id and the UTF-8 reason.
// Numbers are little-endian.
// Every game process gets its own connection. All speech calls run on one thread, the speech thread,
// because the system voice (Speech/Mac) is single-threaded apart from AVSpeech's render callback.
//
// Lifetime: sommelier-run starts the helper with --watch-pid for the game's launch command, and the helper
// exits when that process does. Run by hand without --watch-pid, it runs until Ctrl+C.
using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using System.Threading;
using BepInEx.Logging;
using NonVisualCalculus.Speech;
using NonVisualCalculus.Speech.Mac;

[assembly: System.Runtime.Versioning.SupportedOSPlatform("macos")]

namespace Sommelier
{
    internal static class Program
    {
        private const int DefaultPort = 47800;
        private const uint ProtocolVersion = 2;
        private const uint CapRender = 1;
        private const uint CapSpeechStatus = 2;
        private const int MaxOutstandingRenders = 64;
        private const int MaxFrame = 64 * 1024;
        private const int MaxTextChars = 16 * 1024;   // the forwarder cuts at 16 KiB of UTF-8, which is fewer
        private const int MaxClients = 8;
        private const int AuthTimeoutMs = 2000;
        private const int HeartbeatMs = 2000;          // the forwarder treats a marker older than 10 s as dead
        private static readonly TimeSpan ReinitBackoff = TimeSpan.FromSeconds(30);
        private static readonly TimeSpan BusyTickWindow = TimeSpan.FromMinutes(2);
        private static readonly TimeSpan ProbeInterval = TimeSpan.FromSeconds(5);
        private static readonly TimeSpan ProbeQuiet = TimeSpan.FromSeconds(1.5);
        private static readonly TimeSpan ProbeBackoff = TimeSpan.FromMinutes(2);
        private static readonly TimeSpan HandOffTimeout = TimeSpan.FromSeconds(10);
        private static readonly TimeSpan ReaderStartGrace = TimeSpan.FromSeconds(0.3);  // a reader takes a moment to start
        private static readonly TimeSpan SystemVoiceStartGrace = TimeSpan.FromSeconds(0.1);
        private static readonly TimeSpan SpeakingAskInterval = TimeSpan.FromMilliseconds(50);

        private static int s_port = DefaultPort;
        private static bool s_preferVoiceOver;
        private static bool s_verbose;
        private static string s_token;
        private static string s_markerPath;
        private static readonly CommandQueue Queue = new CommandQueue();
        private static int s_clients;

        internal static bool Verbose => s_verbose;
        private static readonly List<PosixSignalRegistration> Signals = new List<PosixSignalRegistration>();

        private static int Main(string[] args)
        {
            if (args.Length > 0 && (args[0] == "patch" || args[0] == "unpatch"))
                return Patcher.Run(args);
            if (args.Length > 0 && args[0] == "bottle")
                return Bottle.Run(args);
            if (args.Length > 0 && args[0] == "setup")
                return Setup.Run(args);
            if (args.Length > 0 && args[0] == "voices")
                return Voices.Run(args);
            if (args.Length > 0 && args[0] == "games")
                return Games.Run(args);
            if (args.Length > 0 && args[0] == "install")
                return Install.Run(args);
            if (args.Length > 0 && args[0] == "uninstall")
                return Uninstall.Run(args);
            var watch = new List<int>();
            for (int i = 0; i < args.Length; i++)
            {
                string a = args[i];
                if (a == "--port" && i + 1 < args.Length && int.TryParse(args[++i], out int p) && p >= 1 && p <= 65535)
                    s_port = p;
                else if (a == "--watch-pid" && i + 1 < args.Length && int.TryParse(args[++i], out int pid) && pid > 1)
                    watch.Add(pid);
                else if (a == "--voiceover")
                    s_preferVoiceOver = true;
                else if (a == "--verbose")
                    s_verbose = true;
                else
                {
                    Console.Error.WriteLine("usage: Sommelier [--port 1-65535] [--watch-pid pid]... [--voiceover] [--verbose]");
                    Console.Error.WriteLine("       Sommelier patch|unpatch|bottle|setup|voices|games|uninstall ... (each says how with no arguments)");
                    return 2;
                }
            }

            s_markerPath = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),
                "Library", "Application Support", "Sommelier", "listening-" + s_port);

            TcpListener listener;
            try
            {
                listener = new TcpListener(IPAddress.Loopback, s_port);
                listener.Start(16);
            }
            catch (SocketException ex) when (ex.SocketErrorCode == SocketError.AddressAlreadyInUse)
            {
                return HandOff(watch);
            }
            catch (SocketException ex)
            {
                Log.Write("error", $"cannot listen on 127.0.0.1:{s_port}: {ex.Message}");
                return 1;
            }

            var backend = new MacSpeechBackend(new ManualLogSource(), s_preferVoiceOver);
            if (!backend.Initialize())
            {
                Log.Write("error", "no speech is available; exiting");
                return 1;
            }
            Log.Write("info", "speaking through " + backend.Description);

            s_token = Convert.ToHexString(RandomNumberGenerator.GetBytes(16)).ToLowerInvariant();
            WriteMarker();
            AppDomain.CurrentDomain.ProcessExit += (_, _) => Unmark();
            foreach (var sig in new[] { PosixSignal.SIGTERM, PosixSignal.SIGINT, PosixSignal.SIGHUP, PosixSignal.SIGQUIT })
                Signals.Add(PosixSignalRegistration.Create(sig, _ => Unmark()));
            Log.Write("info", $"listening on 127.0.0.1:{s_port}"
                + (watch.Count > 0 ? ", until process " + string.Join(", ", watch) + " exits" : ", until Ctrl+C"));

            new Thread(() => AcceptLoop(listener)) { IsBackground = true, Name = "accept" }.Start();
            Lifetime.Start(watch.Count > 0, HeartbeatMs, Heartbeat, reason => Quit(reason));
            Lifetime.WatchAll(watch);

            SpeechLoop(backend);
            return 0;
        }

        private static void Quit(string reason)
        {
            Log.Write("info", reason + "; exiting");
            Unmark();
            Environment.Exit(0);
        }

        // ---- the marker ----
        //
        // The Windows forwarders check this file instead of connecting, so a game that only starts its speech
        // library does no networking (see win/prism_orca_bridge). It holds "<pid> <token>", readable only by this
        // user, and is touched every HeartbeatMs: a helper that crashed or was killed leaves a file the forwarder
        // stops trusting within ten seconds, so the game's speech library can pick another backend.

        private static void WriteMarker()
        {
            const UnixFileMode Owner = UnixFileMode.UserRead | UnixFileMode.UserWrite;
            Directory.CreateDirectory(Path.GetDirectoryName(s_markerPath), Owner | UnixFileMode.UserExecute);
            string tmp = s_markerPath + "." + Environment.ProcessId + ".tmp";
            var options = new FileStreamOptions { Mode = FileMode.Create, Access = FileAccess.Write, UnixCreateMode = Owner };
            using (var f = new FileStream(tmp, options))
                f.Write(Encoding.ASCII.GetBytes($"{Environment.ProcessId} {s_token}\n"));
            File.Move(tmp, s_markerPath, overwrite: true);
        }

        private static void Heartbeat()
        {
            try
            {
                if (MarkerIsOurs())
                    File.SetLastWriteTimeUtc(s_markerPath, DateTime.UtcNow);
                else
                    WriteMarker();   // deleted, or left by an earlier helper on this port: this one holds the port
            }
            catch (Exception ex)
            {
                Log.Write("warn", "could not refresh the marker: " + ex.Message);
            }
        }

        private static bool MarkerIsOurs() => ReadMarker().Token == s_token;

        // The marker's pid and token; a null token when there is no readable marker.
        private static (int Pid, string Token) ReadMarker()
        {
            try
            {
                string[] parts = File.ReadAllText(s_markerPath).Split(' ', 2, StringSplitOptions.TrimEntries);
                return parts.Length == 2 && int.TryParse(parts[0], out int pid) ? (pid, parts[1]) : (0, null);
            }
            catch (IOException)
            {
                return (0, null);
            }
            catch (UnauthorizedAccessException)
            {
                return (0, null);
            }
        }

        [DllImport("libc", SetLastError = true)]
        private static extern int kill(int pid, int sig);

        private const int EPERM = 1;

        private static bool ProcessAlive(int pid) =>
            pid > 1 && (kill(pid, 0) == 0 || Marshal.GetLastPInvokeError() == EPERM);

        private static void Unmark()
        {
            if (s_token == null)
                return;
            try
            {
                if (MarkerIsOurs())
                    File.Delete(s_markerPath);
            }
            catch
            {
            }
        }

        // Another helper holds the port (two games at once): ask it to stay alive for our games too, then exit.
        // The helper holding the port may have bound it a moment ago and not written its marker yet, and a marker
        // can be stale, left by a helper that crashed. So only a marker from a running process is tried, the
        // handoff counts only once the helper acknowledges every pid, and a refused token is retried with the
        // marker as it is then, until HandOffTimeout.
        private static int HandOff(List<int> watch)
        {
            if (watch.Count == 0)
            {
                Log.Write("error", $"another Sommelier already listens on 127.0.0.1:{s_port}");
                return 1;
            }
            var elapsed = Stopwatch.StartNew();
            string tried = null;
            string problem = "port in use, and no marker from a running Sommelier";
            while (elapsed.Elapsed < HandOffTimeout)
            {
                var (pid, token) = ReadMarker();
                if (token != null && token != tried && ProcessAlive(pid))
                {
                    tried = token;
                    try
                    {
                        if (SendWatch(token, watch))
                        {
                            Log.Write("info", $"Sommelier already runs; it now also waits for process {string.Join(", ", watch)}");
                            return 0;
                        }
                        problem = "it did not accept the request";
                    }
                    catch (Exception ex)
                    {
                        problem = ex.Message;
                    }
                }
                Thread.Sleep(100);
            }
            Log.Write("error", $"could not reach the Sommelier on port {s_port}: {problem}");
            return 1;
        }

        // True when the helper answered 'K' for every pid.
        private static bool SendWatch(string token, List<int> watch)
        {
            using var client = new TcpClient();
            client.SendTimeout = 2000;
            client.ReceiveTimeout = 3000;
            if (!client.ConnectAsync(IPAddress.Loopback, s_port).Wait(2000))
                throw new TimeoutException("connect timed out");
            using var stream = client.GetStream();
            WriteFrame(stream, 'A', Encoding.ASCII.GetBytes(token));
            foreach (int pid in watch)
                WriteFrame(stream, 'W', Encoding.ASCII.GetBytes(pid.ToString()));
            var header = new byte[5];
            foreach (int pid in watch)
                if (!ReadFrame(stream, header, out char type, out byte[] payload) || type != 'K'
                        || Encoding.ASCII.GetString(payload) != pid.ToString())
                    return false;
            return true;
        }

        private static void WriteFrame(Stream stream, char type, byte[] payload)
        {
            var header = new byte[5];
            header[0] = (byte)type;
            BinaryPrimitives.WriteInt32LittleEndian(header.AsSpan(1), payload.Length);
            stream.Write(header);
            stream.Write(payload);
        }

        // ---- speech ----

        // The speech thread: runs queued commands and ticks the system voice, which renders and schedules audio
        // from its Update. 5 ms ticks keep a new line's start well under one audio period of latency; they run
        // only while the system voice speaks and for two minutes after the last command. A screen reader's plugin
        // needs no ticks.
        private static void SpeechLoop(MacSpeechBackend backend)
        {
            bool runLoop = MainRunLoop.Install();
            if (!runLoop)
                Log.Write("warn", "speech is not on the main thread; the system voice may stall");
            var sinceCommand = Stopwatch.StartNew();
            var sinceProbe = Stopwatch.StartNew();
            DateTime lastReinit = DateTime.MinValue;
            TimeSpan probeEvery = ProbeInterval;
            while (true)
            {
                // On the system voice, look for a screen reader every few seconds, once nothing is left to say: one
                // that starts after the game (or came back after quitting) takes over, as it would have at startup.
                // Switching restarts the speech backend, so it never happens mid-line.
                if (backend.StopsOnAnyKey && sinceProbe.Elapsed > probeEvery && sinceCommand.Elapsed > ProbeQuiet
                    && Queue.IsEmpty && !backend.IsBusy)
                {
                    sinceProbe.Restart();
                    if (ReaderProbe.BetterBackendAvailable(s_preferVoiceOver))
                    {
                        Log.Write("info", "a screen reader is available now; switching to it");
                        backend.Reinitialize(s_preferVoiceOver);
                        Log.Write("info", "speaking through " + backend.Description);
                        // Still on the system voice: the reader is there but would not start. Try again much later.
                        probeEvery = backend.StopsOnAnyKey ? ProbeBackoff : ProbeInterval;
                    }
                }

                int wait = (backend.StopsOnAnyKey && sinceCommand.Elapsed < BusyTickWindow) || Renderer.IsBusy
                    || SpeechPending ? 5 : 1000;
                Command cmd;
                bool got;
                if (runLoop)
                {
                    // Wait in the run loop, not on the queue: a new command ends the wait (CommandQueue wakes it).
                    got = Queue.TryTake(out cmd, 0);
                    if (!got)
                    {
                        MainRunLoop.Run(wait / 1000.0);
                        got = Queue.TryTake(out cmd, 0);
                    }
                }
                else
                {
                    got = Queue.TryTake(out cmd, wait);
                }
                if (got)
                {
                    IntPtr pool = ObjC.AutoreleasePoolPush();
                    try
                    {
                        do
                        {
                            Run(backend, cmd, ref lastReinit);
                            Started(backend, cmd);
                        } while (Queue.TryTake(out cmd, 0));
                    }
                    finally
                    {
                        ObjC.AutoreleasePoolPop(pool);
                    }
                    sinceCommand.Restart();
                }
                backend.Update();
                UpdateDone(backend);
                IntPtr renderPool = ObjC.AutoreleasePoolPush();
                try
                {
                    Renderer.Update();
                }
                catch (Exception ex)
                {
                    Log.Write("error", "rendering failed: " + ex);
                }
                finally
                {
                    ObjC.AutoreleasePoolPop(renderPool);
                }
            }
        }

        // ---- when speech is done ('Q') ----
        //
        // Every command gets a number as it is queued (CommandQueue). The speech thread publishes the number of the
        // last command whose speech is over, and a connection's 'Q' compares that with the last number it was given.
        // The system voice knows when it has finished. So does a screen reader whose Prism plugin reports speaking,
        // after a moment's grace for it to start. For any other reader, each line is estimated to take a quarter
        // second plus a second for every 17 characters, queued one after the other.

        private static long s_startedSeq;        // speech thread only: the last command run
        private static long s_doneSeq;           // the last command whose speech is over
        private static readonly Queue<(long Seq, long End)> Estimates = new Queue<(long, long)>();  // speech thread
        private static long s_estimatedEnd;      // speech thread only, Stopwatch ticks
        private static long s_spokeAt;           // speech thread only, Stopwatch ticks
        private static long s_askedAt;           // speech thread only: when the reader was last asked if it speaks

        internal static long DoneSeq => Interlocked.Read(ref s_doneSeq);

        private static bool SpeechPending => Interlocked.Read(ref s_doneSeq) < s_startedSeq;

        private static void Started(MacSpeechBackend backend, Command cmd)
        {
            s_startedSeq = cmd.Seq;
            long now = Stopwatch.GetTimestamp();
            if (cmd.Type == 'X')
            {
                Estimates.Clear();
                s_estimatedEnd = now;
                s_spokeAt = 0;   // nothing to wait for
                return;
            }
            s_spokeAt = now;
            double seconds = 0.25 + cmd.Text.Length / 17.0;
            s_estimatedEnd = Math.Max(now, s_estimatedEnd) + (long)(seconds * Stopwatch.Frequency);
            Estimates.Enqueue((cmd.Seq, s_estimatedEnd));
        }

        private static void UpdateDone(MacSpeechBackend backend)
        {
            if (!SpeechPending)
            {
                Estimates.Clear();
                return;
            }
            long now = Stopwatch.GetTimestamp();
            long done = s_startedSeq;
            if (backend.StopsOnAnyKey)
            {
                // The system voice is busy from the moment it takes a line; the grace covers AVSpeech speaking
                // directly, which reports speaking only once it has started.
                if (backend.IsBusy || now - s_spokeAt < SystemVoiceStartGrace.TotalSeconds * Stopwatch.Frequency)
                    return;
            }
            else
            {
                if (now - s_askedAt < SpeakingAskInterval.TotalSeconds * Stopwatch.Frequency)
                    return;
                s_askedAt = now;
                bool? speaking = backend.IsSpeaking;
                bool starting = now - s_spokeAt < ReaderStartGrace.TotalSeconds * Stopwatch.Frequency;
                if (speaking == true || (speaking == false && starting))
                    return;
                if (speaking == null)
                {
                    long over = Interlocked.Read(ref s_doneSeq);
                    while (Estimates.Count > 0 && Estimates.Peek().End <= now)
                        over = Estimates.Dequeue().Seq;
                    if (Estimates.Count > 0)
                        done = over;
                }
            }
            if (done == s_startedSeq)
                Estimates.Clear();
            if (s_verbose && s_spokeAt != 0)
                Log.Write("info", $"speech done {(now - s_spokeAt) * 1000.0 / Stopwatch.Frequency:F0} ms after the last line started");
            Interlocked.Exchange(ref s_doneSeq, done);
        }

        /// <summary>From any thread: end the speech thread's wait now (a render was asked for).</summary>
        internal static void WakeSpeechThread()
        {
            Queue.Wake();
            MainRunLoop.Wake();
        }

        private static void Run(MacSpeechBackend backend, Command cmd, ref DateTime lastReinit)
        {
            if (cmd.Type == 'X')
            {
                backend.Stop();
                return;
            }

            if (s_verbose)
            {
                double waitedMs = (Stopwatch.GetTimestamp() - cmd.ReceivedTicks) * 1000.0 / Stopwatch.Frequency;
                Log.Write("info", $"speak ({waitedMs:F1} ms queued): {cmd.Text}");
            }
            Voices.ApplyTo(backend);
            foreach (string chunk in Chunks(cmd.Text))
            {
                Log.OutputFailed = false;
                backend.Speak(chunk, interrupt: false);
                // The screen reader quit (or its plugin broke): choose again, which falls back to the system voice
                // or picks the reader up again if it restarted, and say the line there.
                if (Log.OutputFailed && DateTime.UtcNow - lastReinit > ReinitBackoff)
                {
                    lastReinit = DateTime.UtcNow;
                    Log.Write("warn", "speech output failed; choosing the speech backend again");
                    backend.Reinitialize(s_preferVoiceOver);
                    Log.Write("info", "speaking through " + backend.Description);
                    backend.Speak(chunk, interrupt: false);
                }
            }
        }

        // Long text goes out in sentence-sized pieces: the system voice renders a whole utterance before it
        // plays it, so a page of text would start late and be slow to cut off.
        private static IEnumerable<string> Chunks(string text)
        {
            const int Soft = 200, Hard = 400;
            int start = 0;
            while (text.Length - start > Hard)
            {
                int cut = -1;
                for (int i = start + Soft; i < start + Hard && cut < 0; i++)
                {
                    char c = text[i];
                    if ((c == '.' || c == '!' || c == '?' || c == '\n') && char.IsWhiteSpace(text[i + 1]))
                        cut = i + 1;
                }
                if (cut < 0)
                {
                    int space = text.LastIndexOf(' ', start + Hard, Hard - Soft);
                    cut = space > start ? space + 1 : start + Hard;
                    if (char.IsHighSurrogate(text[cut - 1]))
                        cut--;
                }
                yield return text.Substring(start, cut - start);
                start = cut;
            }
            yield return text.Substring(start);
        }

        // ---- connections ----

        private static void AcceptLoop(TcpListener listener)
        {
            while (true)
            {
                TcpClient client = null;
                bool counted = false;
                try
                {
                    client = listener.AcceptTcpClient();
                    counted = true;
                    if (Interlocked.Increment(ref s_clients) > MaxClients)
                    {
                        Log.Write("warn", $"more than {MaxClients} connections; refusing one");
                        throw new InvalidOperationException("too many connections");
                    }
                    client.NoDelay = true;
                    client.ReceiveTimeout = AuthTimeoutMs;
                    TcpClient accepted = client;
                    new Thread(() => ClientLoop(accepted)) { IsBackground = true, Name = "client" }.Start();
                }
                catch (Exception ex)
                {
                    // A connection that reset before it was accepted lands here too: drop it, keep listening.
                    if (counted)
                        Interlocked.Decrement(ref s_clients);
                    client?.Dispose();
                    if (!(ex is InvalidOperationException) && !(ex is SocketException) && !(ex is ObjectDisposedException))
                        Log.Write("warn", "accept failed: " + ex.Message);
                    if (!counted)
                        Thread.Sleep(100);
                }
            }
        }

        private static void ClientLoop(TcpClient client)
        {
            string who = "?";
            Connection conn = null;
            try
            {
                who = client.Client.RemoteEndPoint?.ToString() ?? "?";
                using (client)
                using (var stream = client.GetStream())
                {
                    var header = new byte[5];
                    if (!ReadFrame(stream, header, out char type, out byte[] payload) || type != 'A' || !TokenMatches(payload))
                    {
                        Log.Write("warn", $"connection {who} did not present the token; dropped");
                        return;
                    }
                    client.ReceiveTimeout = 0;   // a game can stay quiet for as long as it likes
                    client.SendTimeout = 10000;  // a client that stops reading its answers loses the connection
                    Log.Write("info", "client connected " + who);
                    conn = new Connection(client, stream, who);
                    while (ReadFrame(stream, header, out type, out payload))
                    {
                        switch (type)
                        {
                            case 'V':
                                var version = new byte[8];
                                BinaryPrimitives.WriteUInt32LittleEndian(version, ProtocolVersion);
                                BinaryPrimitives.WriteUInt32LittleEndian(version.AsSpan(4), CapRender | CapSpeechStatus);
                                conn.Send('V', version);
                                break;
                            case 'R':
                                RenderJob job = ParseRender(conn, payload);
                                if (job == null)
                                {
                                    Log.Write("warn", $"client {who} sent a render request too short to read; dropped");
                                    return;
                                }
                                if (job.Problem == null && conn.Outstanding >= MaxOutstandingRenders)
                                    job.Problem = $"more than {MaxOutstandingRenders} renders waiting";
                                if (job.Problem != null)
                                    Log.Write("warn", $"client {who}: render {job.Id} refused: {job.Problem}");
                                conn.Submit(job);
                                break;
                            case 'S':
                                string text = Clean(Encoding.UTF8.GetString(payload));
                                if (text.Length > 0)
                                    conn.LastSpeechSeq = Queue.Speak(text);
                                break;
                            case 'X':
                                conn.LastSpeechSeq = Queue.Stop();
                                break;
                            case 'Q':
                                var state = new byte[4];
                                BinaryPrimitives.WriteUInt32LittleEndian(state, conn.LastSpeechSeq > DoneSeq ? 1u : 0u);
                                conn.Send('Q', state);
                                break;
                            case 'W':
                                if (int.TryParse(Encoding.ASCII.GetString(payload), out int pid) && pid > 1)
                                {
                                    Lifetime.Watch(pid);
                                    conn.Send('K', Encoding.ASCII.GetBytes(pid.ToString()));
                                }
                                break;
                            default:
                                Log.Write("warn", $"client {who} sent unknown frame type {(int)type}; dropped");
                                return;
                        }
                    }
                }
                Log.Write("info", "client disconnected " + who);
            }
            catch (Exception ex)
            {
                Log.Write("warn", $"client {who} dropped: {ex.Message}");
            }
            finally
            {
                conn?.Close();
                Interlocked.Decrement(ref s_clients);
            }
        }

        // An 'R' payload as a job; the job carries a Problem when the request is readable but cannot be done, and
        // is null when the payload is too short to hold even the fixed fields.
        private static RenderJob ParseRender(Connection conn, byte[] p)
        {
            const int Fixed = 18;
            if (p.Length < Fixed)
                return null;
            var job = new RenderJob
            {
                Conn = conn,
                Id = BinaryPrimitives.ReadUInt32LittleEndian(p),
                Format = new PcmFormat(
                    (int)Math.Min(BinaryPrimitives.ReadUInt32LittleEndian(p.AsSpan(4)), int.MaxValue),
                    BinaryPrimitives.ReadUInt16LittleEndian(p.AsSpan(8)),
                    BinaryPrimitives.ReadUInt16LittleEndian(p.AsSpan(10))),
                Rate = BinaryPrimitives.ReadInt32LittleEndian(p.AsSpan(12)),
            };
            int voiceLength = BinaryPrimitives.ReadUInt16LittleEndian(p.AsSpan(16));
            if (Fixed + voiceLength > p.Length)
            {
                job.Problem = "the voice name runs past the end of the request";
                return job;
            }
            job.Voice = Clean(Encoding.UTF8.GetString(p, Fixed, voiceLength));
            job.Text = Clean(Encoding.UTF8.GetString(p, Fixed + voiceLength, p.Length - Fixed - voiceLength));
            job.Problem = job.Format.Problem;
            return job;
        }

        private static bool TokenMatches(byte[] payload)
        {
            byte[] expected = Encoding.ASCII.GetBytes(s_token);
            return payload.Length == expected.Length && CryptographicOperations.FixedTimeEquals(payload, expected);
        }

        // One frame; false at a clean end of stream. A frame over MaxFrame ends the connection.
        private static bool ReadFrame(NetworkStream stream, byte[] header, out char type, out byte[] payload)
        {
            type = '\0';
            payload = null;
            if (!ReadExactly(stream, header, 5))
                return false;
            type = (char)header[0];
            int len = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(1));
            if (len < 0 || len > MaxFrame)
                throw new InvalidDataException($"frame length {len}");
            payload = new byte[len];
            if (len > 0 && !ReadExactly(stream, payload, len))
                return false;
            return true;
        }

        private static bool ReadExactly(NetworkStream stream, byte[] buffer, int count)
        {
            int read = 0;
            while (read < count)
            {
                int n = stream.Read(buffer, read, count - read);
                if (n == 0)
                {
                    if (read == 0)
                        return false;
                    throw new EndOfStreamException("connection closed mid-frame");
                }
                read += n;
            }
            return true;
        }

        // Control characters (NUL included) become spaces; newlines and tabs stay. Cut to MaxTextChars.
        private static string Clean(string text)
        {
            var sb = new StringBuilder(Math.Min(text.Length, MaxTextChars));
            foreach (char c in text)
            {
                if (sb.Length >= MaxTextChars)
                    break;
                sb.Append(c == '\n' || c == '\t' || !char.IsControl(c) ? c : ' ');
            }
            if (sb.Length > 0 && char.IsHighSurrogate(sb[sb.Length - 1]))
                sb.Length--;
            return sb.ToString().Trim();
        }
    }

    internal readonly struct Command
    {
        public readonly char Type;
        public readonly string Text;
        public readonly long Seq;            // numbered in queue order, for 'Q'
        public readonly long ReceivedTicks;

        public Command(char type, string text, long seq)
        {
            Type = type;
            Text = text;
            Seq = seq;
            ReceivedTicks = Stopwatch.GetTimestamp();
        }
    }

    // Commands for the speech thread. Bounded: past Capacity the oldest line goes, since the newest matters
    // most in a game. A stop drops everything still queued, which it would silence anyway.
    internal sealed class CommandQueue
    {
        private const int Capacity = 256;
        private readonly Queue<Command> _items = new Queue<Command>();
        private readonly object _gate = new object();
        private long _dropped;
        private long _seq;
        private bool _woken;   // a Wake not yet seen by TryTake; a Pulse alone is lost when nobody is waiting yet

        /// <summary>Queue a line; its number.</summary>
        public long Speak(string text)
        {
            long seq;
            lock (_gate)
            {
                if (_items.Count >= Capacity)
                {
                    _items.Dequeue();
                    if (_dropped++ % 100 == 0)
                        Log.Write("warn", $"speech queue full; dropped {_dropped} line(s) so far");
                }
                seq = ++_seq;
                _items.Enqueue(new Command('S', text, seq));
                Monitor.Pulse(_gate);
            }
            MainRunLoop.Wake();
            return seq;
        }

        /// <summary>Queue a stop, dropping the lines still queued; its number.</summary>
        public long Stop()
        {
            long seq;
            lock (_gate)
            {
                _items.Clear();
                seq = ++_seq;
                _items.Enqueue(new Command('X', null, seq));
                Monitor.Pulse(_gate);
            }
            MainRunLoop.Wake();
            return seq;
        }

        /// <summary>End a TryTake that is waiting, without queueing anything.</summary>
        public void Wake()
        {
            lock (_gate)
            {
                _woken = true;
                Monitor.Pulse(_gate);
            }
        }

        public bool IsEmpty
        {
            get
            {
                lock (_gate)
                    return _items.Count == 0;
            }
        }

        public bool TryTake(out Command cmd, int timeoutMs)
        {
            lock (_gate)
            {
                if (_items.Count == 0 && timeoutMs > 0 && !_woken)
                    Monitor.Wait(_gate, timeoutMs);
                _woken = false;
                if (_items.Count == 0)
                {
                    cmd = default;
                    return false;
                }
                cmd = _items.Dequeue();
                return true;
            }
        }
    }
}
