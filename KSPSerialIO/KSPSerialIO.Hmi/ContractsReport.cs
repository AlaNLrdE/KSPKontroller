using System;
using System.Collections.Generic;
using Contracts;
using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The Pi HMI's CONTRACTS scene (user, 2026-12-03): KSPHMIFlight.Contracts returns the active contracts of the
    /// career as ContractsFormat text, rebuilt on Unity's main thread inside that call at most once a second. Like
    /// KSP's own list, contracts finished since the player was last at the Space Center follow them (user,
    /// 2026-12-04; ContractsSpaceCenterClock); the Pi announces the changes in popups. Read only: nothing here
    /// accepts, cancels or changes a contract.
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
            double since = ContractsSpaceCenterClock.Since;
            var finished = new List<Contract>();
            var listed = new HashSet<long>();
            if (system != null && system.Contracts != null)
                foreach (Contract c in system.Contracts)
                {
                    if (c == null) continue;
                    if (c.ContractState == Contract.State.Active) list.Add(Entry(c));
                    else finished.Add(c);  // just finished: KSP moves it to ContractsFinished on a later update
                }
            if (system != null && system.ContractsFinished != null) finished.AddRange(system.ContractsFinished);
            foreach (Contract c in finished)
                if (c != null && c.ContractState != Contract.State.Active && ContractsFormat.ShowFinished(c.DateFinished, since) &&
                    listed.Add(c.ContractID))
                    list.Add(Entry(c));
            double? funds = Funding.Instance != null ? Funding.Instance.Funds : (double?)null;
            double? reputation = Reputation.Instance != null ? Reputation.Instance.reputation : (double?)null;
            double? science = ResearchAndDevelopment.Instance != null ? ResearchAndDevelopment.Instance.Science : (double?)null;
            return ContractsFormat.Report(mode, Planetarium.GetUniversalTime(), funds, reputation, science, list);
        }

        private static ContractsFormat.Entry Entry(Contract c)
        {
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
                Id = c.ContractID,
                State = ContractsFormat.StateWord(c.ContractState.ToString()),
                Finished = c.ContractState == Contract.State.Active ? 0 : c.DateFinished,
            };
            for (int i = 0; i < c.ParameterCount; ++i) Add(c.GetParameter(i), 0, e.Parameters);
            return e;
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

    /// <summary>
    /// When the player was last at the Space Center (user, 2026-12-04): KSPHMIFlight.Contracts lists the contracts
    /// finished at or after this universal time, so a contract completed or failed in flight stays in the Pi's list,
    /// marked, until the player is back at the KSC (after a recovery or a "fast travel"), as in KSP's own list. The
    /// time is taken when the Space Center scene has loaded and again when it is left (a contract completed by a
    /// recovery finishes at the KSC and is gone in the next flight); before any Space Center visit this game
    /// session, it is the universal time of the first scene loaded with a game; NaN at the main menu.
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Instantly, true)]
    public class ContractsSpaceCenterClock : MonoBehaviour
    {
        /// <summary>Universal time of the last Space Center visit; NaN while no game is loaded.</summary>
        public static double Since = double.NaN;

        private void Awake()
        {
            DontDestroyOnLoad(this);
            GameEvents.onLevelWasLoaded.Add(OnLoaded);
            GameEvents.onGameSceneLoadRequested.Add(OnLeaving);
        }

        private void OnDestroy()
        {
            GameEvents.onLevelWasLoaded.Remove(OnLoaded);
            GameEvents.onGameSceneLoadRequested.Remove(OnLeaving);
        }

        private static double Now()
        {
            double ut = Planetarium.GetUniversalTime();
            if (ut <= 0 && HighLogic.CurrentGame != null) ut = HighLogic.CurrentGame.UniversalTime;
            return ut;
        }

        private void OnLoaded(GameScenes scene)
        {
            if (scene == GameScenes.MAINMENU || HighLogic.CurrentGame == null)
            {
                Since = double.NaN;
                return;
            }
            if (scene == GameScenes.SPACECENTER || double.IsNaN(Since))
            {
                Since = Now();
                Debug.Log("KSPSerialIO[HMI] contracts: finished ones listed from UT " + Since.ToString("F0") + " (" + scene + ")");
            }
        }

        private void OnLeaving(GameScenes next)
        {
            if (HighLogic.LoadedScene == GameScenes.SPACECENTER && HighLogic.CurrentGame != null) Since = Now();
        }
    }
}
