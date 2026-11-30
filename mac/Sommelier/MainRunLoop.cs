// The process's main run loop, which the speech thread (the main thread) turns while it waits for commands.
// The system voice (Speech/Mac, from Non-Visual Calculus) was written for a game's main thread, where the engine
// keeps the run loop going; AVSpeech's renders and the audio engine's work posted to the main queue only run when
// it turns. Without it, every streamed line stalls and is abandoned after five seconds.
using System;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Sommelier
{
    internal static unsafe class MainRunLoop
    {
        private const string CoreFoundation = "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation";

        [DllImport(CoreFoundation)]
        private static extern IntPtr CFRunLoopGetMain();

        [DllImport(CoreFoundation)]
        private static extern int CFRunLoopRunInMode(IntPtr mode, double seconds, byte returnAfterSourceHandled);

        [DllImport(CoreFoundation)]
        private static extern void CFRunLoopStop(IntPtr runLoop);

        [DllImport(CoreFoundation)]
        private static extern void CFRunLoopWakeUp(IntPtr runLoop);

        [DllImport(CoreFoundation)]
        private static extern IntPtr CFRunLoopSourceCreate(IntPtr allocator, nint order, SourceContext* context);

        [DllImport(CoreFoundation)]
        private static extern void CFRunLoopAddSource(IntPtr runLoop, IntPtr source, IntPtr mode);

        [DllImport(CoreFoundation)]
        private static extern void CFRunLoopSourceSignal(IntPtr source);

        // CFRunLoopSourceContext, version 0: only perform is used.
        [StructLayout(LayoutKind.Sequential)]
        private struct SourceContext
        {
            public nint Version;
            public IntPtr Info, Retain, Release, CopyDescription, Equal, Hash, Schedule, Cancel;
            public delegate* unmanaged<IntPtr, void> Perform;
        }

        [DllImport("libc")]
        private static extern int pthread_main_np();

        private static IntPtr s_loop;
        private static IntPtr s_mode;
        private static IntPtr s_wake;

        /// <summary>Set up on the main thread. False (and nothing to turn) on any other thread.</summary>
        public static bool Install()
        {
            if (pthread_main_np() == 0)
                return false;
            IntPtr cf = NativeLibrary.Load(CoreFoundation);
            s_mode = Marshal.ReadIntPtr(NativeLibrary.GetExport(cf, "kCFRunLoopDefaultMode"));
            s_loop = CFRunLoopGetMain();
            // Wake signals this source. A signal stays pending until the run loop next runs, so a Wake that lands
            // just before Run still ends that Run at once (CFRunLoopStop alone is lost when the loop is not
            // running). The source also keeps the mode from being empty, which would make Run return at once.
            var context = new SourceContext { Perform = &Woken };
            s_wake = CFRunLoopSourceCreate(IntPtr.Zero, 0, &context);
            CFRunLoopAddSource(s_loop, s_wake, s_mode);
            return true;
        }

        /// <summary>Turn the run loop for up to <paramref name="seconds"/>, or until <see cref="Wake"/>.</summary>
        public static void Run(double seconds) => CFRunLoopRunInMode(s_mode, seconds, 0);

        /// <summary>From any thread: end the current or the next <see cref="Run"/> at once.</summary>
        public static void Wake()
        {
            if (s_wake == IntPtr.Zero)
                return;
            CFRunLoopSourceSignal(s_wake);
            CFRunLoopWakeUp(s_loop);
        }

        // Runs inside Run, on the main thread, so the stop applies to that Run.
        [UnmanagedCallersOnly]
        private static void Woken(IntPtr info) => CFRunLoopStop(s_loop);
    }
}
