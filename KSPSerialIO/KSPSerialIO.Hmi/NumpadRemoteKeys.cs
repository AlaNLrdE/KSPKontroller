using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The numpad as a remote for the Raspberry Pi HMI, keys KSP 1 leaves unbound (only numpad + and - zoom the
    /// camera): * / step the HMI's flight scene forward / back, 8 toggles ORBIT's side view, 9 its system zoom and
    /// 0 the VESSEL drawing's mode, "." its REAL mode and back (0.19.15.0), Enter its 3D switch for FUEL / HEAT /
    /// STATE (0.19.17.0; the HMI keyboard's Ctrl+7 outside MAP VIEW; KSP 1 binds nothing to KeypadEnter), 6 / 7 the MAP VIEW scene's FOLLOW GAME / FREE camera and its focus (0.19.14.0) (the HMI keyboard's Ctrl+8 / Ctrl+9 / Ctrl+0; KSP ignores Ctrl, so
    /// Ctrl+digit on this keyboard would also fire action groups 8, 9 and 10), and 1-5 choose the HMI's skin
    /// (Ctrl+1..5 there: Classic, Apollo, Steampunk, KSP1, KSP2; 0.19.9.0), Ctrl + numpad 1-8 too (0.19.39.0). Each key moves a running count that
    /// the KSPHMIFlight service hands out as a stream; the Pi acts on the change between samples, so no press is
    /// lost between them and nothing has to be acknowledged. The counts are static: they survive scene loads, so a
    /// reconnecting Pi only takes its first sample as the baseline. Read only while KSP has the keyboard focus;
    /// with Num Lock off Windows reports the arrow keys instead of numpad 8 / 9 / 0.
    /// Off by default since 0.19.37.0 (user, 2026-12-05: the touch screen runs the HMI and these keys interfered with
    /// the game): only with HmiNumpadRemote = 1 in config.xml (KSPSerialIO.HmiNumpadRemote). Ctrl + numpad 1-8 choose
    /// the skin either way (0.19.39.0, user 2026-12-11; 6-8 the Terminal, 8-bit and 16-bit skins): with the remote off
    /// they are the only keys read, and while Ctrl is held no other numpad key is counted.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Flight, false)]
    public class NumpadRemoteKeys : MonoBehaviour
    {
        private static int steps, side, system, vessel, skin, skins, mapFollow, mapFocus, real, view;
        private static bool loggedOff;

        /// <summary>Next-scene presses minus previous-scene presses since KSP started.</summary>
        public static int Steps { get { return steps; } }

        /// <summary>All counts, format v1: "v1 steps=N side=N system=N vessel=N skin=K skins=N map=N focus=N" (skin:
        /// the last skin key pressed, 1-8, 0 before any; skins: how many skin presses so far; map / focus: numpad 6 / 7,
        /// the MAP VIEW scene's FOLLOW GAME / FREE toggle and focus step, 0.19.14.0; real: always 0 since 0.19.17.0
        /// (numpad "." is KSP's NAVBALL_TOGGLE); view: numpad Enter, the VESSEL 3D switch, 0.19.17.0).</summary>
        public static string Report
        {
            get
            {
                return "v1 steps=" + steps + " side=" + side + " system=" + system + " vessel=" + vessel + " skin=" + skin +
                       " skins=" + skins + " map=" + mapFollow + " focus=" + mapFocus + " real=" + real +
                       " view=" + view;
            }
        }

        private static readonly KeyCode[] skinKeys = {
            KeyCode.Keypad1, KeyCode.Keypad2, KeyCode.Keypad3, KeyCode.Keypad4, KeyCode.Keypad5, KeyCode.Keypad6,
            KeyCode.Keypad7, KeyCode.Keypad8 };

        /// <summary>Logs once when the remote is off (SettingsNStuff reads config.xml at the main menu); the component
        /// stays enabled for the Ctrl + numpad skin keys.</summary>
        public void Awake()
        {
            if (HmiNumpadRemote.Enabled(SettingsNStuff.HmiNumpadRemote)) return;
            if (!loggedOff)
                Debug.Log("KSPSerialIO.Hmi: numpad remote off (HmiNumpadRemote is not 1 in config.xml); Ctrl + numpad 1-8 still choose the HMI skin");
            loggedOff = true;
        }

        /// <summary>Counts the presses, once per frame while KSP has the keyboard focus: the skin keys always, the
        /// rest only with the remote on and Ctrl up.</summary>
        public void Update()
        {
            bool remote = HmiNumpadRemote.Enabled(SettingsNStuff.HmiNumpadRemote);
            bool ctrl = Input.GetKey(KeyCode.LeftControl) || Input.GetKey(KeyCode.RightControl);
            for (int i = 0; i < skinKeys.Length; ++i)
            {
                if (!Input.GetKeyDown(skinKeys[i])) continue;
                int k = HmiNumpadRemote.SkinFor(i + 1, ctrl, remote);
                if (k > 0) { skin = k; ++skins; }
            }
            if (!remote || ctrl) return;
            if (Input.GetKeyDown(KeyCode.KeypadMultiply)) ++steps;
            if (Input.GetKeyDown(KeyCode.KeypadDivide)) --steps;
            if (Input.GetKeyDown(KeyCode.Keypad8)) ++side;
            if (Input.GetKeyDown(KeyCode.Keypad9)) ++system;
            if (Input.GetKeyDown(KeyCode.Keypad0)) ++vessel;
            if (Input.GetKeyDown(KeyCode.Keypad6)) ++mapFollow;
            if (Input.GetKeyDown(KeyCode.Keypad7)) ++mapFocus;
            // Numpad "." (real=, 0.19.15.0) is no longer counted: it is KSP's NAVBALL_TOGGLE (user, 2026-12-04);
            // real stays 0 in the report so older HMIs parse it.
            if (Input.GetKeyDown(KeyCode.KeypadEnter)) ++view;
        }
    }
}
