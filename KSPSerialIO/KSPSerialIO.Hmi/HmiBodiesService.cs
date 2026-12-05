using KRPC.Service;
using KRPC.Service.Attributes;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// kRPC service for the Raspberry Pi HMI's planet drawings, in flight and the Tracking Station: each body's real
    /// colour map (BodyLooks), so themes and visual mods show on the Pi. Poll Revision() (cheap), call List() when
    /// it changes and Look(name) only for the bodies whose hash changed; Details() / DetailPart() serve the large detail
    /// looks the Pi caches on its disk. All of them only read BodyLookCache.
    /// </summary>
    [KRPCService(Name = "KSPHMIBodies", GameScene = GameScene.Flight | GameScene.TrackingStation)]
    public static class HmiBodiesService
    {
        /// <summary>Increases whenever a body's look is added or changes.</summary>
        [KRPCProcedure]
        public static uint Revision()
        {
            return BodyLookCache.Revision;
        }

        /// <summary>Format v1: "v1 W H name=hash ..." (names URL-escaped, hashes 8 hex digits).</summary>
        [KRPCProcedure]
        public static string List()
        {
            return BodyLookCache.List();
        }

        /// <summary>Format v1: "v1 W H hash base64" with W x H RGB bytes, top row north; "" for a body without one.
        /// `name` is the game's body name (kRPC CelestialBody.Name).</summary>
        [KRPCProcedure]
        public static string Look(string name)
        {
            return BodyLookCache.Get(name);
        }

        /// <summary>Format v2: "v2 name=WxH:hash:bytes ..." (names URL-escaped): each body's detail look, a PNG of its
        /// colour map at up to 2048 x 1024 (RGBA when the alpha channel is the oceans' gloss mask). 0.19.20.0.
        /// From 0.19.22.0 also "BODY#normal" entries: the scaled normal map at up to 1024 x 512 as geographic normals
        /// (RGB = east, north, up, each 127.5 + 127.5 x component), same texture u / v as the colour map.</summary>
        [KRPCProcedure]
        public static string Details()
        {
            return BodyLookCache.Details();
        }

        /// <summary>Format v2: "v2 hash total offset base64", the detail PNG's bytes from `offset` (at most 196608);
        /// "" when `hash` is no longer the body's (list again) or `offset` is outside the file. 0.19.20.0.</summary>
        /// <summary>Format v1: "v1 relief name W H sig ocean base64" (W x H int16 heights in metres, rows north first,
        /// column 0 at longitude -180), "v1 pending" while it is sampled, "v1 none" without terrain. Flight only.
        /// 0.19.21.0.</summary>
        [KRPCProcedure]
        public static string Relief(string name)
        {
            return BodyReliefs.Get(name);
        }

        [KRPCProcedure]
        public static string DetailPart(string name, string hash, int offset)
        {
            return BodyLookCache.DetailPart(name, hash, offset);
        }

        /// <summary>Format v1 (CloudFormat): "v1 clouds UT" then a line per EVE map-view cloud layer loaded now: "layer
        /// body detail altitude r g b a" + the geographic-to-texture frame at UT (9 numbers, row-major) + "ax ay az rate"
        /// (its turn over the body, radians per second). The texture is the detail look `detail` (RGBA, alpha the cover).
        /// Just "v1 clouds UT" without EVE. 0.19.24.0.</summary>
        [KRPCProcedure]
        public static string Clouds()
        {
            return BodyClouds.Report();
        }

        /// <summary>The game's own icons (GameArt, 0.19.23.0), format v1 (GameArtFormat): "v1 gameart" then "atlas ..." and
        /// "sprite ..." lines: map icons, waypoint icons and NavBall markers, where each sits in which PNG atlas. Read
        /// from the user's running game; only "v1 gameart" before the first capture.</summary>
        [KRPCProcedure]
        public static string GameArt()
        {
            return GameArtCache.Describe();
        }

        /// <summary>Format v1: "v1 hash total offset base64", an atlas PNG's bytes from `offset` (at most 196608); "" when
        /// `hash` is no longer the atlas's (ask GameArt again) or `offset` is outside it. 0.19.23.0.</summary>
        [KRPCProcedure]
        public static string GameArtPart(string name, string hash, int offset)
        {
            return GameArtCache.Part(name, hash, offset);
        }
    }
}
