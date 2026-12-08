using System;
using System.IO;

namespace RA2Access
{
    /// <summary>Plain text log next to the mod DLL (the client's Resources folder).</summary>
    internal static class Log
    {
        private static readonly object locker = new object();
        private static string path;

        /// <summary>The client's Resources folder, where the mod files live.</summary>
        public static string Dir { get; set; } = AppDomain.CurrentDomain.BaseDirectory;

        public static void Write(string line)
        {
            lock (locker)
            {
                try
                {
                    if (path == null)
                    {
                        path = Path.Combine(Dir, "RA2Access.log");
                        File.WriteAllText(path, "Red Alert 2 Access log " + DateTime.Now + Environment.NewLine);
                    }
                    File.AppendAllText(path, DateTime.Now.ToString("HH:mm:ss.fff") + " " + line + Environment.NewLine);
                }
                catch { }
            }
        }
    }
}
