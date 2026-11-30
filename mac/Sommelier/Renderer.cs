// Speech rendered to PCM for a Windows client ('R' frames), for games that play a voice through their own audio:
// SAPI's audio streams, positional voices. Separate from the speaking queue: a render never waits behind a line
// being spoken, and speaking never waits behind a render.
//
// Requests from every connection go into one queue and are rendered one at a time on the speech thread (AVSpeech
// wants its run loop) by a render-only MacSpeechStream, with the Mac system voice whatever the speaking backend is.
// Each connection gets its answers in the order it asked, from a writer thread of its own, which also converts the
// samples to the format asked for. A slow client holds up only its own writer.
using System;
using System.Buffers.Binary;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using NonVisualCalculus.Speech.Mac;

namespace Sommelier
{
    // One render request and, once rendered, its result.
    internal sealed class RenderJob
    {
        public Connection Conn;
        public uint Id;
        public PcmFormat Format;
        public int Rate;          // SAPI's scale, -10 to 10; 0 is the voice's own rate (voices.txt or Spoken Content)
        public string Voice;      // an AVSpeech voice identifier or name; empty for the Spoken Content voice
        public string Text;
        public long ReceivedTicks = Stopwatch.GetTimestamp();

        public string VoiceId;    // resolved on the speech thread; null for AVSpeech's own default
        public float Rate01;      // the AVSpeech rate rendered at
        public Calibration Probe; // set on the helper's own rendering of a calibration sentence
        public int ProbePoint;

        public float[] Samples;   // trimmed, at SampleRate; null when Problem is set
        public double SampleRate;
        public string Problem;    // why there is no audio, sent as 'E'
    }

    // An authenticated client connection: frames out are written under one lock, render answers by a writer thread
    // started with the first render.
    internal sealed class Connection
    {
        private const int PieceBytes = 32 * 1024;

        private readonly TcpClient _client;
        private readonly NetworkStream _stream;
        private readonly object _writeLock = new object();
        private readonly object _startLock = new object();
        private BlockingCollection<RenderJob> _answers;
        private volatile bool _closed;
        private int _outstanding;

        public readonly string Who;

        public Connection(TcpClient client, NetworkStream stream, string who)
        {
            _client = client;
            _stream = stream;
            Who = who;
        }

        public bool Closed => _closed;

        /// <summary>The number of the last 'S' or 'X' this connection queued (client thread only), for 'Q'.</summary>
        public long LastSpeechSeq;

        /// <summary>Renders asked for and not yet answered.</summary>
        public int Outstanding => Volatile.Read(ref _outstanding);

        public void Send(char type, ReadOnlySpan<byte> payload)
        {
            Span<byte> header = stackalloc byte[5];
            header[0] = (byte)type;
            BinaryPrimitives.WriteInt32LittleEndian(header.Slice(1), payload.Length);
            lock (_writeLock)
            {
                _stream.Write(header);
                _stream.Write(payload);
            }
        }

        /// <summary>From the client thread: a render request goes to the renderer, counted until answered.</summary>
        public void Submit(RenderJob job)
        {
            lock (_startLock)
            {
                if (_closed)
                    return;
                if (_answers == null)
                {
                    _answers = new BlockingCollection<RenderJob>();
                    new Thread(WriteAnswers) { IsBackground = true, Name = "render answers" }.Start();
                }
            }
            Interlocked.Increment(ref _outstanding);
            Renderer.Submit(job);
        }

        /// <summary>From the speech thread: a finished job, for the writer to convert and send.</summary>
        public void Deliver(RenderJob job)
        {
            try
            {
                _answers.Add(job);
            }
            catch (InvalidOperationException)
            {
                // closed meanwhile; nobody is listening for the answer
            }
        }

        public void Close()
        {
            lock (_startLock)
            {
                _closed = true;
                _answers?.CompleteAdding();
            }
        }

        private void WriteAnswers()
        {
            try
            {
                foreach (RenderJob job in _answers.GetConsumingEnumerable())
                {
                    WriteAnswer(job);
                    Interlocked.Decrement(ref _outstanding);
                }
            }
            catch (Exception ex) when (ex is IOException || ex is ObjectDisposedException || ex is SocketException)
            {
                // The client stopped reading (the send timed out) or went away: end the connection, which also
                // ends its reading thread. Gone already (its reading thread disposed the stream) is no news: a
                // client that abandons a render closes its connection.
                if (!(ex is ObjectDisposedException))
                    Log.Write("warn", $"client {Who}: could not send rendered speech ({ex.Message}); dropping the connection");
                Close();
                _client.Close();
            }
        }

        private void WriteAnswer(RenderJob job)
        {
            Span<byte> id = stackalloc byte[4];
            BinaryPrimitives.WriteUInt32LittleEndian(id, job.Id);
            if (job.Problem != null)
            {
                byte[] reason = Encoding.UTF8.GetBytes(job.Problem);
                var payload = new byte[4 + reason.Length];
                id.CopyTo(payload);
                reason.CopyTo(payload, 4);
                Send('E', payload);
                return;
            }

            SpeechAudio.FadeEdges(job.Samples, job.SampleRate);
            var buffer = new byte[4 + PieceBytes];
            id.CopyTo(buffer);
            long total = 0;
            foreach (byte[] pcm in Pcm.Convert(job.Samples, job.SampleRate, job.Format, PieceBytes))
            {
                pcm.CopyTo(buffer, 4);
                Send('P', buffer.AsSpan(0, 4 + pcm.Length));
                total += pcm.Length;
            }
            Send('P', id);   // the end
            if (Program.Verbose)
            {
                double ms = (Stopwatch.GetTimestamp() - job.ReceivedTicks) * 1000.0 / Stopwatch.Frequency;
                Log.Write("info", $"rendered {total / job.Format.BlockAlign / (double)job.Format.SamplesPerSec:F2} s"
                    + $" of {job.Format} in {ms:F0} ms: {job.Text}");
            }
        }
    }

    // How fast a voice speaks at each AVSpeech rate, measured by rendering one sentence at Points rates from 0 to 1.
    // AVSpeech's rate is not a speed: measured November 2026, Eloquence's speed grows by a constant factor per step
    // above 0.5, Samantha's by a roughly constant amount, and both change slowly below 0.5. SAPI's rate is a speed
    // (3 times faster at 10, 3 times slower at -10), so each voice gets measured once, the first time a request
    // asks for a rate other than 0, and the request waits for it (well under a second for the voices tried).
    internal sealed class Calibration
    {
        public const int Points = 11;
        public const string Sentence = "The quick brown fox jumps over the lazy dog, then runs back home.";

        private readonly double[] _seconds = new double[Points];
        private int _measured;

        public bool Failed { get; private set; }
        public bool Complete => Failed || _measured == Points;

        public static float RateAt(int point) => point / (float)(Points - 1);

        public void Record(int point, float[] samples, double sampleRate, string problem)
        {
            if (problem != null || samples == null || samples.Length == 0 || sampleRate <= 0)
                Failed = true;
            else
                _seconds[point] = samples.Length / sampleRate;
            _measured++;
        }

        /// <summary>The AVSpeech rate that speaks 3^(sapiRate/10) times as fast as <paramref name="baseRate"/>,
        /// held to what the voice can do.</summary>
        public float Map(float baseRate, int sapiRate)
        {
            // Log speeds at the measured points, never decreasing (a measurement can wobble).
            var speed = new double[Points];
            for (int i = 0; i < Points; i++)
                speed[i] = Math.Max(-Math.Log(_seconds[i]), i > 0 ? speed[i - 1] : double.MinValue);
            double x = Math.Clamp(baseRate, 0f, 1f) * (Points - 1);
            int at = Math.Min((int)x, Points - 2);
            double from = speed[at] + (speed[at + 1] - speed[at]) * (x - at);
            double target = from + Math.Clamp(sapiRate, -10, 10) / 10.0 * Math.Log(3);
            if (target <= speed[0])
                return 0f;
            for (int i = 0; i < Points - 1; i++)
            {
                if (target <= speed[i + 1])
                {
                    double span = speed[i + 1] - speed[i];
                    double frac = span > 0 ? (target - speed[i]) / span : 0;
                    return (float)((i + frac) / (Points - 1));
                }
            }
            return 1f;
        }
    }

    internal static class Renderer
    {
        private static readonly Queue<RenderJob> Pending = new Queue<RenderJob>();
        private static readonly Queue<RenderJob> Probes = new Queue<RenderJob>();             // speech thread only
        private static readonly Dictionary<string, Calibration> Calibrations = new Dictionary<string, Calibration>();
        private static RenderJob s_held;          // a request waiting for its voice's calibration
        private static RenderJob s_current;      // speech thread only
        private static MacSpeechStream s_stream; // speech thread only; made on the first render

        /// <summary>From any thread.</summary>
        public static void Submit(RenderJob job)
        {
            lock (Pending)
                Pending.Enqueue(job);
            Program.WakeSpeechThread();
        }

        /// <summary>Anything waiting or rendering; the speech thread ticks quickly while so.</summary>
        public static bool IsBusy
        {
            get
            {
                if (s_current != null || s_held != null || Probes.Count > 0)
                    return true;
                lock (Pending)
                    return Pending.Count > 0;
            }
        }

        /// <summary>On the speech thread, every tick: start the next render when none is running, drive the one that is.</summary>
        public static void Update()
        {
            if (s_current != null)
            {
                try
                {
                    s_stream.Update();   // may finish it, and the next starts below without waiting for a tick
                }
                catch (Exception ex)
                {
                    Log.Write("error", "the speech renderer failed: " + ex);
                    RenderJob job = s_current;
                    s_current = null;
                    DropStream();
                    if (job != null)
                        Fail(job, "the helper's speech renderer failed");
                }
            }
            while (s_current == null)
            {
                RenderJob job;
                if (Probes.Count > 0)
                    job = Probes.Dequeue();
                else if (s_held != null)
                {
                    job = s_held;
                    s_held = null;
                }
                else if (!TakeNext(out job))
                    break;
                Start(job);
            }
        }

        private static bool TakeNext(out RenderJob job)
        {
            lock (Pending)
            {
                while (Pending.Count > 0)
                {
                    job = Pending.Dequeue();
                    if (!job.Conn.Closed)
                        return true;
                }
            }
            job = null;
            return false;
        }

        private static void Start(RenderJob job)
        {
            if (job.Problem != null)
            {
                job.Conn.Deliver(job);   // a bad request, answered in its turn
                return;
            }
            if (s_stream == null)
            {
                try
                {
                    ObjC.LoadSpeechFrameworks();
                    s_stream = new MacSpeechStream(OnRendered);
                }
                catch (Exception ex)
                {
                    Log.Write("error", "cannot render speech: " + ex.Message);
                    Fail(job, "the helper cannot render speech");
                    return;
                }
            }

            try
            {
                Begin(job);
            }
            catch (Exception ex)
            {
                // Whatever went wrong, the job gets an answer. A render the stream may have taken on is dropped
                // with the stream, so its result can never be handed to the next job.
                Log.Write("error", "a render failed to start: " + ex);
                if (s_held == job)
                    s_held = null;
                if (s_current == job)
                {
                    s_current = null;
                    DropStream();
                }
                Fail(job, "the helper could not start the render");
            }
        }

        private static void Begin(RenderJob job)
        {
            if (job.Probe == null)
            {
                VoiceChoice choice = Voices.For(job.Voice);
                job.VoiceId = choice.Identifier;
                float baseRate = choice.Rate01;
                job.Rate01 = baseRate;
                if (job.Rate != 0)
                {
                    string key = job.VoiceId ?? "";
                    if (!Calibrations.TryGetValue(key, out Calibration calibration))
                    {
                        Calibrations[key] = calibration = new Calibration();
                        for (int i = 0; i < Calibration.Points; i++)
                            Probes.Enqueue(new RenderJob
                            {
                                Text = Calibration.Sentence, VoiceId = job.VoiceId, Rate01 = Calibration.RateAt(i),
                                Probe = calibration, ProbePoint = i,
                            });
                        s_held = job;   // started again once the probes are done
                        return;
                    }
                    job.Rate01 = calibration.Failed ? Rate01(job.Rate, baseRate) : calibration.Map(baseRate, job.Rate);
                }
            }
            s_current = job;
            // A blank text comes back through OnRendered at once, before Enqueue returns.
            if (!s_stream.Enqueue(job.Text, job.VoiceId, job.Rate01))
            {
                Log.Write("error", "the speech renderer broke; making a new one for the next render");
                // Cleared before the stream goes: disposing it reports this job as cancelled through OnRendered,
                // and the job is answered once, below.
                s_current = null;
                DropStream();
                Fail(job, "the helper's speech renderer failed");
            }
        }

        /// <summary>Throw the stream away; the next render makes a new one. Anything it still holds is reported
        /// to OnRendered as cancelled, so s_current must not name a job that is answered another way.</summary>
        private static void DropStream()
        {
            MacSpeechStream stream = s_stream;
            s_stream = null;
            try
            {
                stream?.Dispose();
            }
            catch (Exception ex)
            {
                Log.Write("warn", "could not dispose the speech renderer: " + ex.Message);
            }
        }

        private static void OnRendered(float[] samples, double sampleRate, string problem)
        {
            RenderJob job = s_current;
            s_current = null;
            if (job == null)
                return;
            if (job.Probe != null)
            {
                job.Probe.Record(job.ProbePoint, samples, sampleRate, problem);
                if (Program.Verbose)
                    Log.Write("info", $"calibration: rate {job.Rate01:F1} speaks the sentence in "
                        + (problem ?? $"{(samples?.Length ?? 0) / Math.Max(sampleRate, 1):F2} s"));
                if (job.Probe.Complete)
                    Log.Write("info", $"measured the speeds of voice {job.VoiceId ?? "(AVSpeech default)"}"
                        + (job.Probe.Failed ? ", but a render failed; rates are approximate" : ""));
                return;
            }
            if (problem != null)
            {
                Fail(job, problem);
                return;
            }
            job.Samples = samples;
            job.SampleRate = sampleRate;
            job.Conn.Deliver(job);
        }

        private static void Fail(RenderJob job, string problem)
        {
            if (job.Probe != null)
            {
                job.Probe.Record(job.ProbePoint, null, 0, problem);
                return;
            }
            job.Problem = problem;
            job.Conn.Deliver(job);
        }

        /// <summary>When a voice could not be measured: SAPI's rate on AVSpeech's 0 to 1 scale, 0 being the
        /// voice's own rate and each step toward 10 or -10 a tenth of the way to that end. Keeps only the
        /// direction and the ends.</summary>
        public static float Rate01(int sapiRate, float baseRate)
        {
            int r = Math.Clamp(sapiRate, -10, 10);
            return r >= 0 ? baseRate + (1f - baseRate) * r / 10f : baseRate + baseRate * r / 10f;
        }
    }
}
