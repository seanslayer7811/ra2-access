using System;
using System.Runtime.CompilerServices;

namespace RA2Access
{
    /// <summary>
    /// Called by RA2AccessBoot (the AppDomainManager named in clientdx.exe.config) before the
    /// client's own code runs. Waits for the client's GUI library to load, then patches.
    /// </summary>
    public static class Loader
    {
        private static bool patched;

        public static void Init(string dir)
        {
            Log.Dir = dir;
            AppDomain.CurrentDomain.AssemblyLoad += OnAssemblyLoad;
            KeepInstalled.Start(dir);
        }

        private static void OnAssemblyLoad(object sender, AssemblyLoadEventArgs args)
        {
            if (patched) return;
            if (args.LoadedAssembly.GetName().Name != "ClientGUI") return;
            patched = true;
            Start();
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static void Start()
        {
            try
            {
                Patches.Apply();
            }
            catch (Exception e)
            {
                Log.Write("ERROR patching: " + e);
            }
        }
    }
}
