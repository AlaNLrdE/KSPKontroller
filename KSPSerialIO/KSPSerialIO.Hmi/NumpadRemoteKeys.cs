using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The numpad as a remote for the Raspberry Pi HMI, keys KSP 1 leaves unbound (only numpad + and - zoom the
    /// camera): * / step the HMI's flight scene forward / back, 8 toggles ORBIT's side view, 9 its system zoom and
    /// 0 the VESSEL panel's fuel / heat view (the HMI keyboard's Ctrl+8 / Ctrl+9 / Ctrl+0; KSP ignores Ctrl, so
    /// Ctrl+digit on this keyboard would also fire action groups 8, 9 and 10), and 1-5 choose the HMI's skin
    /// (Ctrl+1..5 there: Classic, Apollo, Steampunk, KSP1, KSP2; 0.19.9.0). Each key moves a running count that
    /// the KSPHMIFlight service hands out as a stream; the Pi acts on the change between samples, so no press is
    /// lost between them and nothing has to be acknowledged. The counts are static: they survive scene loads, so a
    /// reconnecting Pi only takes its first sample as the baseline. Read only while KSP has the keyboard focus;
    /// with Num Lock off Windows reports the arrow keys instead of numpad 8 / 9 / 0.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Flight, false)]
    public class NumpadRemoteKeys : MonoBehaviour
    {
        private static int steps, side, system, vessel, skin, skins;

        /// <summary>Next-scene presses minus previous-scene presses since KSP started.</summary>
        public static int Steps { get { return steps; } }

        /// <summary>All counts, format v1: "v1 steps=N side=N system=N vessel=N skin=K skins=N" (skin: the last
        /// numpad 1-5 pressed, 0 before any; skins: how many skin presses so far).</summary>
        public static string Report
        {
            get
            {
                return "v1 steps=" + steps + " side=" + side + " system=" + system + " vessel=" + vessel + " skin=" + skin +
                       " skins=" + skins;
            }
        }

        /// <summary>Counts the presses, once per frame while KSP has the keyboard focus.</summary>
        public void Update()
        {
            if (Input.GetKeyDown(KeyCode.KeypadMultiply)) ++steps;
            if (Input.GetKeyDown(KeyCode.KeypadDivide)) --steps;
            if (Input.GetKeyDown(KeyCode.Keypad8)) ++side;
            if (Input.GetKeyDown(KeyCode.Keypad9)) ++system;
            if (Input.GetKeyDown(KeyCode.Keypad0)) ++vessel;
            KeyCode[] skinKeys = { KeyCode.Keypad1, KeyCode.Keypad2, KeyCode.Keypad3, KeyCode.Keypad4, KeyCode.Keypad5 };
            for (int i = 0; i < skinKeys.Length; ++i)
                if (Input.GetKeyDown(skinKeys[i])) { skin = i + 1; ++skins; }
        }
    }
}
