using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The numpad's * and / keys (unbound in KSP 1) as a remote for the Raspberry Pi HMI's flight scenes: * steps to
    /// the next scene, / to the previous one. Each press moves a running count (+1 / -1) that the KSPHMIFlight
    /// service hands out as a stream; the Pi steps by the change between samples, so no press is lost between them
    /// and nothing has to be acknowledged. The count is static: it survives scene loads, so a reconnecting Pi only
    /// takes its first sample as the baseline. Only read while KSP has the keyboard focus.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Flight, false)]
    public class NumpadSceneKeys : MonoBehaviour
    {
        private static int steps;

        /// <summary>The running count: next-scene presses minus previous-scene presses since KSP started.</summary>
        public static int Steps { get { return steps; } }

        /// <summary>Counts the presses, once per frame while KSP has the keyboard focus.</summary>
        public void Update()
        {
            if (Input.GetKeyDown(KeyCode.KeypadMultiply)) ++steps;
            if (Input.GetKeyDown(KeyCode.KeypadDivide)) --steps;
        }
    }
}
