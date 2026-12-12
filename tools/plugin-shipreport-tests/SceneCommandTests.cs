// The HMI's facility command (KSPSerialIO HmiSceneCommand): request parsing, reply text and the decision table,
// against hmi-cpp/tests/data/facility_command_v1.txt, which kspsim's tests read too.
using System;
using System.IO;
using KSPSerialIO;

internal static partial class Program
{
    private static void SceneCommands(string root)
    {
        int cases = 0;
        foreach (string raw in File.ReadAllLines(Path.Combine(root, "hmi-cpp", "tests", "data", "facility_command_v1.txt")))
        {
            if (raw.Length == 0 || raw[0] == '#') continue;
            string[] f = raw.Split('|');
            Check(f.Length == 3, "fixture line: " + raw);
            if (f.Length != 3) continue;
            ++cases;
            if (f[0] == "parse")
            {
                HmiSceneCommand.Request r = HmiSceneCommand.Parse(f[1]);
                string got = r == null ? "-" : r.Nonce + " " + r.Target + " " + (r.Confirm ? 1 : 0) + " " + (r.Known ? 1 : 0);
                Check(got == f[2], "parse '" + f[1] + "': " + got + ", want " + f[2]);
            }
            else if (f[0] == "reply")
            {
                string[] a = f[1].Split(' ');
                string got = HmiSceneCommand.Reply(uint.Parse(a[0]), a[1], a.Length > 2 ? a[2] : "");
                Check(got == f[2], "reply " + f[1] + ": " + got);
            }
            else if (f[0] == "plan")
            {
                string[] a = f[1].Split(' ');
                string reason;
                HmiSceneCommand.Action act = HmiSceneCommand.Plan(a[0], a[1] == "1", a[2], out reason);
                string got = act + (reason.Length > 0 ? " " + reason : "");
                Check(got == f[2], "plan " + f[1] + ": " + got + ", want " + f[2]);
            }
            else Check(false, "fixture kind: " + raw);
        }
        Check(cases >= 30, "facility command fixture has its cases (" + cases + ")");
        LaunchCommands(root);
        Check(HmiSceneCommand.Parse(new string('1', 200)) == null && HmiSceneCommand.Parse(null) == null, "oversize / null");
        foreach (string t in HmiSceneCommand.Targets)
        {
            string reason;
            Check(HmiSceneCommand.Plan("flight", false, t, out reason) == HmiSceneCommand.Action.Refuse,
                  "never from flight: " + t);
        }
        // The numpad remote (NumpadRemoteKeys) is off unless config.xml says 1 (0.19.37.0, user 2026-12-05).
        Check(!HmiNumpadRemote.Enabled(HmiNumpadRemote.Default), "numpad remote off by default");
        Check(HmiNumpadRemote.Enabled(1) && !HmiNumpadRemote.Enabled(0) && !HmiNumpadRemote.Enabled(2) &&
              !HmiNumpadRemote.Enabled(-1), "numpad remote only with 1");
        // Ctrl + numpad 1-8 choose the skin with or without the remote; plain 1-5 only with it (0.19.39.0).
        for (int d = 0; d <= 9; ++d)
        {
            Check(HmiNumpadRemote.SkinFor(d, true, false) == (d >= 1 && d <= 8 ? d : 0), "Ctrl + numpad " + d + ", remote off");
            Check(HmiNumpadRemote.SkinFor(d, true, true) == (d >= 1 && d <= 8 ? d : 0), "Ctrl + numpad " + d + ", remote on");
            Check(HmiNumpadRemote.SkinFor(d, false, false) == 0, "numpad " + d + " alone, remote off");
            Check(HmiNumpadRemote.SkinFor(d, false, true) == (d >= 1 && d <= 5 ? d : 0), "numpad " + d + " alone, remote on");
        }
        string shipped = File.ReadAllText(Path.Combine(root, "KSPSerialIO", "config.xml"));
        Check(shipped.Contains("<int name=\"" + HmiNumpadRemote.ConfigKey + "\">0</int>"), "shipped config.xml keeps the numpad remote off");
    }

    // The launch target (0.19.36.0): parse, plan and HmiSceneCommand.LaunchCheck against
    // tools/plugin-shipreport-tests/launch_command_v1.txt, which kspsim's tests read too.
    private static void LaunchCommands(string root)
    {
        int cases = 0, checks = 0;
        string path = Path.Combine(root, "tools", "plugin-shipreport-tests", "launch_command_v1.txt");
        foreach (string raw in File.ReadAllLines(path))
        {
            if (raw.Length == 0 || raw[0] == '#') continue;
            string[] f = raw.Split('|');
            Check(f.Length == 3, "launch fixture line: " + raw);
            if (f.Length != 3) continue;
            ++cases;
            string[] a = f[1].Split(' ');
            string got, reason;
            if (f[0] == "parse")
            {
                HmiSceneCommand.Request r = HmiSceneCommand.Parse(f[1]);
                got = r == null ? "-" : r.Nonce + " " + r.Target + " " + (r.Confirm ? 1 : 0) + " " + (r.Known ? 1 : 0);
            }
            else if (f[0] == "plan")
            {
                HmiSceneCommand.Action act = HmiSceneCommand.Plan(a[0], a[1] == "1", a[2], out reason);
                got = act + (reason.Length > 0 ? " " + reason : "");
            }
            else if (f[0] == "check")
            {
                ++checks;
                string status = HmiSceneCommand.LaunchCheck(a[0] == "1", a[1] == "1", a[2] == "1", a[3] == "1", out reason);
                got = status + (reason.Length > 0 ? " " + reason : "");
            }
            else if (f[0] == "reply") got = HmiSceneCommand.Reply(uint.Parse(a[0]), a[1], a.Length > 2 ? a[2] : "");
            else got = "fixture kind " + f[0];
            Check(got == f[2], "launch " + f[0] + " '" + f[1] + "': " + got + ", want " + f[2]);
        }
        Check(cases >= 20 && checks >= 8, "launch fixture has its cases (" + cases + ")");
        Check(Array.IndexOf(HmiSceneCommand.Targets, "launch") >= 0, "launch is a target");
        // Every combination: only a confirmed press of a usable button on a craft with parts and no popup says ok.
        for (int i = 0; i < 16; ++i)
        {
            string reason;
            bool ok = HmiSceneCommand.LaunchCheck((i & 1) != 0, (i & 2) != 0, (i & 4) != 0, (i & 8) != 0, out reason) == "ok";
            Check(ok == (i == (1 | 4 | 8)), "launch check combination " + i);
            Check(ok == (reason.Length == 0), "launch check reason " + i);
        }
    }
}
