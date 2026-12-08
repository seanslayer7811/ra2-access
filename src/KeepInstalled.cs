using System;
using System.IO;

namespace RA2Access
{
    /// <summary>
    /// Keeps the mod installed across CnCNet client updates. An update downloads new files into
    /// the game's Updater folder, starts the second-stage updater and exits; the second stage then
    /// copies the files over the game once the client is gone. The client config files are among
    /// them whenever they differ from the server's (and ours always do), which would drop the two
    /// lines that load the mod. So when the client exits, the staged config files get the lines
    /// first, and the second stage copies them in already patched.
    /// </summary>
    internal static class KeepInstalled
    {
        private const string Lines =
            "    <appDomainManagerAssembly value=\"RA2AccessBoot, Version=1.0.0.0, Culture=neutral, PublicKeyToken=null\" />\r\n" +
            "    <appDomainManagerType value=\"RA2AccessBoot.Boot\" />";

        private static string resDir;

        public static void Start(string resourcesDir)
        {
            resDir = resourcesDir;
            AppDomain.CurrentDomain.ProcessExit += (s, e) => Run("client exit");
        }

        private static void Run(string why)
        {
            try
            {
                string gameDir = Path.GetDirectoryName(resDir.TrimEnd('\\'));
                string staged = Path.Combine(gameDir, "Updater");
                if (Directory.Exists(staged))
                {
                    foreach (string cfg in Directory.GetFiles(staged, "client*.exe.config", SearchOption.AllDirectories))
                    {
                        // keep the new original for uninstall.ps1
                        string live = Path.Combine(resDir, Path.GetFileName(cfg));
                        if (!File.ReadAllText(cfg).Contains("appDomainManagerType"))
                            File.Copy(cfg, live + ".ra2access-backup", true);
                        if (Patch(cfg)) Log.Write("update: patched staged " + cfg + " (" + why + ")");
                    }
                }
                foreach (string cfg in Directory.GetFiles(resDir, "client*.exe.config"))
                    if (Patch(cfg)) Log.Write("update: patched " + cfg);
            }
            catch (Exception e)
            {
                Log.Write("ERROR keeping the mod installed: " + e.Message);
            }
        }

        /// <summary>Adds the mod's two lines to a client config file that lacks them.</summary>
        private static bool Patch(string path)
        {
            string text = File.ReadAllText(path);
            if (text.Contains("appDomainManagerType")) return false;
            if (text.Contains("<runtime>")) text = text.Replace("<runtime>", "<runtime>\r\n" + Lines);
            else if (text.Contains("</configuration>")) text = text.Replace("</configuration>", "  <runtime>\r\n" + Lines + "\r\n  </runtime>\r\n</configuration>");
            else return false;
            File.WriteAllText(path, text);
            return true;
        }
    }
}
