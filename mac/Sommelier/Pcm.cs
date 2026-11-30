// Rendered speech into the PCM a Windows client asked for: resampled from the voice's own rate (16 kHz for
// Eloquence, 22.05 kHz for most voices) to any rate, as 8-bit unsigned or 16-bit signed samples, mono or with
// the one channel copied to both. Pure arithmetic, no Objective-C, so it can be checked on its own.
using System;
using System.Collections.Generic;

namespace Sommelier
{
    internal readonly struct PcmFormat
    {
        public readonly int SamplesPerSec;
        public readonly int Bits;
        public readonly int Channels;

        public PcmFormat(int samplesPerSec, int bits, int channels)
        {
            SamplesPerSec = samplesPerSec;
            Bits = bits;
            Channels = channels;
        }

        public const int MinRate = 4000, MaxRate = 192000;

        /// <summary>Null when the format is one Pcm can produce, otherwise what is wrong with it.</summary>
        public string Problem =>
            SamplesPerSec < MinRate || SamplesPerSec > MaxRate ? $"sample rate {SamplesPerSec} is outside {MinRate} to {MaxRate}"
            : Bits != 8 && Bits != 16 ? $"{Bits}-bit samples are not supported (8 or 16)"
            : Channels != 1 && Channels != 2 ? $"{Channels} channels are not supported (1 or 2)"
            : null;

        public int BlockAlign => Bits / 8 * Channels;

        public override string ToString() => $"{SamplesPerSec} Hz {Bits}-bit {(Channels == 1 ? "mono" : "stereo")}";
    }

    internal static class Pcm
    {
        // The kernel reaches HalfTaps zero crossings of the sinc either side of each output sample. The cutoff sits
        // at Passband of the lower Nyquist frequency, so downsampling filters out what the new rate cannot hold.
        private const int HalfTaps = 16;
        private const double Passband = 0.92;
        private const int TableSteps = 512;     // kernel values per zero crossing; linear interpolation between them

        /// <summary>Mono float samples at <paramref name="fromRate"/> as the bytes of <paramref name="format"/>, in
        /// pieces of at most <paramref name="pieceBytes"/> (whole sample frames), so a long render is never held in
        /// the target format all at once.</summary>
        public static IEnumerable<byte[]> Convert(float[] samples, double fromRate, PcmFormat format, int pieceBytes)
        {
            var resampler = new Resampler(samples, fromRate, format.SamplesPerSec);
            int frames = Math.Max(1, pieceBytes / format.BlockAlign);
            var mono = new float[frames];
            for (int at = 0; at < resampler.Length; at += frames)
            {
                int n = Math.Min(frames, resampler.Length - at);
                resampler.Fill(at, mono, n);
                yield return ToBytes(mono, n, format);
            }
        }

        private static byte[] ToBytes(float[] mono, int count, PcmFormat format)
        {
            var bytes = new byte[count * format.BlockAlign];
            int o = 0;
            for (int i = 0; i < count; i++)
            {
                float v = Math.Clamp(mono[i], -1f, 1f);
                for (int c = 0; c < format.Channels; c++)
                {
                    if (format.Bits == 8)
                    {
                        bytes[o++] = (byte)Math.Clamp((int)Math.Round(v * 127f) + 128, 0, 255);
                    }
                    else
                    {
                        short s = (short)Math.Round(v * 32767f);
                        bytes[o++] = (byte)s;
                        bytes[o++] = (byte)(s >> 8);
                    }
                }
            }
            return bytes;
        }

        /// <summary>Band-limited resampling with a Hann-windowed sinc read from a table; any range of the output
        /// can be produced on its own. The samples pass through unchanged when the rates match.</summary>
        private sealed class Resampler
        {
            private readonly float[] _input;
            private readonly double _ratio;       // output samples per input sample
            private readonly double _reach;       // the kernel's half-width, in input samples
            private readonly int _span;
            private readonly float[] _table;
            private readonly double _tableScale;  // table steps per input sample of distance
            private readonly bool _same;

            public readonly int Length;

            public Resampler(float[] input, double fromRate, double toRate)
            {
                _input = input;
                _same = Math.Abs(fromRate - toRate) < 1e-6;
                _ratio = toRate / fromRate;
                Length = _same ? input.Length : (int)Math.Round(input.Length * _ratio);
                if (_same)
                    return;
                double cutoff = Passband * Math.Min(1.0, _ratio) / 2;   // cycles per input sample
                _reach = HalfTaps / (2 * cutoff);
                _span = (int)Math.Ceiling(_reach);
                int n = TableSteps * HalfTaps;
                _table = new float[n + 2];
                for (int j = 0; j <= n; j++)
                {
                    double d = _reach * j / n;
                    double x = 2 * cutoff * d;
                    double sinc = x == 0 ? 1 : Math.Sin(Math.PI * x) / (Math.PI * x);
                    _table[j] = (float)(sinc * (0.5 + 0.5 * Math.Cos(Math.PI * d / _reach)));
                }
                _tableScale = n / _reach;
            }

            /// <summary>Output samples start to start + count into dest.</summary>
            public void Fill(int start, float[] dest, int count)
            {
                if (_same)
                {
                    Array.Copy(_input, start, dest, 0, count);
                    return;
                }
                for (int i = 0; i < count; i++)
                {
                    double t = (start + i) / _ratio;
                    int center = (int)Math.Floor(t);
                    double sum = 0, weight = 0;
                    for (int k = center - _span + 1; k <= center + _span; k++)
                    {
                        double d = Math.Abs(t - k);
                        if (d >= _reach)
                            continue;
                        double pos = d * _tableScale;
                        int j = (int)pos;
                        double h = _table[j] + (_table[j + 1] - _table[j]) * (pos - j);
                        weight += h;
                        if (k >= 0 && k < _input.Length)
                            sum += h * _input[k];
                    }
                    // Dividing by the kernel's whole weight (the zeros past either end included) keeps the gain at 1.
                    dest[i] = weight > 0 ? (float)(sum / weight) : 0f;
                }
            }
        }
    }
}
