using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// The cloud layers KSP's map view shows (EnvironmentalVisualEnhancements' `layer2D`), for the Raspberry Pi HMI's
    /// MAP VIEW (user, 2026-12-04: "the planet shows no clouds, while the game renders them"). No game types: shared
    /// with tools/plugin-shipreport-tests, which checks the text against hmi-cpp/tests/data/body_clouds_v1.txt.
    ///
    /// KSPHMIBodies.Clouds, format v1 (0.19.24.0): "v1 clouds UT" then one line per layer:
    /// "layer body detail altitude r g b a c00 c01 c02 c10 c11 c12 c20 c21 c22 ax ay az rate" (names URL-escaped).
    /// - detail: the detail look (KSPHMIBodies.Details / DetailPart) holding the layer's texture, an RGBA PNG whose
    ///   alpha is the cloud cover, rows from EVE's texture v = 0 (the layer's north) down to v = 1;
    /// - altitude in metres above the body's radius; r g b a: the layer's _Color (EVE tints may exceed 1);
    /// - C (row-major): geographic direction (x towards longitude 0, y towards longitude 90 east, z north: the map
    ///   report's lon0 / lon90 / north) to the layer's texture frame c at UT, where EVE's shader samples
    ///   u = 0.5 + atan2(c.x, c.z) / 2 pi, v = acos(c.y) / pi (cubeMap.cginc GetEquirectangularUV);
    /// - axis (geographic, unit) and rate (radians per second of game time): the layer turns over the body as
    ///   C(t) = C(UT) x Rot(axis, rate x (t - UT)) (Rodrigues: Rot = I + sin K + (1 - cos) K^2).
    /// </summary>
    public static class CloudFormat
    {
        /// <summary>A layer's texture travels as the detail look body + Suffix + layer name (older HMIs never ask for it).</summary>
        public const string Suffix = "#clouds:";

        public static string DetailName(string body, string layer)
        {
            return body + Suffix + layer;
        }

        public sealed class Layer
        {
            public string Name, Body, Detail;
            public double Altitude;
            public double[] Tint = { 1, 1, 1, 1 };
            /// <summary>Geographic to texture frame, row-major 3 x 3.</summary>
            public double[] C = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            public double[] Axis = { 0, 0, 1 };
            public double Rate;
        }

        private static string N(double x)
        {
            return x.ToString("R", CultureInfo.InvariantCulture);
        }

        /// <summary>The KSPHMIBodies.Clouds text.</summary>
        public static string List(double ut, IEnumerable<Layer> layers)
        {
            var sb = new StringBuilder("v1 clouds ").Append(N(ut));
            foreach (Layer l in layers)
            {
                sb.Append('\n').Append(Uri.EscapeDataString(l.Name)).Append(' ').Append(Uri.EscapeDataString(l.Body)).Append(' ')
                  .Append(Uri.EscapeDataString(l.Detail)).Append(' ').Append(N(l.Altitude));
                foreach (double v in l.Tint) sb.Append(' ').Append(N(v));
                foreach (double v in l.C) sb.Append(' ').Append(N(v));
                foreach (double v in l.Axis) sb.Append(' ').Append(N(v));
                sb.Append(' ').Append(N(l.Rate));
            }
            return sb.ToString();
        }

        /// <summary>The rotation matrix (row-major) of a unit quaternion, as Unity turns a vector with it (q x v).</summary>
        public static double[] Rotation(double x, double y, double z, double w)
        {
            return new[]
            {
                1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y),
            };
        }

        public static double[] Transpose(double[] m)
        {
            return new[] { m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8] };
        }

        public static double[] Multiply(double[] a, double[] b)
        {
            var r = new double[9];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    r[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
            return r;
        }

        /// <summary>
        /// C = M x G: `mainRotation` is EVE's mainRotationQ (CloudsPQS.GetMainRotationAtUT; the shader's
        /// _MainRotation is its inverse times the planet's world-to-local matrix), `lon0`, `lon90`, `north` the
        /// geographic directions in the planet's local frame (the scaled body's transform).
        /// </summary>
        public static double[] Frame(double qx, double qy, double qz, double qw, double[] lon0, double[] lon90, double[] north)
        {
            double[] m = Transpose(Rotation(qx, qy, qz, qw));
            double[] g = { lon0[0], lon90[0], north[0], lon0[1], lon90[1], north[1], lon0[2], lon90[2], north[2] };
            return Multiply(m, g);
        }

        /// <summary>The turn from C0 to C1 (dt seconds later) as an axis and a rate: Rot = C0^T C1 in the geographic frame.
        /// No turn: axis (0, 0, 1), rate 0.</summary>
        public static void Spin(double[] c0, double[] c1, double dt, out double[] axis, out double rate)
        {
            double[] r = Multiply(Transpose(c0), c1);
            double vx = r[7] - r[5], vy = r[2] - r[6], vz = r[3] - r[1];
            double s = Math.Sqrt(vx * vx + vy * vy + vz * vz);
            double angle = Math.Atan2(s / 2, (r[0] + r[4] + r[8] - 1) / 2);
            if (s < 1e-12 || dt <= 0)
            {
                axis = new double[] { 0, 0, 1 };
                rate = 0;
                return;
            }
            axis = new[] { vx / s, vy / s, vz / s };
            rate = angle / dt;
        }

        /// <summary>Rot(axis, angle), Rodrigues, row-major.</summary>
        public static double[] AxisAngle(double[] a, double angle)
        {
            double s = Math.Sin(angle), c = 1 - Math.Cos(angle);
            double x = a[0], y = a[1], z = a[2];
            return new[]
            {
                1 + c * (-y * y - z * z), -s * z + c * x * y, s * y + c * x * z,
                s * z + c * x * y, 1 + c * (-x * x - z * z), -s * x + c * y * z,
                -s * y + c * x * z, s * x + c * y * z, 1 + c * (-x * x - y * y),
            };
        }

        /// <summary>EVE's texture coordinates of the geographic direction p through frame C (GetEquirectangularUV).</summary>
        public static void Uv(double[] c, double[] p, out double u, out double v)
        {
            double x = c[0] * p[0] + c[1] * p[1] + c[2] * p[2];
            double y = c[3] * p[0] + c[4] * p[1] + c[5] * p[2];
            double z = c[6] * p[0] + c[7] * p[1] + c[8] * p[2];
            double n = Math.Sqrt(x * x + y * y + z * z);
            u = .5 + Math.Atan2(x, z) / (2 * Math.PI);
            v = Math.Acos(Math.Max(-1, Math.Min(1, y / n))) / Math.PI;
        }

        /// <summary>An EVE alpha map (ALPHAMAP_1 with alphaMask1 = `mask`): the cover is the masked channel, the colour
        /// white (alphaMap.cginc ALPHA_COLOR_1). RGBA in place.</summary>
        public static void ApplyAlphaMask(byte[] rgba, float[] mask)
        {
            for (int i = 0; i + 3 < rgba.Length; i += 4)
            {
                double a = rgba[i] * mask[0] + rgba[i + 1] * mask[1] + rgba[i + 2] * mask[2] + rgba[i + 3] * mask[3];
                rgba[i] = rgba[i + 1] = rgba[i + 2] = 255;
                rgba[i + 3] = (byte)Math.Max(0, Math.Min(255, Math.Round(a)));
            }
        }
    }
}
