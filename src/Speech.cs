using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Speech.Synthesis;

namespace RA2Access
{
    /// <summary>Speaks through NVDA, or through the Windows voice when NVDA is not running.</summary>
    internal static class Speech
    {
        [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr LoadLibraryW(string path);

        [DllImport("nvdaControllerClient", CharSet = CharSet.Unicode)]
        private static extern int nvdaController_speakText(string text);

        [DllImport("nvdaControllerClient")]
        private static extern int nvdaController_cancelSpeech();

        [DllImport("nvdaControllerClient")]
        private static extern int nvdaController_testIfRunning();

        private static bool loaded;
        private static bool triedInit;
        private static SpeechSynthesizer sapi;
        private static string lastText = "";
        private static int lastTick;

        private static void Init()
        {
            triedInit = true;
            string dll = Path.Combine(Log.Dir, "nvdaControllerClient.dll");
            if (File.Exists(dll))
            {
                loaded = LoadLibraryW(dll) != IntPtr.Zero;
                Log.Write(loaded ? "NVDA client loaded" : "ERROR could not load " + dll + " error " + Marshal.GetLastWin32Error());
            }
            else
            {
                Log.Write("nvdaControllerClient.dll missing, Windows voice only");
            }
        }

        private static bool NvdaRunning()
        {
            if (!loaded) return false;
            try { return nvdaController_testIfRunning() == 0; }
            catch { return false; }
        }

        /// <summary>Speak text. interrupt=true stops what is being said first.</summary>
        public static void Say(string text, bool interrupt = true)
        {
            if (string.IsNullOrWhiteSpace(text)) return;
            if (!triedInit) Init();
            text = text.Trim();
            int now = Environment.TickCount;
            if (text == lastText && now - lastTick < 150) return;
            lastText = text;
            lastTick = now;
            Log.Write("SPOKEN " + text);
            try
            {
                if (NvdaRunning())
                {
                    if (interrupt) nvdaController_cancelSpeech();
                    nvdaController_speakText(text);
                    return;
                }
                if (sapi == null)
                {
                    sapi = new SpeechSynthesizer();
                    sapi.Rate = 3;
                }
                if (interrupt) sapi.SpeakAsyncCancelAll();
                sapi.SpeakAsync(text);
            }
            catch (Exception e)
            {
                Log.Write("ERROR speak: " + e.Message);
            }
        }

        public static void Stop()
        {
            try
            {
                if (NvdaRunning()) nvdaController_cancelSpeech();
                else if (sapi != null) sapi.SpeakAsyncCancelAll();
            }
            catch { }
        }
    }
}
