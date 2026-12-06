using System;
using System.Globalization;

namespace KSPSerialIO
{
    /// <summary>
    /// The HMI's facility command on the scene context port (UDP 50002, docs/hmi.rst "Facility commands"): open a
    /// Space Center building or go back to the Space Center, as the touch screen's buttons ask, or (0.19.36.0) launch
    /// the editor's craft as the editor's own Launch button does. Plain C# without
    /// Unity types, so tools/plugin-shipreport-tests can test the text and the decision table; HmiContext does the
    /// KSP side on Unity's main thread.
    ///
    /// Request: <c>KSPHMI/1 GO &lt;nonce&gt; &lt;target&gt;[ confirm]</c>; reply: <c>KSPHMI/1 GO &lt;nonce&gt;
    /// &lt;status&gt;[ &lt;reason&gt;]</c>, one datagram each. The nonce is 1-10 decimal digits (below 2^32) and the
    /// reply echoes it. Statuses: ok, disabled (HmiSceneCommands is not 1 in config.xml), invalid (unknown target),
    /// refused (not from this scene), busy (a dialog or lock: the stock UI would not take the click now), unsaved (the
    /// editor craft has unsaved changes: send again with confirm, KSP's own exit dialog then asks on the PC), failed.
    /// Reasons are one lowercase word or words joined by '_'. Target <c>launch</c> (only in the VAB / SPH, and only
    /// with confirm: the HMI arms it first) presses the editor's Launch button; see LaunchCheck.
    /// </summary>
    public static class HmiSceneCommand
    {
        public const string Prefix = "KSPHMI/1 GO ";

        /// <summary>Every target, the same names as the context reply's scenes (launchpad / runway: the launch
        /// site's vessel selection dialog), plus launch (the editor's Launch button).</summary>
        public static readonly string[] Targets =
        {
            "space_center", "vab", "sph", "launchpad", "runway", "tracking_station", "mission_control",
            "astronaut_complex", "research", "administration", "launch"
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
        public enum Action
        {
            Refuse, Here, OpenBuilding, CloseDialog, CloseLaunchDialog, LeaveEditor, LeaveTrackingStation, Launch
        }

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
            if (target == "launch")
            {
                // The editor's Launch button: the VAB launches to the launch pad, the SPH to the runway (the game
                // picks the site, as for the button). Nowhere else, never from flight.
                if (place == "vab" || place == "sph") return Action.Launch;
                reason = "not_in_editor";
                return Action.Refuse;
            }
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

        /// <summary>
        /// Whether a planned launch may press the editor's Launch button now; the reply status, "ok" meaning press it.
        /// <paramref name="hasParts"/>: the editor's ship has parts (KSP keeps the button locked with none);
        /// <paramref name="dialog"/>: a PopupDialog is open (a stock pre-flight warning, the launch site's "occupied"
        /// dialog...); <paramref name="buttonUsable"/>: the button is interactable and EDITOR_LAUNCH is not locked;
        /// <paramref name="confirm"/>: the request carried confirm (the HMI's second, ARMED press). The game's own
        /// checks and dialogs still run after "ok": the button only starts them.
        /// </summary>
        public static string LaunchCheck(bool hasParts, bool dialog, bool buttonUsable, bool confirm, out string reason)
        {
            reason = "";
            if (!hasParts) { reason = "empty_craft"; return "refused"; }
            if (dialog) { reason = "dialog"; return "busy"; }
            if (!buttonUsable) { reason = "locked"; return "busy"; }
            if (!confirm) { reason = "confirm_required"; return "refused"; }
            return "ok";
        }
    }
}
