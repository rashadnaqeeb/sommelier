// How long the helper lives: while any watched process runs (the games' launch commands), or forever when it
// was started with none. Exits are seen through kqueue's NOTE_EXIT, which fires when the process exits, before
// its parent reaps it, and cannot be fooled by a reused pid. The same thread runs the marker heartbeat.
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;

namespace Sommelier
{
    internal static unsafe class Lifetime
    {
        [StructLayout(LayoutKind.Sequential)]
        private struct KEvent
        {
            public nuint Ident;
            public short Filter;
            public ushort Flags;
            public uint FFlags;
            public nint Data;
            public nint UData;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct TimeSpec
        {
            public nint Sec;
            public nint NSec;
        }

        [DllImport("libc", SetLastError = true)]
        private static extern int kqueue();

        [DllImport("libc", SetLastError = true)]
        private static extern int kevent(int kq, KEvent* changes, int nchanges, KEvent* events, int nevents, TimeSpec* timeout);

        private const short EVFILT_PROC = -5;
        private const ushort EV_ADD = 0x0001, EV_ONESHOT = 0x0010;
        private const uint NOTE_EXIT = 0x80000000;
        private const int EINTR = 4;

        private static readonly object Gate = new object();
        private static readonly HashSet<int> Watched = new HashSet<int>();
        private static int s_kq = -1;
        private static bool s_bound;
        private static Action<string> s_quit;

        /// <summary>Start the watcher. <paramref name="bound"/>: exit once no watched process is left.</summary>
        public static void Start(bool bound, int heartbeatMs, Action heartbeat, Action<string> quit)
        {
            s_bound = bound;
            s_quit = quit;
            s_kq = kqueue();
            if (s_kq < 0)
                throw new InvalidOperationException("kqueue failed: errno " + Marshal.GetLastPInvokeError());
            new Thread(() => Loop(heartbeatMs, heartbeat)) { IsBackground = true, Name = "lifetime" }.Start();
        }

        /// <summary>Stay alive while <paramref name="pid"/> runs. A pid that is already gone counts as exited.</summary>
        public static void Watch(int pid) => WatchAll(new[] { pid });

        /// <summary>Stay alive while any of <paramref name="pids"/> runs. All are registered before the helper
        /// decides whether anything is left to wait for, so one that already exited does not end it early.</summary>
        public static void WatchAll(IEnumerable<int> pids)
        {
            lock (Gate)
            {
                foreach (int pid in pids)
                {
                    if (Watched.Contains(pid))
                        continue;
                    var change = new KEvent { Ident = (nuint)pid, Filter = EVFILT_PROC, Flags = EV_ADD | EV_ONESHOT, FFlags = NOTE_EXIT };
                    if (kevent(s_kq, &change, 1, null, 0, null) == 0)
                    {
                        Watched.Add(pid);
                        Log.Write("info", $"waiting for process {pid}");
                    }
                    else
                    {
                        Log.Write("info", $"process {pid} is not running (errno {Marshal.GetLastPInvokeError()})");
                    }
                }
            }
            CheckEmpty();
        }

        private static void Loop(int heartbeatMs, Action heartbeat)
        {
            var timeout = new TimeSpec { Sec = heartbeatMs / 1000, NSec = (heartbeatMs % 1000) * 1000000 };
            long nextBeat = Environment.TickCount64 + heartbeatMs;
            while (true)
            {
                KEvent ev;
                int n = kevent(s_kq, null, 0, &ev, 1, &timeout);
                if (n > 0 && ev.Filter == EVFILT_PROC)
                {
                    int pid = (int)ev.Ident;
                    lock (Gate)
                        Watched.Remove(pid);
                    Log.Write("info", $"process {pid} exited");
                    CheckEmpty();
                }
                else if (n < 0 && Marshal.GetLastPInvokeError() != EINTR)
                {
                    Log.Write("error", "kevent failed: errno " + Marshal.GetLastPInvokeError());
                    Thread.Sleep(heartbeatMs);
                }

                if (Environment.TickCount64 >= nextBeat)
                {
                    heartbeat();
                    nextBeat = Environment.TickCount64 + heartbeatMs;
                }
            }
        }

        private static void CheckEmpty()
        {
            bool empty;
            lock (Gate)
                empty = Watched.Count == 0;
            if (s_bound && empty)
                s_quit("every game it was started for has exited");
        }
    }
}
