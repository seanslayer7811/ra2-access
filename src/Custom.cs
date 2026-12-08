using System.Collections.Generic;
using DTAClient.Domain.Multiplayer;

namespace RA2Access
{
    /// <summary>Spoken text for list items that the client draws from data instead of text.</summary>
    internal static class Custom
    {
        public static string TagText(object tag)
        {
            if (tag is GenericHostedGame g)
            {
                var parts = new List<string>();
                parts.Add(string.IsNullOrEmpty(g.RoomName) ? "game" : g.RoomName);
                int players = g.Players == null ? 0 : g.Players.Length;
                parts.Add(players + " of " + g.MaxPlayers + " players");
                if (!string.IsNullOrEmpty(g.Map)) parts.Add(g.Map);
                if (!string.IsNullOrEmpty(g.GameMode)) parts.Add(g.GameMode);
                if (!string.IsNullOrEmpty(g.HostName)) parts.Add("host " + g.HostName);
                if (g.Locked) parts.Add("locked");
                if (g.Passworded) parts.Add("password");
                if (g.Incompatible) parts.Add("incompatible");
                if (g.IsLoadedGame) parts.Add("saved game");
                return string.Join(", ", parts);
            }
            string s = tag as string;
            if (s != null) return s;
            return "";
        }
    }
}
