// Whether MacSpeechBackend would now choose something better than the system voice: a screen reader whose
// Prism plugin answers (a screen reader started after the game), or VoiceOver when it was asked for and now runs. The
// same search the backend makes at startup, in a throwaway Prism context, so the system voice keeps speaking
// until there is somewhere better to go. Speech thread only, like every other Prism call here.
using System;
using System.Collections.Generic;
using System.IO;
using NonVisualCalculus.Speech;
using NonVisualCalculus.Speech.Mac;

namespace Sommelier
{
    internal static class ReaderProbe
    {
        private static HashSet<string> s_builtIn;

        public static bool BetterBackendAvailable(bool preferVoiceOver)
        {
            try
            {
                return (preferVoiceOver && VoiceOverRuns()) || PluginAnswers();
            }
            catch (Exception ex)
            {
                Log.Write("warn", "screen reader probe failed: " + ex.Message);
                return false;
            }
        }

        private static bool PluginAnswers()
        {
            IntPtr builder = PrismNative.RegistryBuilderNew();
            if (builder == IntPtr.Zero)
                return false;
            int loaded = 0;
            foreach (string path in PluginPaths())
                if (PrismNative.RegistryBuilderAddLibrary(builder, path, out _) == PrismNative.PrismError.Ok)
                    loaded++;
            IntPtr registry = loaded > 0 ? PrismNative.RegistryFreeze(builder) : IntPtr.Zero;
            PrismNative.RegistryBuilderFree(builder);
            if (registry == IntPtr.Zero)
                return false;

            var config = new PrismNative.PrismConfig { Version = PrismNative.ConfigVersion, Registry = registry };
            IntPtr ctx = PrismNative.InitWithConfig(ref config);
            PrismNative.RegistryRelease(registry);
            if (ctx == IntPtr.Zero)
                return false;
            try
            {
                var builtIn = BuiltInNames();
                ulong count = (ulong)PrismNative.RegistryCount(ctx);
                for (ulong i = 0; i < count; i++)
                {
                    ulong id = PrismNative.RegistryIdAt(ctx, (UIntPtr)i);
                    if (builtIn.Contains(PrismNative.RegistryName(ctx, id) ?? ""))
                        continue;
                    IntPtr backend = PrismNative.RegistryCreate(ctx, id);
                    if (backend == IntPtr.Zero)
                        continue;
                    var err = PrismNative.BackendInitialize(backend);
                    PrismNative.BackendFree(backend);
                    if (err == PrismNative.PrismError.Ok || err == PrismNative.PrismError.AlreadyInitialized)
                        return true;
                }
                return false;
            }
            finally
            {
                PrismNative.Shutdown(ctx);
            }
        }

        // Prism's compiled-in backends, which the plugin path never picks. They do not change; read once.
        private static HashSet<string> BuiltInNames()
        {
            if (s_builtIn != null)
                return s_builtIn;
            var names = new HashSet<string>(StringComparer.Ordinal);
            IntPtr ctx = PrismNative.Init(IntPtr.Zero);
            if (ctx == IntPtr.Zero)
                return names;
            try
            {
                ulong count = (ulong)PrismNative.RegistryCount(ctx);
                for (ulong i = 0; i < count; i++)
                    names.Add(PrismNative.RegistryName(ctx, PrismNative.RegistryIdAt(ctx, (UIntPtr)i)) ?? "");
            }
            finally
            {
                PrismNative.Shutdown(ctx);
            }
            return s_builtIn = names;
        }

        // The places MacSpeechBackend looks: every *.dylib under ~/Library/Application Support/*/prism/.
        private static IEnumerable<string> PluginPaths()
        {
            string home = Environment.GetEnvironmentVariable("HOME");
            if (string.IsNullOrEmpty(home))
                home = Environment.GetFolderPath(Environment.SpecialFolder.Personal);
            string support = Path.Combine(home, "Library", "Application Support");
            if (!Directory.Exists(support))
                yield break;
            foreach (string app in Directory.EnumerateDirectories(support))
            {
                string dir = Path.Combine(app, "prism");
                if (!Directory.Exists(dir))
                    continue;
                string[] files;
                try
                {
                    files = Directory.GetFiles(dir, "*.dylib");
                }
                catch (Exception)
                {
                    continue;
                }
                foreach (string f in files)
                    yield return f;
            }
        }

        private static bool VoiceOverRuns()
        {
            IntPtr pool = ObjC.AutoreleasePoolPush();
            try
            {
                ObjC.LoadSpeechFrameworks();
                IntPtr running = ObjC.Send(
                    ObjC.Class("NSRunningApplication"),
                    ObjC.Sel("runningApplicationsWithBundleIdentifier:"),
                    ObjC.NSString("com.apple.VoiceOver"));
                return ObjC.Count(running) > 0;
            }
            finally
            {
                ObjC.AutoreleasePoolPop(pool);
            }
        }
    }
}
