using System;
using System.Collections.Generic;
using KSP.UI.Screens;
using PreFlightTests;
using RUI.Algorithms;
using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The pre-launch checklist and facility limits of the editor ship report (phase 2, docs/hmi.rst "Pre-launch
    /// checklist"): KSP's own Engineer's Report tests, grouped into the HMI's seven checks, so the Pi and the game never
    /// disagree, and the part, mass and size limits of the current buildings as the Engineer's Report reads them.
    /// A failing test's level follows KSP's severity: CRITICAL is "bad", WARNING and NOTICE are "warn". Runs on Unity's
    /// main thread (EditorShipReport), never from kRPC.
    /// </summary>
    internal sealed class EditorChecks
    {
        private const string Tag = "KSPSerialIO[HMI] ";

        private sealed class Entry
        {
            public string Check, Reason;
            public IDesignConcern Test;
            public Entry(string check, string reason, IDesignConcern test) { Check = check; Reason = reason; Test = test; }
        }

        /// <summary>The HMI's checks, in the order the chk= line lists them.</summary>
        private static readonly string[] Order = { "control", "crew", "power", "chute", "antenna", "staging", "fuel" };

        private readonly List<CheckFacts> last = new List<CheckFacts>();
        private bool lastValid;
        private float nextRun;
        private string lastError = "";

        /// <summary>Run the tests again on the next Collect (the ship changed).</summary>
        public void Invalidate() { nextRun = 0; }

        /// <summary>
        /// Fill the checks and limits of <paramref name="f"/>. The tests run on ship events and at most every 2 s
        /// otherwise (crew changes have no event); between runs the last results are reused. An empty craft gets
        /// neither line, as KSP's Engineer's Report skips it.
        /// </summary>
        public void Collect(ShipConstruct ship, ShipFacts f)
        {
            if (ship.parts.Count == 0) { lastValid = false; return; }
            if (!lastValid || Time.unscaledTime >= nextRun)
            {
                nextRun = Time.unscaledTime + 2f;
                lastValid = Run(ship);
            }
            if (lastValid)
            {
                f.HasChecks = true;
                f.Checks.AddRange(last);
            }
            Limits(ship, f);
        }

        private bool Run(ShipConstruct ship)
        {
            last.Clear();
            try
            {
                var entries = new List<Entry>
                {
                    new Entry("control", "no_control", new NoControlSources()),
                    new Entry("crew", "no_crew", new MissingCrew()),
                    new Entry("power", "no_charge", new ElectricConsumerAndNoCharge()),
                    new Entry("power", "no_generator", new ElectricBatteryAndNoCharge()),
                    new Entry("power", "no_battery", new ElectricChargeAndNoBattery()),
                    new Entry("chute", "no_chute", new ParachutePresent()),
                    new Entry("chute", "chute_engine_stage", new ParachuteOnEngineStage()),
                    new Entry("chute", "chute_first_stage", new ParachuteOnFirstStage()),
                    new Entry("antenna", "no_antenna", new AntennaPresent()),
                    new Entry("antenna", "no_antenna", new RequiredIScienceDataTransmitter()),
                    new Entry("staging", "decoupler_facing", new DecouplerFacing()),
                    new Entry("staging", "decoupler_before_clamps", new DecouplersBeforeClamps()),
                    new Entry("staging", "engine_dropped", new EnginesJettisonedBeforeUse()),
                };
                // The reachability tests read KSP's static flow graph, which the Engineer's Report also rebuilds from
                // the same ship before its own run: build it here first, as RunTests does.
                EngineersReport.sccFlowGraphUCFinder = new SCCFlowGraphUCFinder(ship.Parts);
                foreach (PartResourceDefinition r in PartResourceLibrary.Instance.resourceDefinitions)
                {
                    if (r.resourceFlowMode == ResourceFlowMode.NO_FLOW || r.name == "ElectricCharge") continue;
                    entries.Add(new Entry("fuel", "unreachable", new ResourceContainersReachable(r)));
                    entries.Add(new Entry("fuel", "unreachable", new ResourceConsumersReachable(r)));
                }
                EditorFacilities here = EditorDriver.editorFacility == EditorFacility.SPH ? EditorFacilities.SPH : EditorFacilities.VAB;
                var worst = new Dictionary<string, CheckFacts>();
                foreach (Entry e in entries)
                {
                    if ((e.Test.GetEditorFacilities() & here) == EditorFacilities.NONE) continue;
                    if (!worst.ContainsKey(e.Check)) worst[e.Check] = new CheckFacts { Key = e.Check, Level = "ok" };
                    if (e.Test.Test()) continue;  // passed
                    string level = e.Test.GetSeverity() == DesignConcernSeverity.CRITICAL ? "bad" : "warn";
                    CheckFacts c = worst[e.Check];
                    if (c.Level == "ok" || (c.Level == "warn" && level == "bad"))
                    {
                        c.Level = level;
                        c.Reason = e.Reason;
                    }
                }
                foreach (string key in Order)
                    if (worst.ContainsKey(key)) last.Add(worst[key]);
                lastError = "";
                return true;
            }
            catch (Exception e)
            {
                // Once per distinct error; the report goes out without a chk= line (the Pi keeps its phase 1 layout).
                if (e.Message != lastError) Debug.Log(Tag + "pre-launch checks failed: " + e);
                lastError = e.Message;
                last.Clear();
                return false;
            }
        }

        // The limits KSP's Engineer's Report shows (UpdateCratStats): parts against the editor building, mass and size
        // against the launch site, cost against the funds. Sandbox has none, science mode has no funds.
        private static void Limits(ShipConstruct ship, ShipFacts f)
        {
            Game game = HighLogic.CurrentGame;
            if (game == null || game.Mode == Game.Modes.SANDBOX || GameVariables.Instance == null) return;
            bool vab = EditorDriver.editorFacility != EditorFacility.SPH;
            SpaceCenterFacility building = vab ? SpaceCenterFacility.VehicleAssemblyBuilding : SpaceCenterFacility.SpaceplaneHangar;
            SpaceCenterFacility site = vab ? SpaceCenterFacility.LaunchPad : SpaceCenterFacility.Runway;
            float partLimit = GameVariables.Instance.GetPartCountLimit(ScenarioUpgradeableFacilities.GetFacilityLevel(building), vab);
            float massLimit = GameVariables.Instance.GetCraftMassLimit(ScenarioUpgradeableFacilities.GetFacilityLevel(site), vab);
            Vector3 maxSize = GameVariables.Instance.GetCraftSizeLimit(ScenarioUpgradeableFacilities.GetFacilityLevel(site), vab);
            Vector3 size = ShipConstruction.CalculateCraftSize(ship);
            f.HasLimits = true;
            f.Limits.Add(new LimitFacts { Key = "parts", Used = ship.parts.Count, Limit = ShipMath.Limit(partLimit, int.MaxValue) });
            f.Limits.Add(new LimitFacts { Key = "mass", Used = f.Mass, Limit = ShipMath.Limit(massLimit, float.MaxValue) });
            f.Limits.Add(new LimitFacts { Key = "height", Used = size.y, Limit = ShipMath.Limit(maxSize.y, float.MaxValue) });
            f.Limits.Add(new LimitFacts {
                Key = "width", Used = Math.Max(size.x, size.z),
                Limit = ShipMath.Limit(Math.Min(maxSize.x, maxSize.z), float.MaxValue) });
            if (!double.IsNaN(f.Funds)) f.Limits.Add(new LimitFacts { Key = "cost", Used = f.Cost, Limit = Math.Max(0, f.Funds) });
        }
    }
}
