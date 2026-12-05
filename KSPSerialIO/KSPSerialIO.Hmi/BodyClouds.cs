using System;
using System.Collections.Generic;
using System.Reflection;
using UnityEngine;
using Debug = UnityEngine.Debug;
using Object = UnityEngine.Object;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The cloud layers EnvironmentalVisualEnhancements draws in KSP's map view (`layer2D` of each EVE_CLOUDS OBJECT),
    /// read by reflection (no reference to EVE: without it, or with an EVE whose members differ, there are no layers).
    /// Each layer's texture is captured by BodyLooks as the detail look body + "#clouds:" + layer name; Report() gives
    /// KSPHMIBodies.Clouds (CloudFormat): altitude, tint and where the layer is turned now and how fast it turns, from
    /// EVE's own CloudsPQS.GetMainRotationAtUT. EVE loads a body's layers only while the camera is near it
    /// (CelestialBodyCloudsHandler): a body gets its clouds the first time the game shows them, PluginData keeps the
    /// texture. Unity's main thread only. 0.19.24.0.
    /// </summary>
    public static class BodyClouds
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        private const BindingFlags Any = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;

        /// <summary>A loaded EVE layer with a map-view (2D) shell.</summary>
        public sealed class Layer
        {
            public string Name, Body;
            public CelestialBody Cb;
            public object Clouds2D, Pqs;
            public string Detail { get { return CloudFormat.DetailName(Body, Name); } }
        }

        private static bool searched, broken;
        private static Type objectType;
        private static PropertyInfo nameProp, bodyProp, layer2DProp, materialProp;
        private static FieldInfo pqsField;
        private static MethodInfo altitudeMethod, rotationMethod;
        private static List<Layer> layers = new List<Layer>();
        private static float nextScan = -1;
        private static readonly HashSet<string> logged = new HashSet<string>();

        /// <summary>EVE's types and members, once; false without EVE (or another EVE: logged once).</summary>
        private static bool Resolve()
        {
            if (searched) return objectType != null && !broken;
            searched = true;
            foreach (AssemblyLoader.LoadedAssembly a in AssemblyLoader.loadedAssemblies)
            {
                if (a.assembly == null || a.name != "Atmosphere") continue;
                objectType = a.assembly.GetType("Atmosphere.CloudsObject");
                if (objectType != null) break;
            }
            if (objectType == null) return false;
            Type clouds2D = objectType.Assembly.GetType("Atmosphere.Clouds2D"), pqs = objectType.Assembly.GetType("Atmosphere.CloudsPQS");
            nameProp = objectType.GetProperty("Name", Any);
            bodyProp = objectType.GetProperty("Body", Any);
            layer2DProp = objectType.GetProperty("Layer2D", Any);
            pqsField = objectType.GetField("cloudsPQS", Any);
            materialProp = clouds2D != null ? clouds2D.GetProperty("CloudRenderingMaterial", Any) : null;
            altitudeMethod = clouds2D != null ? clouds2D.GetMethod("Altitude", Any, null, Type.EmptyTypes, null) : null;
            rotationMethod = pqs != null ? pqs.GetMethod("GetMainRotationAtUT", Any) : null;
            broken = nameProp == null || bodyProp == null || layer2DProp == null || pqsField == null || materialProp == null ||
                     altitudeMethod == null || rotationMethod == null || rotationMethod.GetParameters().Length != 4;
            Debug.Log(Tag + "clouds: EVE " + objectType.Assembly.GetName().Version + (broken ? " found, but its members differ: no clouds" : " found"));
            return !broken;
        }

        /// <summary>The loaded layers with a 2D shell (searched again at most every 5 s).</summary>
        public static List<Layer> Layers()
        {
            if (!Resolve()) return layers;
            float now = Time.realtimeSinceStartup;
            if (now < nextScan) return layers;
            nextScan = now + 5f;
            var found = new List<Layer>();
            try
            {
                foreach (Object o in Resources.FindObjectsOfTypeAll(objectType))
                {
                    object shell = layer2DProp.GetValue(o, null);
                    object pqs = pqsField.GetValue(o);
                    var name = nameProp.GetValue(o, null) as string;
                    var body = bodyProp.GetValue(o, null) as string;
                    if (shell == null || pqs == null || (pqs as Object) == null || string.IsNullOrEmpty(name) || string.IsNullOrEmpty(body)) continue;
                    CelestialBody cb = FlightGlobals.GetBodyByName(body);
                    if (cb == null || cb.scaledBody == null) continue;
                    found.Add(new Layer { Name = name, Body = body, Cb = cb, Clouds2D = shell, Pqs = pqs });
                }
            }
            catch (Exception e)
            {
                if (logged.Add("scan" + e.Message)) Debug.LogWarning(Tag + "clouds: EVE layers unreadable: " + e.Message);
            }
            found.Sort((a, b) => string.CompareOrdinal(a.Detail, b.Detail));
            if (found.Count != layers.Count)
                Debug.Log(Tag + "clouds: " + found.Count + " EVE map-view layers loaded" +
                          (found.Count > 0 ? " (" + string.Join(", ", found.ConvertAll(l => l.Detail).ToArray()) + ")" : ""));
            layers = found;
            return layers;
        }

        /// <summary>The layer's cloud material (null when EVE removed it meanwhile).</summary>
        public static Material Material(Layer l)
        {
            try
            {
                return materialProp.GetValue(l.Clouds2D, null) as Material;
            }
            catch (Exception)
            {
                return null;
            }
        }

        /// <summary>The layer's main texture when it is a plain 2D map (EVE's cube maps are skipped, logged once).</summary>
        public static Texture MainTexture(Layer l, out float[] alphaMask)
        {
            alphaMask = null;
            Material m = Material(l);
            if (m == null || !m.HasProperty("_MainTex")) return null;
            Texture t = m.GetTexture("_MainTex");
            if (t == null || t.dimension != UnityEngine.Rendering.TextureDimension.Tex2D)
            {
                if (logged.Add("cube" + l.Detail)) Debug.Log(Tag + "clouds of " + l.Detail + ": no 2D _MainTex (a cube map?): not captured");
                return null;
            }
            if (m.IsKeywordEnabled("ALPHAMAP_1") && m.HasProperty("alphaMask1"))
            {
                Vector4 v = m.GetVector("alphaMask1");
                alphaMask = new[] { v.x, v.y, v.z, v.w };
            }
            return t;
        }

        /// <summary>EVE's main rotation of the layer at `ut` (CloudsPQS.GetMainRotationAtUT, the body's turn then).</summary>
        private static QuaternionD Rotation(Layer l, double ut)
        {
            double angle = l.Cb.rotationAngle;
            if (l.Cb.rotates && l.Cb.rotationPeriod > 0)
                angle += (ut - Planetarium.GetUniversalTime()) / l.Cb.rotationPeriod * 360.0;
            var args = new object[] { ut, angle, null, null };
            rotationMethod.Invoke(l.Pqs, args);
            return (QuaternionD)args[2];
        }

        private static double[] Local(CelestialBody b, double lat, double lon)
        {
            Vector3 d = b.scaledBody.transform.InverseTransformDirection((Vector3)(b.GetWorldSurfacePosition(lat, lon, 0) - b.position).normalized);
            return new double[] { d.x, d.y, d.z };
        }

        /// <summary>One layer's line of KSPHMIBodies.Clouds at `ut` (null when it cannot be read now).</summary>
        public static CloudFormat.Layer Describe(Layer l, double ut)
        {
            try
            {
                Material m = Material(l);
                if (m == null || (l.Pqs as Object) == null) return null;
                double[] lon0 = Local(l.Cb, 0, 0), lon90 = Local(l.Cb, 0, 90), north = Local(l.Cb, 90, 0);
                const double dt = 60;
                QuaternionD q0 = Rotation(l, ut), q1 = Rotation(l, ut + dt);
                double[] c0 = CloudFormat.Frame(q0.x, q0.y, q0.z, q0.w, lon0, lon90, north);
                double[] c1 = CloudFormat.Frame(q1.x, q1.y, q1.z, q1.w, lon0, lon90, north);
                double[] axis;
                double rate;
                CloudFormat.Spin(c0, c1, dt, out axis, out rate);
                Color tint = m.HasProperty("_Color") ? m.GetColor("_Color") : Color.white;
                return new CloudFormat.Layer
                {
                    Name = l.Name, Body = l.Body, Detail = l.Detail, Altitude = Convert.ToDouble(altitudeMethod.Invoke(l.Clouds2D, null)),
                    Tint = new double[] { tint.r, tint.g, tint.b, tint.a }, C = c0, Axis = axis, Rate = rate,
                };
            }
            catch (Exception e)
            {
                if (logged.Add("describe" + l.Detail + e.Message)) Debug.LogWarning(Tag + "clouds of " + l.Detail + " unreadable: " + e.Message);
                return null;
            }
        }

        /// <summary>KSPHMIBodies.Clouds (CloudFormat v1): "v1 clouds UT" alone without EVE.</summary>
        public static string Report()
        {
            double ut = Planetarium.GetUniversalTime();
            var lines = new List<CloudFormat.Layer>();
            foreach (Layer l in Layers())
            {
                CloudFormat.Layer d = Describe(l, ut);
                if (d != null) lines.Add(d);
            }
            return CloudFormat.List(ut, lines);
        }
    }
}
