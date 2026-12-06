using System;
using System.Reflection;
using KSP.UI.Screens;
using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The KSP side of the HMI's facility command (HmiSceneCommand, received by KSPSerialIO's HmiContext on UDP
    /// 50002), here because this assembly builds against the game's own Managed assemblies. Each action does exactly
    /// what the stock UI does for the same click, read from Assembly-CSharp (0.19.34.0):
    /// <list type="bullet">
    /// <item>a building: <c>SpaceCenterBuilding.OnLeftClick()</c> (VAB / SPH / Tracking Station save the game and load
    /// their scene, the launch pad / runway open the vessel selection dialog, the four dialogs open; damaged, closed
    /// or locked buildings get the stock repair menu or popup), refused while <c>KSC_FACILITIES</c> is locked or a
    /// popup is open, as the mouse click is;</item>
    /// <item>back from a facility dialog or the launch dialog: the Space Center's Escape key (the despawn event);</item>
    /// <item>back from the editor: its own exit button (save, then the Space Center), never with unsaved changes
    /// unless the HMI confirmed, and then the stock exit dialog asks on the PC;</item>
    /// <item>back from the Tracking Station: its own leave button (save, then the Space Center);</item>
    /// <item>launch (0.19.36.0): the editor's own Launch button, <c>EditorLogic.launchBtn</c>, whose scene-wired click
    /// is <c>EditorLogic.launchVessel()</c>: ship name, the craft's auto-save, crew manifest, then the stock
    /// <c>PreFlightCheck</c> (part count / size / mass limits, experimental parts, funds, facility operational, no
    /// control source, launch site clear with its recover dialog) with its own dialogs on the PC; the site is the
    /// editor's (VAB: launch pad, SPH: runway). Only while the button is usable (interactable =
    /// EDITOR_LAUNCH unlocked, as <c>EditorLogic.UpdateUI</c>), no popup is open, the ship has parts (with none KSP's
    /// root-part mode locks the button) and the request carried confirm.</item>
    /// </list>
    /// Runs on Unity's main thread (HmiContext.Update).
    /// </summary>
    [KSPAddon(KSPAddon.Startup.Instantly, true)]
    public class HmiFacilityCommands : MonoBehaviour
    {
        public void Awake()
        {
            DontDestroyOnLoad(this);
            HmiContext.Executor = Run;
        }

        private static string Run(HmiSceneCommand.Request go, HmiSceneCommand.Action action, string facility,
                                  out string reason)
        {
            reason = "";
            if (HighLogic.CurrentGame != null && HighLogic.CurrentGame.Mode == Game.Modes.SCENARIO_NON_RESUMABLE)
            {
                reason = "scenario";
                return "refused";
            }
            switch (action)
            {
                case HmiSceneCommand.Action.OpenBuilding:
                {
                    if (HighLogic.LoadedScene != GameScenes.SPACECENTER) { reason = "scene"; return "refused"; }
                    if (InputLockManager.IsLocked(ControlTypes.KSC_FACILITIES) || PopupDialog.CheckForOpenDialogs())
                    {
                        reason = "locked";
                        return "busy";
                    }
                    SpaceCenterBuilding building = Building(go.Target);
                    if (building == null) { reason = "no_building"; return "failed"; }
                    building.OnLeftClick();
                    return "ok";
                }
                case HmiSceneCommand.Action.CloseDialog:
                case HmiSceneCommand.Action.CloseLaunchDialog:
                {
                    if (PopupDialog.CheckForOpenDialogs()) { reason = "dialog"; return "busy"; }
                    if (action == HmiSceneCommand.Action.CloseLaunchDialog)
                    {
                        if (VesselSpawnDialog.Instance != null && VesselSpawnDialog.Instance.HasSearchText)
                        {
                            reason = "search_text";
                            return "busy";
                        }
                        GameEvents.onGUILaunchScreenDespawn.Fire();
                    }
                    else if (facility == "mission_control") GameEvents.onGUIMissionControlDespawn.Fire();
                    else if (facility == "astronaut_complex") GameEvents.onGUIAstronautComplexDespawn.Fire();
                    else if (facility == "research") GameEvents.onGUIRnDComplexDespawn.Fire();
                    else if (facility == "administration") GameEvents.onGUIAdministrationFacilityDespawn.Fire();
                    else { reason = "no_facility"; return "failed"; }
                    return "ok";
                }
                case HmiSceneCommand.Action.LeaveEditor:
                {
                    EditorLogic editor = EditorLogic.fetch;
                    if (editor == null || editor.exitBtn == null || !editor.exitBtn.interactable ||
                        InputLockManager.IsLocked(ControlTypes.EDITOR_EXIT) || PopupDialog.CheckForOpenDialogs())
                    {
                        reason = "locked";
                        return "busy";
                    }
                    // Never lose a craft: with unsaved changes the first press only asks the HMI for a second one;
                    // the second presses the stock button, whose own dialog (save / exit / cancel) asks on the PC.
                    if (!go.Confirm && Unsaved(editor)) return "unsaved";
                    editor.exitBtn.onClick.Invoke();
                    return "ok";
                }
                case HmiSceneCommand.Action.Launch:
                {
                    EditorLogic editor = EditorLogic.fetch;
                    if (!HighLogic.LoadedSceneIsEditor || editor == null)
                    {
                        reason = "not_in_editor";
                        return "refused";
                    }
                    bool hasParts = editor.ship != null && editor.ship.parts != null && editor.ship.parts.Count > 0;
                    bool usable = editor.launchBtn != null && editor.launchBtn.interactable &&
                                  !InputLockManager.IsLocked(ControlTypes.EDITOR_LAUNCH);
                    string status = HmiSceneCommand.LaunchCheck(hasParts, PopupDialog.CheckForOpenDialogs(), usable,
                                                                go.Confirm, out reason);
                    if (status != "ok") return status;
                    // The same click as the mouse: launchVessel() and every stock check and dialog behind it.
                    editor.launchBtn.onClick.Invoke();
                    return "ok";
                }
                case HmiSceneCommand.Action.LeaveTrackingStation:
                {
                    SpaceTracking tracking = UnityEngine.Object.FindObjectOfType<SpaceTracking>();
                    if (tracking == null || tracking.LeaveBtn == null || !tracking.LeaveBtn.interactable ||
                        InputLockManager.IsLocked(ControlTypes.TRACKINGSTATION_UI) || PopupDialog.CheckForOpenDialogs())
                    {
                        reason = "locked";
                        return "busy";
                    }
                    tracking.LeaveBtn.onClick.Invoke();
                    return "ok";
                }
            }
            reason = "scene";
            return "refused";
        }

        private static SpaceCenterBuilding Building(string target)
        {
            foreach (SpaceCenterBuilding b in UnityEngine.Object.FindObjectsOfType<SpaceCenterBuilding>())
            {
                LaunchSiteFacility site = b as LaunchSiteFacility;
                bool match =
                    target == "vab" ? b is VehicleAssemblyBuilding :
                    target == "sph" ? b is SpacePlaneHangarBuilding :
                    target == "launchpad" ? site != null && site.facilityType == EditorFacility.VAB :
                    target == "runway" ? site != null && site.facilityType == EditorFacility.SPH :
                    target == "tracking_station" ? b is TrackingStationBuilding :
                    target == "mission_control" ? b is MissionControlBuilding :
                    target == "astronaut_complex" ? b is AstronautComplexFacility :
                    target == "research" ? b is RnDBuilding :
                    target == "administration" && b is AdministrationFacility;
                if (match) return b;
            }
            return null;
        }

        private static readonly FieldInfo UndoLevel =
            typeof(EditorLogic).GetField("undoLevel", BindingFlags.Instance | BindingFlags.NonPublic);
        private static readonly FieldInfo UndoAtSave =
            typeof(EditorLogic).GetField("undoIndexAtLastSave", BindingFlags.Instance | BindingFlags.NonPublic);

        // EditorLogic.onExitContinue's own test (the undo level moved since the last save, parts on the ship); when
        // the private fields cannot be read the craft counts as unsaved.
        private static bool Unsaved(EditorLogic editor)
        {
            if (editor.ship == null || editor.ship.parts == null || editor.ship.parts.Count == 0) return false;
            if (UndoLevel == null || UndoAtSave == null) return true;
            try { return (int)UndoLevel.GetValue(editor) != (int)UndoAtSave.GetValue(editor); }
            catch (Exception) { return true; }
        }
    }
}
