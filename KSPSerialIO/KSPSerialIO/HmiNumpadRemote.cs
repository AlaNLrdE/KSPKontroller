namespace KSPSerialIO
{
    /// <summary>
    /// The config.xml switch of the numpad scene remote (KSPSerialIO.Hmi NumpadRemoteKeys): with
    /// <c>&lt;int name="HmiNumpadRemote"&gt;1&lt;/int&gt;</c> the plugin reads numpad * / 0-9 Enter in flight and hands
    /// the counts to the HMI. Off by default since 0.19.37.0 (user, 2026-12-05: the touch screen runs the HMI's scenes
    /// and those keys interfered with the game): absent, 0 or anything but 1 and the plugin never reads those keys.
    /// Plain C# without Unity types, so tools/plugin-shipreport-tests can test it.
    /// </summary>
    public static class HmiNumpadRemote
    {
        public const string ConfigKey = "HmiNumpadRemote";
        public const int Default = 0;

        /// <summary>True only for the value 1.</summary>
        public static bool Enabled(int setting) { return setting == 1; }
    }
}
