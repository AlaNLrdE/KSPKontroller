using System;
using System.Collections.Generic;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// When BodyLooks captures a body's map again, and when it asks Parallax / Kopernicus to load a colour map they keep
    /// unloaded (0.19.38.0, user 2026-12-05: approaching the Mun the HMI's MAP VIEW showed no Mun; Parallax Continued
    /// and Kopernicus load a body's scaled colour map only while the game shows the body, a 4 x 4 placeholder
    /// otherwise, and the HMI must never depend on opening the game's map view). Plain C# without Unity, so
    /// tools/plugin-shipreport-tests checks every decision:
    /// <list type="bullet">
    /// <item>a capture is due when the texture (instance and size) differs from the one read last, or when the last
    /// capture came out a placeholder (a flat map: IsPlaceholderPixels) and its back-off ran out (5 s doubling to 2 min);
    /// a placeholder is never stored nor saved, so the HMI keeps its fallback until a real look arrives;</item>
    /// <item>a forced on-demand load is due for a body the HMI draws near the vessel (its body, the parent, the moons,
    /// the target) that has no look at all and whose colour map is a placeholder: at most MaxForcedLoads tries per
    /// body and scene, MinForceSpacing apart, one body at a time;</item>
    /// <item>Hurry (SOI change, vessel switch, map view entered) makes placeholder retries and forced loads due at once.</item>
    /// </list>
    /// </summary>
    public sealed class BodyLookRetry
    {
        /// <summary>Back-off after the first flat capture; it doubles up to MaxRetrySeconds.</summary>
        public const double FirstRetrySeconds = 5;
        /// <summary>Longest wait between two captures of a body still flat.</summary>
        public const double MaxRetrySeconds = 120;
        /// <summary>Seconds between two forced on-demand loads (of any bodies).</summary>
        public const double MinForceSpacing = 10;
        /// <summary>Forced on-demand loads per body and scene.</summary>
        public const int MaxForcedLoads = 3;
        /// <summary>A colour map whose sampled pixels all lie within this many levels of each other is flat.</summary>
        public const int FlatRange = 6;

        private sealed class State
        {
            public string Texture;
            public bool Placeholder;
            public int Attempts;
            public double RetryAt;
        }

        private sealed class Force
        {
            public int Tries;
            public double At;
        }

        private readonly Dictionary<string, State> states = new Dictionary<string, State>();
        private readonly Dictionary<string, Force> forced = new Dictionary<string, Force>();
        private double lastForce = double.NegativeInfinity;

        /// <summary>Seconds to wait after the `attempts`-th placeholder capture: 5, 10, 20 ... at most 120.</summary>
        public static double Delay(int attempts)
        {
            if (attempts <= 1) return FirstRetrySeconds;
            return Math.Min(MaxRetrySeconds, FirstRetrySeconds * Math.Pow(2, Math.Min(attempts - 1, 16)));
        }

        /// <summary>Capture `key` (a body, BODY#normal or a cloud layer) whose current texture is `texture` now?</summary>
        public bool Due(string key, string texture, double now)
        {
            State s;
            if (!states.TryGetValue(key, out s) || s.Texture == null) return true;
            if (s.Texture != texture) return true;
            return s.Placeholder && now >= s.RetryAt;
        }

        /// <summary>A capture of `texture` for `key` began.</summary>
        public void Started(string key, string texture)
        {
            State s;
            if (!states.TryGetValue(key, out s)) states[key] = s = new State();
            s.Texture = texture;
        }

        /// <summary>The capture of `key` was a placeholder: try again after the back-off. Returns the delay.</summary>
        public double WasPlaceholder(string key, double now)
        {
            State s;
            if (!states.TryGetValue(key, out s)) states[key] = s = new State();
            s.Placeholder = true;
            ++s.Attempts;
            double delay = Delay(s.Attempts);
            s.RetryAt = now + delay;
            return delay;
        }

        /// <summary>The capture of `key` was real: no retry until its texture changes.</summary>
        public void WasCaptured(string key)
        {
            State s;
            if (!states.TryGetValue(key, out s)) states[key] = s = new State();
            s.Placeholder = false;
            s.Attempts = 0;
        }

        /// <summary>True while the last capture of `key` was a placeholder.</summary>
        public bool IsPlaceholder(string key)
        {
            State s;
            return states.TryGetValue(key, out s) && s.Placeholder;
        }

        /// <summary>The periodic pass (a theme may repaint a texture in place): every texture is read again.</summary>
        public void Forget()
        {
            foreach (State s in states.Values) s.Texture = null;
        }

        /// <summary>Something changed what the HMI shows (SOI change, vessel switch, map view): retries are due now.</summary>
        public void Hurry(double now)
        {
            foreach (State s in states.Values)
                if (s.Placeholder) s.RetryAt = now;
            foreach (Force f in forced.Values) f.At = now;
            lastForce = double.NegativeInfinity;
        }

        /// <summary>Ask the on-demand loader for `body` now? Only for a body the HMI draws near the vessel (`near`)
        /// without any look (`hasLook` false) while its colour map is a placeholder; one body per MinForceSpacing,
        /// MaxForcedLoads tries per body.</summary>
        public bool ForceLoadDue(string body, bool near, bool hasLook, bool colourIsPlaceholder, double now)
        {
            if (!near || hasLook || !colourIsPlaceholder || now - lastForce < MinForceSpacing) return false;
            Force f;
            if (!forced.TryGetValue(body, out f)) return true;
            return f.Tries < MaxForcedLoads && now >= f.At;
        }

        /// <summary>A forced load of `body` was asked for.</summary>
        public void ForceLoadTried(string body, double now)
        {
            Force f;
            if (!forced.TryGetValue(body, out f)) forced[body] = f = new Force();
            ++f.Tries;
            f.At = now + Delay(f.Tries) * 6;  // 30 s, 60 s: the loader may be asynchronous
            lastForce = now;
        }

        /// <summary>Forced-load tries made for `body` (tests, log).</summary>
        public int ForcedTries(string body)
        {
            Force f;
            return forced.TryGetValue(body, out f) ? f.Tries : 0;
        }

        /// <summary>The bodies the HMI's MAP VIEW draws near the vessel, in priority order: its body, the target body,
        /// the body's moons, its parent (not the Sun). `children` are the bodies orbiting `main`. No duplicates or nulls.</summary>
        public static List<string> NearBodies(string main, string parent, IList<string> children, string target, string sun)
        {
            var list = new List<string>();
            Action<string> add = n =>
            {
                if (!string.IsNullOrEmpty(n) && n != sun && !list.Contains(n)) list.Add(n);
            };
            add(main);
            add(target);
            if (children != null)
                foreach (string c in children) add(c);
            add(parent);
            return list;
        }

        /// <summary>A captured colour map (RGBA, `w` x `h`) that is flat: every sampled pixel (a 64 x 32 grid) within
        /// FlatRange levels in R, G and B. That is a placeholder blitted at full size (white.dds, a grey stand-in, a
        /// texture not uploaded yet), never a real body; normal maps are not checked (a flat one is legitimate).</summary>
        public static bool IsPlaceholderPixels(byte[] rgba, int w, int h)
        {
            if (rgba == null || w <= 0 || h <= 0 || rgba.Length < w * h * 4) return true;
            int minR = 255, minG = 255, minB = 255, maxR = 0, maxG = 0, maxB = 0;
            int sx = Math.Min(64, w), sy = Math.Min(32, h);
            for (int j = 0; j < sy; ++j)
            {
                int y = (int)((j + .5) * h / sy);
                for (int i = 0; i < sx; ++i)
                {
                    int x = (int)((i + .5) * w / sx);
                    int k = (y * w + x) * 4;
                    int r = rgba[k], g = rgba[k + 1], b = rgba[k + 2];
                    if (r < minR) minR = r;
                    if (r > maxR) maxR = r;
                    if (g < minG) minG = g;
                    if (g > maxG) maxG = g;
                    if (b < minB) minB = b;
                    if (b > maxB) maxB = b;
                }
            }
            return maxR - minR <= FlatRange && maxG - minG <= FlatRange && maxB - minB <= FlatRange;
        }
    }
}
