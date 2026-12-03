using System;
using System.Collections.Generic;
using Contracts;
using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The Pi HMI's CONTRACTS scene (user, 2026-12-03): KSPHMIFlight.Contracts returns the active contracts of the
    /// career as ContractsFormat text, rebuilt on Unity's main thread inside that call at most once a second.
    /// Read only: nothing here accepts, cancels or changes a contract.
    /// </summary>
    public static class ContractsReport
    {
        private const int MaxDepth = 6;
        private static float cachedAt = -10f;
        private static string cached = "";
        private static string lastError = "";

        /// <summary>KSPHMIFlight.Contracts: the report, rebuilt when older than a second.</summary>
        public static string Report()
        {
            if (cached.Length > 0 && Time.unscaledTime - cachedAt < 1f) return cached;
            cachedAt = Time.unscaledTime;
            try
            {
                cached = Build();
                lastError = "";
            }
            catch (Exception e)
            {
                if (e.Message != lastError) Debug.LogWarning("KSPSerialIO[HMI] contracts report failed: " + e);
                lastError = e.Message;
                if (cached.Length == 0) cached = ContractsFormat.Report("none", 0, null, null, null, null);
            }
            return cached;
        }

        private static string Build()
        {
            Game game = HighLogic.CurrentGame;
            string mode = game != null ? ContractsFormat.Mode(game.Mode.ToString()) : "none";
            var list = new List<ContractsFormat.Entry>();
            ContractSystem system = ContractSystem.Instance;
            if (system != null && system.Contracts != null)
            {
                foreach (Contract c in system.Contracts)
                {
                    if (c == null || c.ContractState != Contract.State.Active) continue;
                    var e = new ContractsFormat.Entry
                    {
                        Title = c.Title ?? "",
                        Agent = c.Agent != null ? c.Agent.Name ?? "" : "",
                        Prestige = (int)c.Prestige,
                        Accepted = c.DateAccepted,
                        Deadline = c.DateDeadline,
                        FundsAdvance = c.FundsAdvance,
                        FundsCompletion = c.FundsCompletion,
                        FundsFailure = c.FundsFailure,
                        Science = c.ScienceCompletion,
                        Reputation = c.ReputationCompletion,
                        ReputationFailure = c.ReputationFailure,
                    };
                    for (int i = 0; i < c.ParameterCount; ++i) Add(c.GetParameter(i), 0, e.Parameters);
                    list.Add(e);
                }
            }
            double? funds = Funding.Instance != null ? Funding.Instance.Funds : (double?)null;
            double? reputation = Reputation.Instance != null ? Reputation.Instance.reputation : (double?)null;
            double? science = ResearchAndDevelopment.Instance != null ? ResearchAndDevelopment.Instance.Science : (double?)null;
            return ContractsFormat.Report(mode, Planetarium.GetUniversalTime(), funds, reputation, science, list);
        }

        /// <summary>A parameter and its children, depth first. Untitled (hidden) parameters are skipped, their
        /// children kept at the same depth.</summary>
        private static void Add(ContractParameter p, int depth, List<ContractsFormat.Parameter> into)
        {
            if (p == null || depth > MaxDepth) return;
            bool shown = !string.IsNullOrEmpty(p.Title);
            if (shown)
                into.Add(new ContractsFormat.Parameter
                {
                    Depth = depth,
                    State = p.State == ParameterState.Complete ? "complete" : p.State == ParameterState.Failed ? "failed" : "incomplete",
                    Optional = p.Optional,
                    Title = p.Title,
                });
            for (int i = 0; i < p.ParameterCount; ++i) Add(p[i], shown ? depth + 1 : depth, into);
        }
    }
}
