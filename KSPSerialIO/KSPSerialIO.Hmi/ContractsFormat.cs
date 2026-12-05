using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The contracts report format v1 (docs/hmi.rst "CONTRACTS scene"; user, 2026-12-03): the career's active
    /// contracts, then those finished since the player was last at the Space Center (user, 2026-12-04: KSP's own
    /// list keeps them, marked, until then), with their parameter tree, rewards and deadlines, and the space
    /// program's funds, reputation and science. Plain C# without game types, so tools/plugin-shipreport-tests checks it against
    /// hmi-cpp/tests/data/contracts_report_v1.txt, the fixture the Pi parser and kspsim share. ContractsReport fills
    /// it from KSP's ContractSystem.
    ///
    /// Lines, each words separated by one space; text values are percent-encoded UTF-8 (ShipReportFormat.Escape):
    ///   v=1 mode=career count=N           mode: career, science, sandbox, ... or none (no game)
    ///   ut=SECONDS                        the game's universal time when the report was built
    ///   funds= / reputation= / science=  each only when the game keeps it
    ///   contract title= agent= prestige=0..2 accepted=UT [deadline=UT] advance= completion= failure= science=
    ///            reputation= reputation_failure= id=N state=WORD [finished=UT]   (deadline absent: none)
    ///            state: active, completed, failed, cancelled, expired (deadline missed), withdrawn, ...;
    ///            finished: when it left the active state (absent while active)
    ///   param depth=0.. state=incomplete|complete|failed optional=0|1 title=     the contract's tree, depth first
    /// Readers ignore unknown words and lines, so later additions keep version 1.
    /// </summary>
    public static class ContractsFormat
    {
        /// <summary>Text format version, the first field of every report ("v=1").</summary>
        public const int Version = 1;

        /// <summary>One contract parameter: its depth in the tree (0 = the contract's own), state word, whether
        /// it is optional, and its KSP title.</summary>
        public sealed class Parameter
        {
            /// <summary>0 for the contract's own parameters, 1 for their children, ...</summary>
            public int Depth;
            /// <summary>incomplete, complete or failed.</summary>
            public string State = "incomplete";
            /// <summary>Not needed to complete the contract.</summary>
            public bool Optional;
            /// <summary>KSP's text (cleaned when written).</summary>
            public string Title = "";
        }

        /// <summary>One active contract, as KSP's Contract reports it.</summary>
        public sealed class Entry
        {
            /// <summary>The contract's title and its agency's name.</summary>
            public string Title = "", Agent = "";
            /// <summary>0 trivial, 1 significant, 2 exceptional (the stars).</summary>
            public int Prestige;
            /// <summary>Universal times; Deadline &lt;= 0 means none.</summary>
            public double Accepted, Deadline;
            /// <summary>Funds paid on acceptance, on completion and lost on failure.</summary>
            public double FundsAdvance, FundsCompletion, FundsFailure;
            /// <summary>Science and reputation on completion, reputation lost on failure.</summary>
            public double Science, Reputation, ReputationFailure;
            /// <summary>KSP's ContractID: the Pi matches a contract across reports with it.</summary>
            public long Id;
            /// <summary>The state word (StateWord): active, completed, failed, ...</summary>
            public string State = "active";
            /// <summary>Universal time it was completed, failed, ...; &lt;= 0 while active.</summary>
            public double Finished;
            /// <summary>The parameter tree, depth first.</summary>
            public List<Parameter> Parameters = new List<Parameter>();
        }

        /// <summary>KSP's Contract.State name as the report's state word.</summary>
        public static string StateWord(string kspState)
        {
            if (string.IsNullOrEmpty(kspState)) return "active";
            switch (kspState)
            {
                case "DeadlineExpired": return "expired";
                case "OfferExpired": return "offer_expired";
                default: return kspState.ToLowerInvariant();
            }
        }

        /// <summary>Whether a finished contract is still listed: finished after `since`, the universal time of the
        /// player's last Space Center visit (NaN: no game loaded yet, nothing finished is listed).</summary>
        public static bool ShowFinished(double finished, double since)
        {
            return !double.IsNaN(since) && finished > 0 && finished >= since;
        }

        /// <summary>KSP's Game.Modes name as the report's mode word.</summary>
        public static string Mode(string gameMode)
        {
            if (string.IsNullOrEmpty(gameMode)) return "none";
            switch (gameMode)
            {
                case "CAREER": return "career";
                case "SCIENCE_SANDBOX": return "science";
                case "SANDBOX": return "sandbox";
                default: return gameMode.ToLowerInvariant();
            }
        }

        /// <summary>KSP's text without rich-text tags (&lt;b&gt;, &lt;color=...&gt;) and with every run of
        /// whitespace (line breaks too) one space.</summary>
        public static string Clean(string s)
        {
            if (string.IsNullOrEmpty(s)) return "";
            var sb = new StringBuilder(s.Length);
            bool space = false;
            for (int i = 0; i < s.Length; ++i)
            {
                char ch = s[i];
                if (ch == '<')
                {
                    int end = s.IndexOf('>', i + 1);
                    string tag = end > i ? s.Substring(i + 1, end - i - 1).TrimStart('/').ToLowerInvariant() : "";
                    if (tag.StartsWith("b") || tag.StartsWith("i") || tag.StartsWith("color") || tag.StartsWith("size") ||
                        tag.StartsWith("u") || tag.StartsWith("s"))
                    {
                        i = end;
                        continue;
                    }
                }
                if (char.IsWhiteSpace(ch))
                {
                    space = sb.Length > 0;
                    continue;
                }
                if (space) sb.Append(' ');
                space = false;
                sb.Append(ch);
            }
            return sb.ToString();
        }

        /// <summary>Up to two decimals, trailing zeros dropped; "nan" when not finite.</summary>
        public static string Number(double v)
        {
            if (double.IsNaN(v) || double.IsInfinity(v)) return "nan";
            string s = v.ToString("F2", CultureInfo.InvariantCulture);
            if (s.IndexOf('.') >= 0) s = s.TrimEnd('0').TrimEnd('.');
            return s == "-0" ? "0" : s;
        }

        /// <summary>The report text; null funds / reputation / science are left out (sandbox, science mode).</summary>
        public static string Report(string mode, double ut, double? funds, double? reputation, double? science,
                                    IList<Entry> contracts)
        {
            var sb = new StringBuilder();
            int count = contracts != null ? contracts.Count : 0;
            sb.Append("v=").Append(Version).Append(" mode=").Append(ShipReportFormat.Escape(mode ?? "none"))
              .Append(" count=").Append(count.ToString(CultureInfo.InvariantCulture)).Append('\n');
            sb.Append("ut=").Append(Number(ut)).Append('\n');
            if (funds.HasValue) sb.Append("funds=").Append(Number(funds.Value)).Append('\n');
            if (reputation.HasValue) sb.Append("reputation=").Append(Number(reputation.Value)).Append('\n');
            if (science.HasValue) sb.Append("science=").Append(Number(science.Value)).Append('\n');
            for (int i = 0; i < count; ++i)
            {
                Entry c = contracts[i];
                sb.Append("contract title=").Append(ShipReportFormat.Escape(Clean(c.Title)))
                  .Append(" agent=").Append(ShipReportFormat.Escape(Clean(c.Agent)))
                  .Append(" prestige=").Append(c.Prestige.ToString(CultureInfo.InvariantCulture))
                  .Append(" accepted=").Append(Number(c.Accepted));
                if (c.Deadline > 0) sb.Append(" deadline=").Append(Number(c.Deadline));
                sb.Append(" advance=").Append(Number(c.FundsAdvance))
                  .Append(" completion=").Append(Number(c.FundsCompletion))
                  .Append(" failure=").Append(Number(c.FundsFailure))
                  .Append(" science=").Append(Number(c.Science))
                  .Append(" reputation=").Append(Number(c.Reputation))
                  .Append(" reputation_failure=").Append(Number(c.ReputationFailure))
                  .Append(" id=").Append(c.Id.ToString(CultureInfo.InvariantCulture))
                  .Append(" state=").Append(ShipReportFormat.Escape(string.IsNullOrEmpty(c.State) ? "active" : c.State));
                if (c.Finished > 0) sb.Append(" finished=").Append(Number(c.Finished));
                sb.Append('\n');
                foreach (Parameter p in c.Parameters)
                    sb.Append("param depth=").Append(p.Depth.ToString(CultureInfo.InvariantCulture))
                      .Append(" state=").Append(p.State)
                      .Append(" optional=").Append(p.Optional ? '1' : '0')
                      .Append(" title=").Append(ShipReportFormat.Escape(Clean(p.Title))).Append('\n');
            }
            return sb.ToString();
        }
    }
}
