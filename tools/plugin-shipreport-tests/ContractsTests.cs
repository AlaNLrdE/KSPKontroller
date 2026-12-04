// The contracts report format v1 (KSPSerialIO.Hmi ContractsFormat) against hmi-cpp/tests/data/contracts_report_v1.txt,
// the fixture the Pi's parser (hmi-cpp/tests/test_core.cpp) and kspsim (tools/kspsim/test_kspsim.py) read too.
using System.Collections.Generic;
using System.IO;
using KSPSerialIO.Hmi;

internal static partial class Program
{
    private static ContractsFormat.Parameter P(int depth, string state, string title, bool optional = false)
    {
        return new ContractsFormat.Parameter { Depth = depth, State = state, Title = title, Optional = optional };
    }

    /// <summary>The fixture's game: four active contracts (KSP's text, rich-text tags and line breaks included), then
    /// one completed and one failed since the last Space Center visit.</summary>
    public static List<ContractsFormat.Entry> SampleContracts()
    {
        var rescue = new ContractsFormat.Entry
        {
            Title = "Rescue Jebdorf Kerman from orbit of Kerbin.", Agent = "Kerlington Model Rockets and Paper Products Inc",
            Prestige = 0, Accepted = 4950000, Deadline = 5480000, FundsCompletion = 42300, Reputation = 7.5f, Id = 2101,
        };
        rescue.Parameters.Add(P(0, "complete", "Rendezvous with Jebdorf Kerman"));
        rescue.Parameters.Add(P(0, "incomplete", "Recover Jebdorf Kerman on Kerbin"));

        var satellite = new ContractsFormat.Entry
        {
            Title = "Position satellite in a specific orbit of the Mun.", Agent = "<b>Zaltonic Electronics</b>",
            Prestige = 1, Accepted = 4700000, Deadline = 6200000, FundsAdvance = 18250.5, FundsCompletion = 73002,
            FundsFailure = 36501, Reputation = 18, ReputationFailure = 36, Id = 2102,
        };
        satellite.Parameters.Add(P(0, "incomplete", "Reach the designated orbit with\na new vessel"));
        satellite.Parameters.Add(P(1, "complete", "Inclination: 23.5°"));
        satellite.Parameters.Add(P(1, "incomplete", "Apoapsis: 320,000 m"));
        satellite.Parameters.Add(P(1, "incomplete", "Periapsis: 280,000 m"));
        satellite.Parameters.Add(P(0, "complete", "Have an antenna"));
        satellite.Parameters.Add(P(0, "complete", "Generate power"));

        var test = new ContractsFormat.Entry
        {
            Title = "Test RT-10 \"Hammer\" Solid Fuel Booster in flight over Kerbin.", Agent = "Rockomax Conglomerate",
            Prestige = 0, Accepted = 4990000, Deadline = 5200000, FundsAdvance = 3300, FundsCompletion = 13200,
            FundsFailure = 6600, Reputation = 4, ReputationFailure = 8, Id = 2103,
        };
        test.Parameters.Add(P(0, "incomplete", "Test RT-10 \"Hammer\" Solid Fuel Booster"));
        test.Parameters.Add(P(1, "complete", "Altitude: 18,000 m - 22,000 m"));
        test.Parameters.Add(P(1, "failed", "Speed: 450 m/s - 950 m/s"));
        test.Parameters.Add(P(1, "complete", "Situation: <color=#8BED8B>Flying</color>"));

        var explore = new ContractsFormat.Entry
        {
            Title = "Explore Duna.", Agent = "Kerbin World-Firsts Record-Keeping Society", Prestige = 2, Accepted = 4100000,
            FundsCompletion = 180000, Science = 30, Reputation = 45, Id = 2104,
        };
        explore.Parameters.Add(P(0, "complete", "Fly by Duna"));
        explore.Parameters.Add(P(0, "complete", "Orbit Duna"));
        explore.Parameters.Add(P(0, "incomplete", "Land on Duna"));
        explore.Parameters.Add(P(0, "incomplete", "Return a crew member from the surface of Duna", true));

        var science = new ContractsFormat.Entry
        {
            Title = "Collect science from space near the Mun.", Agent = "Ionic Symphonic Protonic Electronics", Prestige = 0,
            Accepted = 4980000, Deadline = 5390000, FundsAdvance = 4500, FundsCompletion = 21000, FundsFailure = 9000,
            Science = 12, Reputation = 6, ReputationFailure = 12, Id = 2105,
            State = ContractsFormat.StateWord("Completed"), Finished = 5011800,
        };
        science.Parameters.Add(P(0, "complete", "Collect science from space near the Mun"));

        var decoupler = new ContractsFormat.Entry
        {
            Title = "Test TR-18A Stack Decoupler landed at the Launch Pad.", Agent = "Probodobodyne Inc", Prestige = 0,
            Accepted = 4995000, Deadline = 5300000, FundsAdvance = 2200, FundsCompletion = 8800, FundsFailure = 4400,
            Reputation = 3, ReputationFailure = 5, Id = 2106, State = ContractsFormat.StateWord("Failed"), Finished = 5012000.5,
        };
        decoupler.Parameters.Add(P(0, "failed", "Test TR-18A Stack Decoupler"));
        decoupler.Parameters.Add(P(1, "complete", "Situation: Landed at the Launch Pad"));
        return new List<ContractsFormat.Entry> { rescue, satellite, test, explore, science, decoupler };
    }

    private static void Contracts(string root)
    {
        string fixture = File.ReadAllText(Path.Combine(root, "hmi-cpp", "tests", "data", "contracts_report_v1.txt")).Replace("\r\n", "\n");
        string text = ContractsFormat.Report(ContractsFormat.Mode("CAREER"), 5012345.67, 152340.5, 245.3f, 512.4f, SampleContracts());
        Check(text == fixture, "contracts report differs from contracts_report_v1.txt:\n" + text);
        Check(ContractsFormat.Report("sandbox", 100, null, null, null, null) == "v=1 mode=sandbox count=0\nut=100\n",
              "sandbox report: no contracts, no funds");
        Check(ContractsFormat.Mode("SCIENCE_SANDBOX") == "science" && ContractsFormat.Mode("") == "none" &&
              ContractsFormat.Mode("MISSION") == "mission", "game modes");
        Check(ContractsFormat.Clean("  <b>Orbit</b>\n the <color=red>Mun</color>  ") == "Orbit the Mun", "rich text and whitespace");
        Check(ContractsFormat.Clean("a < b") == "a < b" && ContractsFormat.Clean("x<y>z") == "x<y>z", "plain angle brackets kept");
        Check(ContractsFormat.StateWord("Active") == "active" && ContractsFormat.StateWord("DeadlineExpired") == "expired" &&
              ContractsFormat.StateWord("Cancelled") == "cancelled" && ContractsFormat.StateWord(null) == "active",
              "contract state words");
        // Finished contracts stay listed from the last Space Center visit on (user, 2026-12-04).
        Check(ContractsFormat.ShowFinished(5011800, 5011800) && ContractsFormat.ShowFinished(5011800, 5000000) &&
              !ContractsFormat.ShowFinished(5011800, 5011801) && !ContractsFormat.ShowFinished(5011800, double.NaN) &&
              !ContractsFormat.ShowFinished(0, 0), "finished contracts since the Space Center");
        Check(ContractsFormat.Number(-0.001) == "0" && ContractsFormat.Number(double.NaN) == "nan" &&
              ContractsFormat.Number(18250.5) == "18250.5", "numbers");
    }
}
