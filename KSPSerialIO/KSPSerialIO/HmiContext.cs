using System;
using System.Net;
using System.Net.Sockets;
using System.Text;
using UnityEngine;

namespace KSPSerialIO
{
    // Scene discovery ("KSPHMI/1") and, since 0.19.34.0, the HMI's facility command ("KSPHMI/1 GO ...",
    // HmiSceneCommand): only with HmiSceneCommands = 1 in config.xml. Unity state and socket IO stay on the main thread.
    [KSPAddon(KSPAddon.Startup.MainMenu, true)]
    public class HmiContext : MonoBehaviour
    {
        private UdpClient socket;
        private string facility = "";
        private bool launchDialog;
        // The last GO answered: a request repeated with the same nonce (the HMI may send it again from a new socket)
        // gets the same reply and never acts twice. Nonces start at a random value per HMI run.
        private uint lastNonce;
        private string lastReply = "";

        public void Awake()
        {
            DontDestroyOnLoad(this);
            GameEvents.onGUIAstronautComplexSpawn.Add(Astronauts);
            GameEvents.onGUIAstronautComplexDespawn.Add(CloseFacility);
            GameEvents.onGUIMissionControlSpawn.Add(Contracts);
            GameEvents.onGUIMissionControlDespawn.Add(CloseFacility);
            GameEvents.onGUIRnDComplexSpawn.Add(Research);
            GameEvents.onGUIRnDComplexDespawn.Add(CloseFacility);
            GameEvents.onGUIAdministrationFacilitySpawn.Add(Administration);
            GameEvents.onGUIAdministrationFacilityDespawn.Add(CloseFacility);
            GameEvents.onGUILaunchScreenSpawn.Add(LaunchDialogOpen);
            GameEvents.onGUILaunchScreenDespawn.Add(LaunchDialogClosed);
            try { socket = new UdpClient(50002); socket.Client.Blocking = false; }
            catch (SocketException e) { Debug.Log("KSPSerialIO[HMI] context unavailable: " + e.Message); }
        }

        private void Astronauts() { facility = "astronaut_complex"; }
        private void Contracts() { facility = "mission_control"; }
        private void Research() { facility = "research"; }
        private void Administration() { facility = "administration"; }
        private void CloseFacility() { facility = ""; }
        private void LaunchDialogOpen(GameEvents.VesselSpawnInfo info) { launchDialog = true; }
        private void LaunchDialogClosed() { launchDialog = false; }

        private string Scene()
        {
            string scene = HighLogic.LoadedScene.ToString().ToLowerInvariant();
            if (HighLogic.LoadedSceneIsEditor)
                scene = EditorDriver.editorFacility == EditorFacility.SPH ? "sph" : "vab";
            else if (facility.Length > 0) scene = facility;
            else if (scene == "spacecenter") scene = "space_center";
            else if (scene == "trackstation") scene = "tracking_station";
            return scene;
        }

        public void Update()
        {
            if (HighLogic.LoadedScene != GameScenes.SPACECENTER) { facility = ""; launchDialog = false; }
            if (socket == null) return;
            // Bound work per frame, even if a peer sends too many requests.
            for (int i = 0; i < 4 && socket.Available > 0; ++i)
            {
                try
                {
                    IPEndPoint peer = new IPEndPoint(IPAddress.Any, 0);
                    byte[] request = socket.Receive(ref peer);
                    string text = Encoding.ASCII.GetString(request);
                    string answer;
                    if (text == "KSPHMI/1") answer = "KSPHMI/1 " + Scene();
                    else
                    {
                        HmiSceneCommand.Request go = HmiSceneCommand.Parse(text);
                        if (go == null) continue;
                        answer = Go(go, peer.ToString());
                    }
                    byte[] response = Encoding.ASCII.GetBytes(answer);
                    socket.Send(response, response.Length, peer);
                }
                catch (SocketException) { return; }
            }
        }

        private string Go(HmiSceneCommand.Request go, string peer)
        {
            if (go.Nonce == lastNonce && lastReply.Length > 0) return lastReply;
            string status, reason = "";
            if (SettingsNStuff.HmiSceneCommands != 1) status = "disabled";
            else if (!go.Known) status = "invalid";
            else
            {
                try { status = Act(go, out reason); }
                catch (Exception e)
                {
                    status = "failed";
                    reason = "exception";
                    Debug.Log("KSPSerialIO[HMI] facility command " + go.Target + " failed: " + e);
                }
            }
            string reply = HmiSceneCommand.Reply(go.Nonce, status, reason);
            Debug.Log("KSPSerialIO[HMI] facility command " + go.Target + (go.Confirm ? " (confirm)" : "") + " from " +
                      peer + " in " + Scene() + ": " + status + (reason.Length > 0 ? " " + reason : ""));
            lastNonce = go.Nonce;
            lastReply = reply;
            return reply;
        }

        /// <summary>Carries out a planned facility action on Unity's main thread and returns the reply status (reason in
        /// <paramref name="reason"/>). Set by KSPSerialIO.Hmi.dll (HmiFacilityCommands), which builds against the
        /// game's own assemblies; without it a command fails with "no_hmi_dll".</summary>
        public delegate string FacilityExecutor(HmiSceneCommand.Request go, HmiSceneCommand.Action action, string facility,
                                                out string reason);
        public static FacilityExecutor Executor;

        private string Act(HmiSceneCommand.Request go, out string reason)
        {
            HmiSceneCommand.Action action = HmiSceneCommand.Plan(Scene(), launchDialog, go.Target, out reason);
            if (action == HmiSceneCommand.Action.Refuse) return "refused";
            if (action == HmiSceneCommand.Action.Here) { reason = "here"; return "ok"; }
            FacilityExecutor run = Executor;
            if (run == null) { reason = "no_hmi_dll"; return "failed"; }
            return run(go, action, facility, out reason);
        }

        public void OnDestroy()
        {
            GameEvents.onGUIAstronautComplexSpawn.Remove(Astronauts);
            GameEvents.onGUIAstronautComplexDespawn.Remove(CloseFacility);
            GameEvents.onGUIMissionControlSpawn.Remove(Contracts);
            GameEvents.onGUIMissionControlDespawn.Remove(CloseFacility);
            GameEvents.onGUIRnDComplexSpawn.Remove(Research);
            GameEvents.onGUIRnDComplexDespawn.Remove(CloseFacility);
            GameEvents.onGUIAdministrationFacilitySpawn.Remove(Administration);
            GameEvents.onGUIAdministrationFacilityDespawn.Remove(CloseFacility);
            GameEvents.onGUILaunchScreenSpawn.Remove(LaunchDialogOpen);
            GameEvents.onGUILaunchScreenDespawn.Remove(LaunchDialogClosed);
            if (socket != null) socket.Close();
        }
    }
}
