using System;
using System.Collections.Generic;
using System.Reflection;
using UnityEngine;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The straight seam across the planet in the CAMERAS copies (user, 2026-12-05: clouds and atmospheric tint on one
    /// side, plain olive planet on the other, the seam moving with the game's flight camera). Cause, read from
    /// Scatterer.dll (v0.08xx, deferred scaled space): in scaled mode (<c>SkyNode.inScaledSpace</c>, PQS inactive, e.g.
    /// 250 km over Kerbin) the planet's atmosphere is a screen-space pass, <c>ScaledDepthBufferScatteringContainer</c>
    /// (a renderer on the scaled layer drawing the shared <c>SkyNode.scaledDepthBufferScatteringMaterial</c>).
    /// <c>SkyNode.UpdateGraphicsUniforms</c> sets that material's <c>_CameraToWorld</c> and <c>currentVP</c> from the
    /// SkyNode's own camera (Camera ScaledSpace, the game's) and calls <c>UpdateScreenBounds(camera, P, V, ...)</c>,
    /// which writes <c>_scaledAtmosphereScreenBounds</c> (the atmosphere's rectangle in that camera's pixels). Our copy of
    /// Camera ScaledSpace draws the same renderer with those values: rays rebuilt from the game camera's matrices and
    /// clipped to its rectangle, so the pass covers a part of our picture bounded by a line that follows the flight
    /// camera.
    ///
    /// Follow (default): right before the copy renders, the same three values are computed for the copy (scatterer's
    /// own UpdateScreenBounds by reflection) and afterwards the saved values are written back, so the game's own render
    /// sees exactly what scatterer set. Exclude (fallback when the members are missing or a call fails, or forced by
    /// config): the renderer is switched off for the copy's render only and switched back on. Off: untouched. No
    /// reference to Scatterer.dll: every member is looked up by name once, absent mods simply mean "nothing to do".
    /// </summary>
    internal sealed class CameraSeamFix
    {
        private const string Tag = "KSPSerialIO[HMI] ";
        public const string ConfigKey = "CameraCloudSeamFix";  // follow | exclude | off (PluginData config.xml)

        private enum Mode { Follow, Exclude, Off }

        private readonly Mode asked;
        private Mode mode;
        private string reason = "";
        private string lastLogged;
        private bool resolved;

        private Type skyType;
        private FieldInfo containerField, materialField, parentField, rtField, rendererField;
        private MethodInfo boundsMethod;
        private int cameraToWorldId = -1, viewProjectionId = -1, boundsId = -1;

        private readonly List<Component> nodes = new List<Component>();
        private Camera nodesOf;
        private float nodesAt = -10;

        // What Before() changed, undone by After() in reverse order.
        private struct Saved
        {
            public Material Material;   // follow: material whose values were replaced
            public Matrix4x4 CameraToWorld, ViewProjection;
            public Material BoundsMaterial;
            public Vector4 Bounds;
            public Renderer Renderer;   // exclude: renderer switched off
        }
        private readonly List<Saved> saved = new List<Saved>();

        public CameraSeamFix(string configured)
        {
            string c = (configured ?? "").Trim().ToLowerInvariant();
            asked = c == "off" ? Mode.Off : c == "exclude" ? Mode.Exclude : Mode.Follow;
        }

        /// <summary>The value of <see cref="ConfigKey"/> in the Hmi assembly's PluginData config.xml, "follow" when absent.</summary>
        public static string ReadConfig()
        {
            try
            {
                var cfg = KSP.IO.PluginConfiguration.CreateForType<CameraStreamer>();
                cfg.load();
                return cfg.GetValue(ConfigKey, "follow");
            }
            catch (Exception)
            {
                return "follow";
            }
        }

        private static Type FindType(string fullName)
        {
            foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
            {
                try
                {
                    Type t = a.GetType(fullName, false);
                    if (t != null) return t;
                }
                catch (Exception)
                {
                    // a broken mod assembly: skip it
                }
            }
            return null;
        }

        private static FieldInfo Field(Type t, string name)
        {
            return t == null ? null : t.GetField(name, BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic);
        }

        private static int PropertyId(Type shaderProperties, string getter, string fallbackName)
        {
            try
            {
                PropertyInfo p = shaderProperties != null
                    ? shaderProperties.GetProperty(getter, BindingFlags.Static | BindingFlags.Public | BindingFlags.NonPublic)
                    : null;
                if (p != null && p.PropertyType == typeof(int)) return (int)p.GetValue(null, null);
            }
            catch (Exception)
            {
                // fall back to the name scatterer uses in its shaders
            }
            return fallbackName != null ? Shader.PropertyToID(fallbackName) : -1;
        }

        /// <summary>Looks the scatterer members up once and settles the mode.</summary>
        private void Resolve()
        {
            resolved = true;
            mode = asked;
            if (asked == Mode.Off)
            {
                reason = "config " + ConfigKey + " = off";
                return;
            }
            skyType = FindType("Scatterer.SkyNode");
            if (skyType == null)
            {
                mode = Mode.Off;
                reason = "scatterer not loaded, nothing to fix";
                return;
            }
            containerField = Field(skyType, "scaledDepthBufferScatteringContainer");
            materialField = Field(skyType, "scaledDepthBufferScatteringMaterial");
            parentField = Field(skyType, "parentScaledTransform");
            rtField = Field(skyType, "Rt");
            Type containerType = containerField != null ? containerField.FieldType : null;
            rendererField = Field(containerType, "scaledDepthScatteringMR");
            if (containerField == null || rendererField == null || !typeof(Renderer).IsAssignableFrom(rendererField.FieldType))
            {
                mode = Mode.Off;
                reason = "scatterer " + skyType.Assembly.GetName().Version + " has no scaled depth-buffer scattering (" +
                         (containerField == null ? "SkyNode.scaledDepthBufferScatteringContainer" : "scaledDepthScatteringMR") +
                         " missing), nothing to fix";
                return;
            }
            if (asked == Mode.Exclude)
            {
                reason = "config " + ConfigKey + " = exclude: scatterer's scaled atmosphere pass is left out of the copies";
                return;
            }
            boundsMethod = containerType.GetMethod("UpdateScreenBounds", BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic,
                null, new[] { typeof(Camera), typeof(Matrix4x4), typeof(Matrix4x4), typeof(Vector3), typeof(float) }, null);
            Type props = FindTypeIn(skyType.Assembly, "Scatterer.ShaderProperties");
            cameraToWorldId = PropertyId(props, "CameraToWorld_PROPERTY", null);
            viewProjectionId = PropertyId(props, "currentVP_PROPERTY", null);
            boundsId = PropertyId(props, "_scaledAtmosphereScreenBounds_PROPERTY", null);
            var missing = new List<string>();
            if (materialField == null || !typeof(Material).IsAssignableFrom(materialField.FieldType)) missing.Add("scaledDepthBufferScatteringMaterial");
            if (parentField == null) missing.Add("parentScaledTransform");
            if (rtField == null || rtField.FieldType != typeof(float)) missing.Add("Rt");
            if (boundsMethod == null) missing.Add("UpdateScreenBounds");
            if (cameraToWorldId == -1) missing.Add("CameraToWorld_PROPERTY");
            if (viewProjectionId == -1) missing.Add("currentVP_PROPERTY");
            if (boundsId == -1) missing.Add("_scaledAtmosphereScreenBounds_PROPERTY");
            if (missing.Count > 0)
            {
                mode = Mode.Exclude;
                reason = "scatterer " + skyType.Assembly.GetName().Version + " lacks " + string.Join(", ", missing.ToArray()) +
                         ": scaled atmosphere pass left out of the copies";
                return;
            }
            reason = "scatterer " + skyType.Assembly.GetName().Version +
                     " scaled atmosphere pass re-aimed at each copy (_CameraToWorld, currentVP, screen bounds), restored after";
        }

        private static Type FindTypeIn(Assembly a, string fullName)
        {
            try
            {
                return a.GetType(fullName, false);
            }
            catch (Exception)
            {
                return null;
            }
        }

        private void Report()
        {
            string line = "cameras: cloud seam fix: " + mode.ToString().ToLowerInvariant() + " (" + reason + ")";
            if (line == lastLogged) return;
            lastLogged = line;
            KSPLogQueue.Log(Tag + line);
        }

        /// <summary>The SkyNodes hanging on the game's scaled camera, looked up again every 2 s (scatterer adds and
        /// removes one per body as the player moves between SOIs).</summary>
        private void Refresh(Camera scaledOriginal)
        {
            float now = Time.realtimeSinceStartup;
            if (scaledOriginal == nodesOf && now - nodesAt < 2) return;
            nodesOf = scaledOriginal;
            nodesAt = now;
            nodes.Clear();
            if (scaledOriginal == null || skyType == null) return;
            foreach (Component c in scaledOriginal.GetComponents(skyType))
                if (c != null) nodes.Add(c);
        }

        /// <summary>Call right before the copy of Camera ScaledSpace renders (its pose, target, field of view and aspect
        /// already set); <see cref="After"/> must follow in a finally block.</summary>
        public void Before(Camera copy, Camera scaledOriginal)
        {
            saved.Clear();
            if (!resolved) Resolve();
            Report();
            if (mode == Mode.Off || copy == null) return;
            Refresh(scaledOriginal);
            if (nodes.Count == 0) return;
            if (mode == Mode.Follow)
            {
                try
                {
                    Follow(copy);
                    return;
                }
                catch (Exception e)
                {
                    After();  // whatever was replaced goes back before the fallback
                    Exception inner = e is TargetInvocationException && e.InnerException != null ? e.InnerException : e;
                    mode = Mode.Exclude;
                    reason = "following failed (" + inner.GetType().Name + ": " + inner.Message + "): scaled atmosphere pass left out of the copies";
                    Report();
                }
            }
            try
            {
                Exclude();
            }
            catch (Exception e)
            {
                After();
                mode = Mode.Off;
                reason = "excluding failed (" + e.GetType().Name + ": " + e.Message + ")";
                Report();
            }
        }

        private void Follow(Camera copy)
        {
            // What SkyNode.UpdateGraphicsUniforms computes for its own camera, for the copy (no stereo, no jitter).
            Matrix4x4 view = copy.worldToCameraMatrix;
            Matrix4x4 projection = copy.projectionMatrix;
            Matrix4x4 cameraToWorld = copy.cameraToWorldMatrix;
            cameraToWorld.SetColumn(2, -cameraToWorld.GetColumn(2));  // scatterer's Utils.GetGPUCameraToWorldMatrix
            Matrix4x4 viewProjection = GL.GetGPUProjectionMatrix(projection, false) * view;
            float scale = (float)ScaledSpace.ScaleFactor;
            foreach (Component node in nodes)
            {
                if (node == null) continue;
                object container = containerField.GetValue(node);
                if (container == null) continue;
                var renderer = rendererField.GetValue(container) as Renderer;
                if (renderer == null || !renderer.enabled) continue;  // local mode, map view: the pass is not drawn
                var material = materialField.GetValue(node) as Material;
                var parent = parentField.GetValue(node) as Transform;
                Material boundsMaterial = renderer.sharedMaterial;
                if (material == null || parent == null || boundsMaterial == null || scale <= 0) continue;
                var s = new Saved
                {
                    Material = material,
                    CameraToWorld = material.GetMatrix(cameraToWorldId),
                    ViewProjection = material.GetMatrix(viewProjectionId),
                    BoundsMaterial = boundsMaterial,
                    Bounds = boundsMaterial.GetVector(boundsId),
                };
                saved.Add(s);
                material.SetMatrix(cameraToWorldId, cameraToWorld);
                material.SetMatrix(viewProjectionId, viewProjection);
                float rt = (float)rtField.GetValue(node);
                boundsMethod.Invoke(container, new object[] { copy, projection, view, parent.position, rt / scale });
            }
        }

        private void Exclude()
        {
            foreach (Component node in nodes)
            {
                if (node == null) continue;
                object container = containerField.GetValue(node);
                var renderer = container != null ? rendererField.GetValue(container) as Renderer : null;
                if (renderer == null || !renderer.enabled) continue;
                saved.Add(new Saved { Renderer = renderer });
                renderer.enabled = false;
            }
        }

        /// <summary>Puts back exactly what <see cref="Before"/> changed.</summary>
        public void After()
        {
            for (int i = saved.Count - 1; i >= 0; --i)
            {
                Saved s = saved[i];
                try
                {
                    if (s.Renderer != null) s.Renderer.enabled = true;
                    if (s.Material != null)
                    {
                        s.Material.SetMatrix(cameraToWorldId, s.CameraToWorld);
                        s.Material.SetMatrix(viewProjectionId, s.ViewProjection);
                    }
                    if (s.BoundsMaterial != null) s.BoundsMaterial.SetVector(boundsId, s.Bounds);
                }
                catch (Exception)
                {
                    // a material destroyed meanwhile: nothing left to restore
                }
            }
            saved.Clear();
        }
    }
}
