namespace KSPSerialIO
{
    /// <summary>
    /// The config.xml switch of the HMI's SET TARGET key on its SCANSAT scene (KSPSerialIO.Hmi ScansatBridge.Act,
    /// KSPHMIFlight.ScansatAction): with <c>&lt;int name="HmiScansatTarget"&gt;1&lt;/int&gt;</c> the touch screen may set
    /// and clear SCANsat's landing target on the active vessel's body. Absent, 0 or anything but 1 and the scene is read
    /// only: ScansatAction answers "off" and SCANsat is not touched (the HMI's other control switches are off by
    /// default too). Plain C# without Unity types, so tools/plugin-shipreport-tests can test it.
    /// </summary>
    public static class HmiScansatTarget
    {
        public const string ConfigKey = "HmiScansatTarget";
        public const int Default = 0;

        /// <summary>True only for the value 1.</summary>
        public static bool Enabled(int setting) { return setting == 1; }
    }
}
