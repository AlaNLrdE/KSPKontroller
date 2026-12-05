using System;
using System.Globalization;

namespace KSPSerialIO
{
    /// <summary>
    /// The HMI's facility command on the scene context port (UDP 50002, docs/hmi.rst "Facility commands"): open a
    /// Space Center building or go back to the Space Center, as the touch screen's buttons ask. Plain C# without
    /// Unity types, so tools/plugin-shipreport-tests can test the text and the decision table; HmiContext does the
    /// KSP side on Unity's main thread.
    ///
    /// Request: <c>KSPHMI/1 GO &lt;nonce&gt; &lt;target&gt;[ confirm]</c>; reply: <c>KSPHMI/1 GO &lt;nonce&gt;
    /// &lt;status&gt;[ &lt;reason&gt;]</c>, one datagram each. The nonce is 1-10 decimal digits (below 2^32) and the
    /// reply echoes it. Statuses: ok, disabled (HmiSceneCommands is not 1 in config.xml), invalid (unknown target),
    /// refused (not from this scene), busy (a dialog or lock: the stock UI would not take the click now), unsaved (the
    /// editor craft has unsaved changes: send again with confirm, KSP's own exit dialog then asks on the PC), failed.
    /// Reasons are one lowercase word or words joined by '_'.
    /// </summary>
    public static class HmiSceneCommand
    {
        public const string Prefix = "KSPHMI/1 GO ";

        /// <summary>Every target, the same names as the context reply's scenes (launchpad / runway: the launch
        /// site's vessel selection dialog).</summary>
        public static readonly string[] Targets =
        {
            "space_center", "vab", "sph", "launchpad", "runway", "tracking_station", "mission_control",
            "astronaut_complex", "research", "administration"
        };

        /// <summary>The Space Center's facility dialogs (they open over the SPACECENTER scene).</summary>
        public static readonly string[] Dialogs = { "mission_control", "astronaut_complex", "research", "administration" };

        public sealed class Request
        {
            public uint Nonce;
            public string Target = "";
            public bool Confirm;
            /// <summary>False when the target is not one of Targets (the reply is "invalid").</summary>
            public bool Known;
        }

        /// <summary>A GO request, or null for anything else (no reply at all: not this protocol, or no nonce).</summary>
        public static Request Parse(string text)
        {
            if (text == null || text.Length > 128 || !text.StartsWith(Prefix, StringComparison.Ordinal)) return null;
            string[] f = text.Substring(Prefix.Length).Split(' ');
            if (f.Length < 2 || f.Length > 3) return null;
            if (f[0].Length < 1 || f[0].Length > 10) return null;
            foreach (char ch in f[0])
                if (ch < '0' || ch > '9') return null;
            ulong nonce;
            if (!ulong.TryParse(f[0], NumberStyles.None, CultureInfo.InvariantCulture, out nonce) || nonce > uint.MaxValue)
                return null;
            var r = new Request { Nonce = (uint)nonce, Target = f[1] };
            if (f.Length == 3)
            {
                if (f[2] != "confirm") return new Request { Nonce = r.Nonce, Target = r.Target, Known = false };
                r.Confirm = true;
            }
            r.Known = Array.IndexOf(Targets, r.Target) >= 0;
            return r;
        }

        /// <summary>The reply text: "KSPHMI/1 GO 17 ok" or "KSPHMI/1 GO 17 busy dialog".</summary>
        public static string Reply(uint nonce, string status, string reason)
        {
            string s = Prefix + nonce.ToString(CultureInfo.InvariantCulture) + " " + status;
            return string.IsNullOrEmpty(reason) ? s : s + " " + reason;
        }

        /// <summary>What a request asks the game to do, from where the game is.</summary>
        public enum Action { Refuse, Here, OpenBuilding, CloseDialog, CloseLaunchDialog, LeaveEditor, LeaveTrackingStation }

        /// <summary>
        /// The decision table. <paramref name="place"/> is the context scene ("space_center", a dialog such as
        /// "mission_control", "vab", "sph", "tracking_station", or anything else such as "flight" / "mainmenu");
        /// <paramref name="launchDialog"/>: the launch site's vessel selection is open over the Space Center.
        /// Only SPACECENTER, EDITOR and TRACKSTATION take commands; never flight. <paramref name="reason"/> names a
        /// refusal.
        /// </summary>
        public static Action Plan(string place, bool launchDialog, string target, out string reason)
        {
            reason = "";
            bool dialog = Array.IndexOf(Dialogs, place) >= 0;
            if (place == "space_center")
            {
                if (launchDialog)
                {
                    if (target == "space_center") return Action.CloseLaunchDialog;
                    reason = "launch_dialog";
                    return Action.Refuse;
                }
                if (target == "space_center") return Action.Here;
                return Action.OpenBuilding;
            }
            if (dialog)
            {
                if (target == place) return Action.Here;
                if (target == "space_center") return Action.CloseDialog;
                reason = "facility_open";
                return Action.Refuse;
            }
            if (place == "vab" || place == "sph")
            {
                if (target == place) return Action.Here;
                if (target == "space_center") return Action.LeaveEditor;
                reason = "leave_the_editor_first";
                return Action.Refuse;
            }
            if (place == "tracking_station")
            {
                if (target == place) return Action.Here;
                if (target == "space_center") return Action.LeaveTrackingStation;
                reason = "leave_the_tracking_station_first";
                return Action.Refuse;
            }
            reason = "scene";
            return Action.Refuse;
        }
    }
}
