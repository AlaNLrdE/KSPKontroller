namespace KSPSerialIO
{
    /// <summary>
    /// The config.xml switch of the numpad scene remote (KSPSerialIO.Hmi NumpadRemoteKeys): with
    /// <c>&lt;int name="HmiNumpadRemote"&gt;1&lt;/int&gt;</c> the plugin reads numpad * / 0-9 Enter in flight and hands
    /// the counts to the HMI. Off by default since 0.19.37.0 (user, 2026-12-05: the touch screen runs the HMI's scenes
    /// and those keys interfered with the game): absent, 0 or anything but 1 and the plugin never reads those keys.
    /// Ctrl + numpad 1-8, the skin keys, work either way (0.19.39.0, SkinFor).
    /// Plain C# without Unity types, so tools/plugin-shipreport-tests can test it.
    /// </summary>
    public static class HmiNumpadRemote
    {
        public const string ConfigKey = "HmiNumpadRemote";
        public const int Default = 0;

        /// <summary>True only for the value 1.</summary>
        public static bool Enabled(int setting) { return setting == 1; }

        /// <summary>Skins a skin key can choose: 1 Classic, 2 Apollo, 3 Steampunk, 4 KSP1, 5 KSP2, 6 Terminal, 7 8-bit,
        /// 8 16-bit (the HMI's order).</summary>
        public const int Skins = 8;

        /// <summary>The skin a numpad digit chooses, 0 for none (0.19.39.0, user 2026-12-11: "Re-enable the key
        /// combination of Ctrl + numpad (0 to n) to change skins"). Ctrl + numpad 1-8 always choose a skin, with or
        /// without the remote: KSP 1 binds no numpad digit, so the chord never reaches the game as a key of its own.
        /// Plain numpad 1-5 still choose one only with the remote on, as before.</summary>
        public static int SkinFor(int keypadDigit, bool ctrl, bool remoteOn)
        {
            if (ctrl) return keypadDigit >= 1 && keypadDigit <= Skins ? keypadDigit : 0;
            return remoteOn && keypadDigit >= 1 && keypadDigit <= 5 ? keypadDigit : 0;
        }
    }
}
