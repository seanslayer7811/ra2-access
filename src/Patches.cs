using System;
using System.Collections.Generic;
using DTAClient.DXGUI.Multiplayer;
using DTAClient.Online;
using HarmonyLib;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Input;
using Rampastring.XNAUI;
using Rampastring.XNAUI.Input;

namespace RA2Access
{
    internal static class Patches
    {
        /// <summary>Keys whose key-down the mod used; their release is hidden from the client too.</summary>
        private static readonly HashSet<Keys> swallowed = new HashSet<Keys>();
        private static readonly List<Keys> releasedThisFrame = new List<Keys>();

        public static void Apply()
        {
            Log.Write("Red Alert 2 Access " + typeof(Patches).Assembly.GetName().Version + " patching");
            var h = new Harmony("ra2access");
            h.Patch(AccessTools.Method(typeof(RKeyboard), "DoKeyDown"),
                prefix: new HarmonyMethod(typeof(Patches), nameof(KeyDownPrefix)));
            h.Patch(AccessTools.Method(typeof(RKeyboard), "DoKeyPress"),
                prefix: new HarmonyMethod(typeof(Patches), nameof(KeyPressPrefix)));
            h.Patch(AccessTools.Method(typeof(RKeyboard), "Update"),
                postfix: new HarmonyMethod(typeof(Patches), nameof(KeyboardUpdatePostfix)));
            h.Patch(AccessTools.Method(typeof(WindowManager), "Update"),
                postfix: new HarmonyMethod(typeof(Patches), nameof(WindowManagerUpdatePostfix)));
            h.Patch(AccessTools.Method(typeof(ChatListBox), "AddMessage", new[] { typeof(ChatMessage) }),
                postfix: new HarmonyMethod(typeof(Patches), nameof(ChatPostfix)));
            try
            {
                h.Patch(AccessTools.PropertyGetter(typeof(ClientCore.ClientConfiguration), "ExtraExeCommandLineParameters"),
                    postfix: new HarmonyMethod(typeof(Patches), nameof(GameParamsPostfix)));
            }
            catch (Exception e)
            {
                Log.Write("ERROR game params patch: " + e.Message);
            }
            Log.Write("patched");
        }

        /// <summary>Adds the in-game mod to the DLLs Syringe injects into gamemd.</summary>
        private static void GameParamsPostfix(ref string __result)
        {
            try
            {
                const string dll = "RA2AccessGame.dll";
                if (string.IsNullOrEmpty(__result) || __result.IndexOf(dll, StringComparison.OrdinalIgnoreCase) >= 0) return;
                string gameDir = System.IO.Path.GetDirectoryName(Log.Dir.TrimEnd('\\', '/'));
                string fresh = System.IO.Path.Combine(gameDir, "RA2AccessGame.new.dll");
                if (System.IO.File.Exists(fresh))
                {
                    try
                    {
                        System.IO.File.Copy(fresh, System.IO.Path.Combine(gameDir, dll), true);
                        System.IO.File.Delete(fresh);
                        Log.Write("game mod updated");
                    }
                    catch (Exception e) { Log.Write("game mod update failed: " + e.Message); }
                }
                if (!System.IO.File.Exists(System.IO.Path.Combine(gameDir, dll))) return;
                int at = __result.IndexOf("gamemd", StringComparison.OrdinalIgnoreCase);
                if (at < 0) return;
                __result = __result.Insert(at, "-i=" + dll + " ");
                Log.Write("game params: " + __result);
            }
            catch (Exception e)
            {
                Log.Write("ERROR game params: " + e.Message);
            }
        }

        private static bool KeyDownPrefix(Keys key)
        {
            try
            {
                if (Nav.OnKeyDown(key))
                {
                    swallowed.Add(key);
                    return false;
                }
            }
            catch (Exception e)
            {
                Log.Write("ERROR key " + key + ": " + e);
            }
            return true;
        }

        private static bool KeyPressPrefix(Keys key)
        {
            if (swallowed.Remove(key))
            {
                releasedThisFrame.Add(key);
                return false;
            }
            return true;
        }

        private static void KeyboardUpdatePostfix(RKeyboard __instance)
        {
            // Buttons with hotkeys look at PressedKeys directly; hide the keys the mod used.
            if (releasedThisFrame.Count == 0) return;
            foreach (Keys k in releasedThisFrame) __instance.PressedKeys.Remove(k);
            releasedThisFrame.Clear();
        }

        private static void WindowManagerUpdatePostfix(WindowManager __instance)
        {
            try
            {
                Nav.Tick(__instance);
            }
            catch (Exception e)
            {
                Log.Write("ERROR tick: " + e);
            }
        }

        private static void ChatPostfix(ChatListBox __instance, ChatMessage message)
        {
            try
            {
                Nav.OnChat(__instance, message);
            }
            catch (Exception e)
            {
                Log.Write("ERROR chat: " + e);
            }
        }
    }
}
