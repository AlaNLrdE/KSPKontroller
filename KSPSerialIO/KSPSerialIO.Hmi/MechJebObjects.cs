using System;
using System.Collections;
using System.Reflection;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// Numbers MechJeb's windows show but keep in no member (MechJebMap.Info): the next maneuver node and the target,
    /// the autoland's state text and runway name. Built once per report on Unity's main thread.
    /// </summary>
    public sealed class MechJebInfo
    {
        public int NodeCount { get; private set; }
        public bool HasNode { get; private set; }
        public double NextNodeIn { get; private set; }
        public double NextNodeDeltaV { get; private set; }
        public string NextNodeBurnTime { get; private set; }
        public bool HasTarget { get; private set; }
        public string TargetName { get; private set; }
        public double TargetDistance { get; private set; }
        public double TargetSpeed { get; private set; }
        public string AutolandStatus { get; private set; }
        public string RunwayName { get; private set; }

        public MechJebInfo(object core)
        {
            Vessel v = FlightGlobals.ActiveVessel;
            double now = Planetarium.GetUniversalTime();
            if (v != null && v.patchedConicSolver != null && v.patchedConicSolver.maneuverNodes != null)
            {
                var nodes = v.patchedConicSolver.maneuverNodes;
                NodeCount = nodes.Count;
                if (nodes.Count > 0)
                {
                    HasNode = true;
                    NextNodeIn = nodes[0].UT - now;
                    NextNodeDeltaV = nodes[0].DeltaV.magnitude;
                    object node = MechJebBridge.Get(core, MechJebMap.Node, false);
                    NextNodeBurnTime = node != null ? MechJebBridge.Call(node, "NextNodeBurnTime") as string : null;
                }
            }
            object target = MechJebBridge.Get(core, MechJebMap.Target, false);
            if (target != null && MechJebBridge.Get(target, "NormalTargetExists", false) as bool? == true)
            {
                HasTarget = true;
                TargetName = MechJebBridge.Get(target, "Name", false) as string;
                TargetDistance = MechJebMember.ToDouble(MechJebBridge.Get(target, "Distance"));
                object rel = MechJebBridge.Get(target, "RelativeVelocity", false);
                if (rel is Vector3d) TargetSpeed = ((Vector3d)rel).magnitude;
            }
            object autoland = MechJebBridge.Module(core, MechJebMap.Spaceplane);
            if (autoland != null)
            {
                if (MechJebBridge.Get(autoland, "Enabled", false) as bool? == true)
                    AutolandStatus = MechJebBridge.Call(autoland, "AutolandApproachStateToHumanReadableDescription") as string;
                IList runways = MechJebHmi.Runways(autoland);
                object guidance = MechJebBridge.Module(core, MechJebMap.SpaceplaneGuidance);
                object index = guidance != null ? MechJebBridge.Get(guidance, "runwayIndex", false) : null;
                if (runways != null && index != null)
                {
                    int i = (int)MechJebMember.ToDouble(index);
                    if (i >= 0 && i < runways.Count)
                    {
                        object runway = runways[i];
                        FieldInfo name = runway.GetType().GetField("name");
                        if (name != null) RunwayName = name.GetValue(runway) as string;
                    }
                }
            }
        }
    }

    /// <summary>
    /// Settings whose change must go through MechJeb (MechJebMap.Hmi): the landing target
    /// (MechJebModuleTargetController.SetPositionTarget), the airplane holds (Enable* / Disable*), Smart A.S.S.'s
    /// target (set, then Engage, as its buttons do) and the autoland runway (an index into the runway list).
    /// A setter refuses a value MechJeb has no meaning for with ArgumentException ("invalid value").
    /// </summary>
    public sealed class MechJebHmi
    {
        private readonly object core;

        public MechJebHmi(object core)
        {
            this.core = core;
        }

        private object TargetController { get { return MechJebBridge.Get(core, MechJebMap.Target); } }
        private object Airplane { get { return MechJebBridge.Get(core, MechJebMap.Airplane); } }

        public bool PositionTargetExists
        {
            get { return (bool)MechJebBridge.Get(TargetController, "PositionTargetExists"); }
        }

        public double TargetLatitude
        {
            get { return MechJebMember.ToDouble(MechJebBridge.Get(TargetController, "targetLatitude")); }
            set
            {
                if (value < -90 || value > 90) throw new ArgumentException("latitude");
                SetTarget(value, PositionTargetExists ? TargetLongitude : 0);
            }
        }

        public double TargetLongitude
        {
            get { return MechJebMember.ToDouble(MechJebBridge.Get(TargetController, "targetLongitude")); }
            set
            {
                if (value < -180 || value > 180) throw new ArgumentException("longitude");
                SetTarget(PositionTargetExists ? TargetLatitude : 0, value);
            }
        }

        private void SetTarget(double lat, double lon)
        {
            Vessel v = FlightGlobals.ActiveVessel;
            if (v == null) throw new InvalidOperationException("no vessel");
            MechJebBridge.Call(TargetController, "SetPositionTarget", v.mainBody, lat, lon);
        }

        private bool Hold(string field)
        {
            return (bool)MechJebBridge.Get(Airplane, field);
        }

        private void Hold(string what, bool on)
        {
            MechJebBridge.Call(Airplane, (on ? "Enable" : "Disable") + what + "Hold");
        }

        public bool HeadingHold { get { return Hold("HeadingHoldEnabled"); } set { Hold("Heading", value); } }
        public bool AltitudeHold { get { return Hold("AltitudeHoldEnabled"); } set { Hold("Altitude", value); } }
        public bool VertSpeedHold { get { return Hold("VertSpeedHoldEnabled"); } set { Hold("VertSpeed", value); } }
        public bool SpeedHold { get { return Hold("SpeedHoldEnabled"); } set { Hold("Speed", value); } }

        /// <summary>MechJebModuleSmartASS.target as its Target enum's number; a change engages it like its buttons.</summary>
        public int SmartAssTarget
        {
            get { return (int)MechJebMember.ToDouble(MechJebBridge.Get(SmartAss, "target")); }
            set
            {
                object smartass = SmartAss;
                MechJebMember member = MechJebMember.Find(smartass.GetType(), "target");
                object target = MechJebMember.Convert(value, member.ValueType);  // ArgumentException when undefined
                member.Write(smartass, value);
                // Keep its window's tab in step: Mode = Target2Mode[target].
                FieldInfo map = smartass.GetType().GetField("Target2Mode", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static);
                var modes = map != null ? map.GetValue(null) as Array : null;
                if (modes != null && value >= 0 && value < modes.Length)
                {
                    MechJebMember mode = MechJebMember.Find(smartass.GetType(), "mode");
                    if (mode != null) mode.Write(smartass, MechJebMember.ToDouble(modes.GetValue(value)));
                }
                MechJebBridge.Call(smartass, "Engage", true);
                GC.KeepAlive(target);
            }
        }

        private object SmartAss
        {
            get
            {
                object m = MechJebBridge.Module(core, MechJebMap.SmartAss);
                if (m == null) throw new InvalidOperationException("no Smart A.S.S.");
                return m;
            }
        }

        /// <summary>MechJebModuleSpaceplaneAutopilot.runways (static), or null.</summary>
        public static IList Runways(object autoland)
        {
            FieldInfo f = autoland.GetType().GetField("runways", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static);
            return f != null ? f.GetValue(null) as IList : null;
        }

        /// <summary>MechJebModuleSpaceplaneGuidance.runwayIndex, checked against the runway list.</summary>
        public int Runway
        {
            get
            {
                object guidance = MechJebBridge.Module(core, MechJebMap.SpaceplaneGuidance);
                return (int)MechJebMember.ToDouble(MechJebBridge.Get(guidance, "runwayIndex"));
            }
            set
            {
                object autoland = MechJebBridge.Module(core, MechJebMap.Spaceplane);
                IList runways = autoland != null ? Runways(autoland) : null;
                if (runways == null || value < 0 || value >= runways.Count) throw new ArgumentException("runway");
                object guidance = MechJebBridge.Module(core, MechJebMap.SpaceplaneGuidance);
                MechJebMember.Find(guidance.GetType(), "runwayIndex").Write(guidance, value);
            }
        }
    }

    /// <summary>
    /// The Maneuver Planner (MechJebMap.Planner): the HMI's eight operations, in MechJebPlanner.Operations order, are
    /// MechJeb's own Operation objects (MechJebModuleManeuverPlanner._operation, shared by its window), so a value set
    /// here is the one its window shows. Operation follows the window's choice (_operationId); TimeReference is one
    /// of the current operation's TimeSelector._allowedTimeRef (TimeReference enum numbers). Values the current
    /// operation does not have are null (omitted from the report).
    /// </summary>
    public sealed class MechJebPlanner
    {
        /// <summary>maneuver.operation 0..7.</summary>
        public static readonly string[] Operations = {
            "OperationCircularize", "OperationApoapsis", "OperationPeriapsis", "OperationEllipticize",
            "OperationInclination", "OperationPlane", "OperationGeneric", "OperationKillRelVel" };

        private const BindingFlags Static = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static;
        private const BindingFlags Instance = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;

        /// <summary>The last create / replace refusal, until the next success (shown on the page).</summary>
        public static string LastError = "";

        private readonly object planner;
        private readonly Array ops;

        public MechJebPlanner(object core)
        {
            planner = MechJebBridge.Call(core, "GetComputerModule", "MechJebModuleManeuverPlanner");
            if (planner == null) throw new InvalidOperationException("no Maneuver Planner");
            FieldInfo f = planner.GetType().GetField("_operation", Static);
            ops = f != null ? f.GetValue(null) as Array : null;
            if (ops == null) throw new InvalidOperationException("no Maneuver Planner operations");
        }

        public object Module { get { return planner; } }

        private object Op(string type)
        {
            foreach (object o in ops)
                if (o != null && o.GetType().Name == type) return o;
            return null;
        }

        /// <summary>The operation MechJeb's window has chosen.</summary>
        public object Current
        {
            get
            {
                int id = (int)MechJebMember.ToDouble(MechJebBridge.Get(planner, "_operationId"));
                return id >= 0 && id < ops.Length ? ops.GetValue(id) : null;
            }
        }

        public int? Operation
        {
            get
            {
                object op = Current;
                int i = op != null ? Array.IndexOf(Operations, op.GetType().Name) : -1;
                return i >= 0 ? i : (int?)null;
            }
            set
            {
                if (value == null || value < 0 || value >= Operations.Length) throw new ArgumentException("operation");
                object op = Op(Operations[value.Value]);
                if (op == null) throw new ArgumentException("operation not in this MechJeb");
                MechJebMember.Find(planner.GetType(), "_operationId").Write(planner, Array.IndexOf(ops, op));
            }
        }

        private object Selector
        {
            get
            {
                object op = Current;
                FieldInfo f = op != null ? op.GetType().GetField("_timeSelector", Static) : null;
                return f != null ? f.GetValue(null) : null;
            }
        }

        private Array Allowed(object selector)
        {
            FieldInfo f = selector.GetType().GetField("_allowedTimeRef", Instance);
            return f != null ? f.GetValue(selector) as Array : null;
        }

        public int? TimeReference
        {
            get
            {
                object ts = Selector;
                Array allowed = ts != null ? Allowed(ts) : null;
                if (allowed == null) return null;
                int i = (int)MechJebMember.ToDouble(MechJebBridge.Get(ts, "_currentTimeRef"));
                return i >= 0 && i < allowed.Length ? (int)MechJebMember.ToDouble(allowed.GetValue(i)) : (int?)null;
            }
            set
            {
                object ts = Selector;
                Array allowed = ts != null ? Allowed(ts) : null;
                if (allowed == null || value == null) throw new ArgumentException("no time choice");
                for (int i = 0; i < allowed.Length; ++i)
                    if ((int)MechJebMember.ToDouble(allowed.GetValue(i)) == value.Value)
                    {
                        MechJebMember.Find(ts.GetType(), "_currentTimeRef").Write(ts, i);
                        return;
                    }
                throw new ArgumentException("time reference not offered by this operation");
            }
        }

        /// <summary>The current operation's allowed time references, "2,3,4,1" (empty: none).</summary>
        public string TimeReferences
        {
            get
            {
                object ts = Selector;
                Array allowed = ts != null ? Allowed(ts) : null;
                if (allowed == null) return "";
                var parts = new string[allowed.Length];
                for (int i = 0; i < allowed.Length; ++i)
                    parts[i] = ((int)MechJebMember.ToDouble(allowed.GetValue(i))).ToString(System.Globalization.CultureInfo.InvariantCulture);
                return string.Join(",", parts);
            }
        }

        private double? SelectorValue(string field)
        {
            object ts = Selector;
            object v = ts != null ? MechJebBridge.Get(ts, field, false) : null;
            return v != null ? MechJebMember.ToDouble(v) : (double?)null;
        }

        private void SelectorValue(string field, double? value)
        {
            object ts = Selector;
            MechJebMember m = ts != null ? MechJebMember.Find(ts.GetType(), field) : null;
            if (m == null || value == null) throw new ArgumentException("no " + field);
            m.Write(ts, value.Value);
        }

        public double? LeadTime { get { return SelectorValue("LeadTime"); } set { SelectorValue("LeadTime", value); } }
        public double? TimeAltitude { get { return SelectorValue("CircularizeAltitude"); } set { SelectorValue("CircularizeAltitude", value); } }

        private double? OpValue(string type, string field)
        {
            object op = Op(type);
            object v = op != null ? MechJebBridge.Get(op, field, false) : null;
            return v != null ? MechJebMember.ToDouble(v) : (double?)null;
        }

        /// <summary>Write `field` of every listed operation that has it (Ellipticize shares Ap and Pe).</summary>
        private void OpValue(double? value, string field, params string[] types)
        {
            if (value == null) throw new ArgumentException(field);
            bool any = false;
            foreach (string type in types)
            {
                object op = Op(type);
                MechJebMember m = op != null ? MechJebMember.Find(op.GetType(), field) : null;
                if (m == null) continue;
                m.Write(op, value.Value);
                any = true;
            }
            if (!any) throw new ArgumentException("no " + field);
        }

        public double? NewApoapsis
        {
            get { return OpValue("OperationApoapsis", "NewApA"); }
            set { OpValue(value, "NewApA", "OperationApoapsis", "OperationEllipticize"); }
        }

        public double? NewPeriapsis
        {
            get { return OpValue("OperationPeriapsis", "NewPeA"); }
            set { OpValue(value, "NewPeA", "OperationPeriapsis", "OperationEllipticize"); }
        }

        public double? NewInclination
        {
            get { return OpValue("OperationInclination", "NewInc"); }
            set { OpValue(value, "NewInc", "OperationInclination"); }
        }

        public string Error { get { return LastError; } }

        /// <summary>maneuver.create / maneuver.replace, as the window's Create / Change buttons: the operation's nodes
        /// after the last node (create) or in place of it (replace). "ok", or "unavailable" with LastError set.</summary>
        public string MakeNodes(object core, Type vesselExtensions, bool replace)
        {
            Vessel v = FlightGlobals.ActiveVessel;
            object op = Current;
            if (v == null || v.patchedConicSolver == null || op == null || vesselExtensions == null)
                return Fail("no vessel or operation");
            var nodes = v.patchedConicSolver.maneuverNodes;
            Orbit o = v.orbit;
            double ut = Planetarium.GetUniversalTime();
            if (!replace && nodes.Count > 0)
            {
                ManeuverNode last = nodes[nodes.Count - 1];
                o = last.nextPatch;
                ut = last.UT;
            }
            else if (replace && nodes.Count > 1)
            {
                ManeuverNode before = nodes[nodes.Count - 2];
                o = before.nextPatch;
                ut = before.UT;
            }
            object list = MechJebBridge.Call(op, "MakeNodes", o, ut, MechJebBridge.Get(core, MechJebMap.Target));
            var made = list as IList;
            if (made == null || made.Count == 0)
            {
                string why = MechJebBridge.Call(op, "GetErrorMessage") as string;
                return Fail(string.IsNullOrEmpty(why) ? "no node" : why);
            }
            if (replace && nodes.Count > 0) nodes[nodes.Count - 1].RemoveSelf();
            MethodInfo place = vesselExtensions.GetMethod("PlaceManeuverNode", Static);
            if (place == null) return Fail("no PlaceManeuverNode");
            foreach (object p in made)
            {
                var dv = (Vector3d)p.GetType().GetField("dV").GetValue(p);
                var at = (double)p.GetType().GetField("UT").GetValue(p);
                place.Invoke(null, new object[] { v, o, dv, at });
            }
            LastError = "";
            return "ok";
        }

        private static string Fail(string why)
        {
            LastError = why;
            return "unavailable";
        }
    }

    /// <summary>
    /// MechJeb 2.15.3's Rendezvous Planner window (MechJebModuleRendezvousGuidance.WindowGUI, read from its IL): the
    /// readouts it shows and its node buttons, with the same calls and arguments. The window shows them only while
    /// core.Target.NormalTargetExists and the target orbits the vessel's body; otherwise it shows one of two messages,
    /// which the actions return as their error (rendezvous.planner_error). Times use core.VesselState.time.
    /// </summary>
    public sealed class MechJebRendezvous
    {
        public const string NoTarget = MechJebFormat.RendezvousNoTarget, OtherSoi = MechJebFormat.RendezvousOtherSoi;

        /// <summary>The last planner action's refusal, until the next success (rendezvous.planner_error).</summary>
        public static string LastError = "";

        private readonly object core;
        private readonly Vessel vessel;
        private readonly Orbit target;
        private readonly Type orbitExt;

        public bool HasTarget { get; private set; }
        public bool SameSoi { get; private set; }
        public bool Ready { get { return HasTarget && SameSoi && orbitExt != null; } }
        public string Error { get { return LastError; } }

        public MechJebRendezvous(object core)
        {
            this.core = core;
            vessel = FlightGlobals.ActiveVessel;
            orbitExt = MechJebBridge.MuMechType("OrbitExtensions");
            object controller = MechJebBridge.Get(core, MechJebMap.Target, false);
            HasTarget = vessel != null && controller != null &&
                        MechJebBridge.Get(controller, "NormalTargetExists", false) as bool? == true;
            if (!HasTarget) return;
            target = MechJebBridge.Get(controller, "TargetOrbit", false) as Orbit;
            SameSoi = target != null && vessel.orbit != null && target.referenceBody == vessel.orbit.referenceBody;
        }

        private Orbit Own { get { return vessel.orbit; } }

        /// <summary>MechJeb's VesselState.time (the UT of its last physics frame), else the game clock.</summary>
        private double Now
        {
            get
            {
                object state = MechJebBridge.Get(core, "VesselState", false);
                object t = state != null ? MechJebBridge.Get(state, "time", false) : null;
                return t != null ? MechJebMember.ToDouble(t) : Planetarium.GetUniversalTime();
            }
        }

        private double OrbitCall(string name, params object[] args)
        {
            return MechJebMember.ToDouble(MechJebBridge.Call(null, orbitExt, name, args));
        }

        // "Target orbit: PeA x ApA" and "Current orbit: PeA x ApA" (Orbit.PeA / ApA, metres above the surface).
        public double? TargetPe { get { return Ready ? target.PeA : (double?)null; } }
        public double? TargetAp { get { return Ready ? target.ApA : (double?)null; } }
        public double? OrbitPe { get { return Ready ? Own.PeA : (double?)null; } }
        public double? OrbitAp { get { return Ready ? Own.ApA : (double?)null; } }

        /// <summary>OrbitExtensions.RelativeInclination(orbit, target), degrees.</summary>
        public double? RelativeInclination
        {
            get { return Ready ? OrbitCall("RelativeInclination", Own, target) : (double?)null; }
        }

        private double ClosestApproachTime()
        {
            return OrbitCall("NextClosestApproachTime", Own, target, Now);
        }

        /// <summary>NextClosestApproachTime(orbit, target, now) - now, seconds.</summary>
        public double? ClosestApproachIn
        {
            get { return Ready ? ClosestApproachTime() - Now : (double?)null; }
        }

        /// <summary>Separation(orbit, target, closest approach time), metres.</summary>
        public double? ClosestApproachSeparation
        {
            get { return Ready ? OrbitCall("Separation", Own, target, ClosestApproachTime()) : (double?)null; }
        }

        /// <summary>A planner button: "ok", or "unavailable" with LastError set (MechJeb's message or exception).</summary>
        public string Act(string action)
        {
            if (!HasTarget) return Fail(NoTarget);
            if (!SameSoi) return Fail(OtherSoi);
            Type calc = MechJebBridge.MuMechType("OrbitalManeuverCalculator");
            Type ext = MechJebBridge.VesselExtensions;
            if (calc == null || ext == null || orbitExt == null) return Fail("MechJeb has no OrbitalManeuverCalculator");
            try
            {
                Run(action, calc, ext);
            }
            catch (Exception e)
            {
                while (e is TargetInvocationException && e.InnerException != null) e = e.InnerException;
                return Fail(e.Message);
            }
            LastError = "";
            return "ok";
        }

        private void Place(Type ext, Vector3d dv, double ut, Orbit patch = null)
        {
            MechJebBridge.Call(null, ext, "PlaceManeuverNode", vessel, patch ?? Own, dv, ut);
        }

        private void RemoveAll(Type ext)
        {
            MechJebBridge.Call(null, ext, "RemoveAllManeuverNodes", vessel);
        }

        private void Run(string action, Type calc, Type ext)
        {
            Orbit o = Own;
            double now = Now;
            switch (action)
            {
                case "rendezvous.align_planes":
                {
                    bool ascending = (bool)MechJebBridge.Call(null, orbitExt, "AscendingNodeExists", o, target);
                    var args = new object[] { o, target, now, 0.0 };
                    var dv = (Vector3d)MechJebBridge.Call(null, calc,
                        ascending ? "DeltaVAndTimeToMatchPlanesAscending" : "DeltaVAndTimeToMatchPlanesDescending", args);
                    RemoveAll(ext);
                    Place(ext, dv, (double)args[3]);  // the out burnUT
                    break;
                }
                case "rendezvous.establish_orbit":
                {
                    object guidance = MechJebBridge.Module(core, MechJebMap.RendezvousGuidance);
                    if (guidance == null) throw new InvalidOperationException("no Rendezvous Planner");
                    double radius = MechJebMember.ToDouble(MechJebBridge.Get(guidance, "phasingOrbitAltitude")) +
                                    o.referenceBody.Radius;
                    RemoveAll(ext);
                    if (o.ApR < radius)
                    {
                        double ut = now + 30;
                        Place(ext, (Vector3d)MechJebBridge.Call(null, calc, "DeltaVToChangeApoapsis", o, ut, radius), ut);
                        Orbit next = vessel.patchedConicSolver.maneuverNodes[0].nextPatch;
                        double at = OrbitCall("NextApoapsisTime", next, ut);
                        Place(ext, (Vector3d)MechJebBridge.Call(null, calc, "DeltaVToCircularize", next, at), at, next);
                    }
                    else if (o.PeR > radius)
                    {
                        double ut = now + 30;
                        Place(ext, (Vector3d)MechJebBridge.Call(null, calc, "DeltaVToChangePeriapsis", o, ut, radius), ut);
                        Orbit next = vessel.patchedConicSolver.maneuverNodes[0].nextPatch;
                        double at = OrbitCall("NextPeriapsisTime", next, ut);
                        Place(ext, (Vector3d)MechJebBridge.Call(null, calc, "DeltaVToCircularize", next, at), at, next);
                    }
                    else
                    {
                        double at = OrbitCall("NextTimeOfRadius", o, now, radius);
                        Place(ext, (Vector3d)MechJebBridge.Call(null, calc, "DeltaVToCircularize", o, at), at);
                    }
                    break;
                }
                case "rendezvous.hohmann":
                {
                    object tuple = MechJebBridge.Call(null, calc, "DeltaVAndTimeForHohmannTransfer", o, target, now,
                                                      double.NaN, false, false, true, true);
                    var dv = (Vector3d)tuple.GetType().GetField("Item1").GetValue(tuple);
                    var ut = (double)tuple.GetType().GetField("Item2").GetValue(tuple);
                    RemoveAll(ext);
                    Place(ext, dv, ut);
                    break;
                }
                case "rendezvous.match_velocities":
                {
                    double ut = ClosestApproachTime();
                    var dv = (Vector3d)MechJebBridge.Call(null, calc, "DeltaVToMatchVelocities", o, ut, target);
                    RemoveAll(ext);
                    Place(ext, dv, ut);
                    break;
                }
                case "rendezvous.get_closer":
                {
                    object tuple = MechJebBridge.Call(null, calc, "DeltaVToInterceptAtTime", o, now, target, 100.0, 10.0, true);
                    var dv = (Vector3d)tuple.GetType().GetField("Item1").GetValue(tuple);
                    RemoveAll(ext);
                    Place(ext, dv, now);
                    break;
                }
                case "rendezvous.remove_nodes":
                    RemoveAll(ext);
                    break;
                default:
                    throw new ArgumentException(action);
            }
        }

        private static string Fail(string why)
        {
            LastError = why;
            return "unavailable";
        }
    }

    /// <summary>
    /// The phase 2 actions of KSPHMIFlight.MechJebAction, each the call MechJeb 2.15.3's own window makes (read from
    /// its IL, docs/hmi.rst "MechJeb scene"): autopilots are engaged by adding their window module as a user and
    /// disengaged by removing it (clearing the users if another one keeps it on). Replies as MechJebSet.
    /// </summary>
    public static class MechJebActions
    {
        private static object Module(object core, string name)
        {
            return MechJebBridge.Module(core, name);
        }

        private static object Window(object core, string type)
        {
            return MechJebBridge.Call(core, "GetComputerModule", type);
        }

        private static bool HasTarget(object core)
        {
            object target = MechJebBridge.Get(core, MechJebMap.Target, false);
            return target != null && MechJebBridge.Get(target, "NormalTargetExists", false) as bool? == true;
        }

        private static void Engage(object autopilot, object user)
        {
            MechJebBridge.Call(MechJebBridge.Get(autopilot, "Users"), "Add", user);
        }

        private static void Release(object autopilot, object user)
        {
            if (autopilot == null) return;
            object users = MechJebBridge.Get(autopilot, "Users");
            if (user != null) MechJebBridge.Call(users, "Remove", user);
            if ((bool)MechJebBridge.Get(autopilot, "Enabled")) MechJebBridge.Call(users, "Clear");
        }

        private static string Translatron(object core, int mode)
        {
            object translatron = Module(core, MechJebMap.Translatron);
            object thrust = Module(core, MechJebMap.Thrust);
            if (translatron == null || thrust == null) return "unavailable";
            Type tmode = MechJebMember.Find(thrust.GetType(), "Tmode").ValueType;
            MechJebBridge.Call(translatron, "SetMode", Enum.ToObject(tmode, mode));
            return "ok";
        }

        public static string Run(object core, string action)
        {
            Vessel v = FlightGlobals.ActiveVessel;
            object node = Module(core, MechJebMap.Node);
            object landing = Module(core, MechJebMap.Landing);
            switch (action)
            {
                case "node.execute_one":
                case "node.execute_all":
                {
                    if (node == null || v == null || v.patchedConicSolver == null || v.patchedConicSolver.maneuverNodes.Count == 0)
                        return "unavailable";
                    object planner = Window(core, "MechJebModuleManeuverPlanner");
                    MechJebBridge.Call(node, action == "node.execute_one" ? "ExecuteOneNode" : "ExecuteAllNodes", planner);
                    return "ok";
                }
                case "node.abort":
                    if (node == null) return "unavailable";
                    MechJebBridge.Call(node, "Abort");
                    return "ok";
                case "maneuver.create":
                case "maneuver.replace":
                    return new MechJebPlanner(core).MakeNodes(core, MechJebBridge.VesselExtensions, action == "maneuver.replace");
                case "maneuver.remove_all":
                {
                    Type ext = MechJebBridge.VesselExtensions;
                    if (v == null || ext == null) return "unavailable";
                    MechJebBridge.Call(null, ext, "RemoveAllManeuverNodes", v);
                    return "ok";
                }
                case "landing.land_target":
                    if (landing == null || !new MechJebHmi(core).PositionTargetExists) return "unavailable";
                    MechJebBridge.Call(landing, "LandAtPositionTarget", Window(core, "MechJebModuleLandingGuidance"));
                    return "ok";
                case "landing.land_somewhere":
                    if (landing == null) return "unavailable";
                    MechJebBridge.Call(landing, "StopLanding");
                    MechJebBridge.Call(landing, "LandUntargeted", Window(core, "MechJebModuleLandingGuidance"));
                    return "ok";
                case "landing.stop":
                    if (landing == null) return "unavailable";
                    MechJebBridge.Call(landing, "StopLanding");
                    return "ok";
                case "landing.target_ksc":
                    if (landing == null) return "unavailable";
                    MechJebBridge.Call(landing, "SetTargetKSC", core);
                    return "ok";
                case "rendezvous.engage":
                case "docking.engage":
                {
                    bool rdv = action == "rendezvous.engage";
                    object ap = Module(core, rdv ? MechJebMap.Rendezvous : MechJebMap.Docking);
                    object window = Window(core, rdv ? "MechJebModuleRendezvousAutopilotWindow" : "MechJebModuleDockingGuidance");
                    if (ap == null || window == null || !HasTarget(core)) return "unavailable";
                    Engage(ap, window);
                    return "ok";
                }
                case "rendezvous.disengage":
                    Release(Module(core, MechJebMap.Rendezvous), Window(core, "MechJebModuleRendezvousAutopilotWindow"));
                    return "ok";
                case "rendezvous.align_planes":
                case "rendezvous.establish_orbit":
                case "rendezvous.hohmann":
                case "rendezvous.match_velocities":
                case "rendezvous.get_closer":
                case "rendezvous.remove_nodes":
                    return new MechJebRendezvous(core).Act(action);
                case "docking.disengage":
                    Release(Module(core, MechJebMap.Docking), Window(core, "MechJebModuleDockingGuidance"));
                    return "ok";
                case "translatron.off": return Translatron(core, 0);
                case "translatron.keep_orbital": return Translatron(core, 1);
                case "translatron.keep_surface": return Translatron(core, 2);
                case "translatron.keep_vertical": return Translatron(core, 3);
                case "translatron.direct": return Translatron(core, 4);
                case "translatron.exec":
                {
                    object translatron = Module(core, MechJebMap.Translatron);
                    object thrust = Module(core, MechJebMap.Thrust);
                    if (translatron == null || thrust == null) return "unavailable";
                    MechJebBridge.Set(thrust, "TransSpdAct", MechJebMember.ToDouble(MechJebBridge.Get(translatron, "trans_spd")));
                    return "ok";
                }
                case "translatron.panic":
                {
                    object translatron = Module(core, MechJebMap.Translatron);
                    if (translatron == null) return "unavailable";
                    MechJebBridge.Call(translatron, "PanicSwitch");
                    return "ok";
                }
                case "spaceplane.autoland":
                {
                    object autoland = Module(core, MechJebMap.Spaceplane);
                    object guidance = Module(core, MechJebMap.SpaceplaneGuidance);
                    if (autoland == null || guidance == null) return "unavailable";
                    var runways = MechJebHmi.Runways(autoland);
                    int i = (int)MechJebMember.ToDouble(MechJebBridge.Get(guidance, "runwayIndex"));
                    if (runways == null || i < 0 || i >= runways.Count) return "unavailable";
                    FieldInfo runway = autoland.GetType().GetField("runway");
                    if (runway == null) return "unavailable";
                    runway.SetValue(autoland, runways[i]);
                    MechJebBridge.Call(autoland, "Autoland", guidance);
                    return "ok";
                }
                case "spaceplane.off":
                {
                    object autoland = Module(core, MechJebMap.Spaceplane);
                    if (autoland == null) return "unavailable";
                    MechJebBridge.Call(autoland, "AutopilotOff");
                    return "ok";
                }
                case "airplane.engage":
                {
                    object airplane = Module(core, MechJebMap.Airplane);
                    object window = Window(core, "MechJebModuleAirplaneGuidance");
                    if (airplane == null || window == null) return "unavailable";
                    Engage(airplane, window);
                    return "ok";
                }
                case "airplane.disengage":
                    Release(Module(core, MechJebMap.Airplane), Window(core, "MechJebModuleAirplaneGuidance"));
                    return "ok";
            }
            return "unknown key";
        }

        /// <summary>all.disengage: every phase 2 autopilot off (each one on its own: one failure does not stop the rest).</summary>
        public static void StopAll(object core)
        {
            foreach (string action in new[] { "node.abort", "landing.stop", "rendezvous.disengage", "docking.disengage",
                                              "translatron.off", "spaceplane.off", "airplane.disengage" })
            {
                try { Run(core, action); }
                catch (Exception) { /* a module this MechJeb lacks */ }
            }
            try { new MechJebHmi(core).SmartAssTarget = 0; }
            catch (Exception) { /* no Smart A.S.S. */ }
        }
    }
}
