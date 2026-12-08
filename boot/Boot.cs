using System;
using System.IO;
using System.Reflection;

namespace RA2AccessBoot
{
    /// <summary>
    /// Named in clientdx.exe.config as the AppDomainManager. Loads RA2Access.dll from memory
    /// so the file is never locked and can be updated while the client runs.
    /// </summary>
    public sealed class Boot : AppDomainManager
    {
        public override void InitializeNewDomain(AppDomainSetup appDomainInfo)
        {
            base.InitializeNewDomain(appDomainInfo);
            string dir = Path.GetDirectoryName(typeof(Boot).Assembly.Location);
            try
            {
                byte[] raw = File.ReadAllBytes(Path.Combine(dir, "RA2Access", "RA2Access.dll"));
                Assembly mod = Assembly.Load(raw);
                mod.GetType("RA2Access.Loader").GetMethod("Init").Invoke(null, new object[] { dir });
            }
            catch (Exception e)
            {
                try { File.WriteAllText(Path.Combine(dir, "RA2Access_boot_error.log"), e.ToString()); } catch { }
            }
        }
    }
}
