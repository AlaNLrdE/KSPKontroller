using System;
using System.Collections.Generic;

namespace KSPSerialIO
{
    /// <summary>
    /// Merges the serial port sources of KSPIO.BuildCandidates into the list of ports present. Plain C# without Unity
    /// or Win32 types, so tools/plugin-shipreport-tests can test it (0.19.39.0, Linux PC host, 2026-12-06).
    /// <list type="number">
    /// <item>The registry key HKLM\HARDWARE\DEVICEMAP\SERIALCOMM (Windows, and wine under Steam Proton). A value whose
    /// name contains "Bth" is a Bluetooth modem: it opens fine but never answers, so it is skipped.</item>
    /// <item>SerialPort.GetPortNames(), only when the registry key is missing, unreadable or empty (Proton may create
    /// the key without any value; before 0.19.39.0 an empty key meant "no port at all").</item>
    /// <item>The Linux device nodes /dev/ttyACM* and /dev/ttyUSB* (native KSP.x86_64): the UNO R4 is /dev/ttyACM0,
    /// and an old Mono's GetPortNames lists only /dev/ttyS* and /dev/ttyUSB*.</item>
    /// </list>
    /// </summary>
    public static class SerialPortList
    {
        /// <summary>
        /// The ports present, in source order without duplicates. <paramref name="registry"/> holds the
        /// (value name, port name) pairs of the SERIALCOMM key, or is null when the key is missing or unreadable.
        /// <paramref name="portNames"/> is called only when the registry lists nothing; it returns null when it failed.
        /// <paramref name="devices"/> are the Unix device nodes (empty on Windows and under Proton). <paramref name="listed"/>
        /// tells whether any source answered: when none did, the caller still tries its configured port.
        /// </summary>
        public static List<string> Present(IList<KeyValuePair<string, string>> registry, Func<string[]> portNames,
                                           IList<string> devices, out bool listed)
        {
            List<string> present = new List<string>();
            listed = false;
            if (registry != null && registry.Count > 0)
            {
                listed = true;
                foreach (KeyValuePair<string, string> value in registry)
                    if (value.Value != null && !IsBluetooth(value.Key)) Add(present, value.Value);
            }
            else if (portNames != null)
            {
                string[] names = portNames();
                if (names != null)
                {
                    listed = true;
                    foreach (string n in names) if (n != null && !IsBluetooth(n)) Add(present, n);
                }
            }
            if (devices != null)
                foreach (string d in devices)
                {
                    if (String.IsNullOrEmpty(d)) continue;
                    listed = true;
                    Add(present, d);
                }
            return present;
        }

        /// <summary>True when a registry value name or port name marks a Bluetooth serial port.</summary>
        public static bool IsBluetooth(string name)
        {
            return name != null && name.IndexOf("Bth", StringComparison.OrdinalIgnoreCase) >= 0;
        }

        private static void Add(List<string> present, string name)
        {
            if (!present.Contains(name)) present.Add(name);
        }
    }
}
