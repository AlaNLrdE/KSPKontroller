// KSPSerialIO SerialPortList: which serial ports the link supervisor probes on Windows, under Steam Proton (an empty
// SERIALCOMM registry key) and on native Linux (/dev/ttyACM*), 0.19.39.0.
using System;
using System.Collections.Generic;
using KSPSerialIO;

internal static partial class Program
{
    private static KeyValuePair<string, string> Reg(string name, string port)
    {
        return new KeyValuePair<string, string>(name, port);
    }

    private static string Join(List<string> ports) { return string.Join(",", ports); }

    private static void SerialPorts()
    {
        bool listed;
        int portNamesCalls = 0;
        Func<string[]> names = () => { ++portNamesCalls; return new[] { "COM3", "COM4", "BthModem0" }; };
        var none = new string[0];

        // Windows: the registry wins, Bluetooth values are skipped, GetPortNames is never asked.
        var reg = new List<KeyValuePair<string, string>> { Reg(@"\Device\USBSER000", "COM5"), Reg(@"\Device\BthModem0", "COM7"),
                                                           Reg(@"\Device\Serial0", "COM1"), Reg(@"\Device\USBSER001", "COM5") };
        var p = SerialPortList.Present(reg, names, none, out listed);
        Check(Join(p) == "COM5,COM1" && listed && portNamesCalls == 0, "registry ports without Bluetooth: " + Join(p));

        // Proton: the key exists but is empty, so GetPortNames is used (before 0.19.39.0 this meant no port at all).
        p = SerialPortList.Present(new List<KeyValuePair<string, string>>(), names, none, out listed);
        Check(Join(p) == "COM3,COM4" && listed && portNamesCalls == 1, "empty registry falls back: " + Join(p));

        // Key missing, GetPortNames failing: nothing listed, so the caller still tries its configured port.
        p = SerialPortList.Present(null, () => null, none, out listed);
        Check(p.Count == 0 && !listed, "no source answered");

        // A registry with only Bluetooth values is an answer: no fallback that would probe the Bluetooth COM names.
        p = SerialPortList.Present(new List<KeyValuePair<string, string>> { Reg(@"\Device\BthModem0", "COM7") }, names, none, out listed);
        Check(p.Count == 0 && listed && portNamesCalls == 1, "Bluetooth-only registry: " + Join(p));

        // Native Linux: Mono's GetPortNames may omit ttyACM; the /dev nodes are added without duplicates.
        p = SerialPortList.Present(null, () => new[] { "/dev/ttyS0", "/dev/ttyUSB0" },
                                   new[] { "/dev/ttyACM0", "/dev/ttyUSB0" }, out listed);
        Check(Join(p) == "/dev/ttyS0,/dev/ttyUSB0,/dev/ttyACM0" && listed, "Linux devices: " + Join(p));
        p = SerialPortList.Present(null, () => null, new[] { "/dev/ttyACM0" }, out listed);
        Check(Join(p) == "/dev/ttyACM0" && listed, "Linux devices alone: " + Join(p));
    }
}
