using KRPC.Service;
using KRPC.Service.Attributes;

namespace KSPSerialIO.Hmi
{
    /// <summary>
    /// kRPC service for the Raspberry Pi HMI's planet drawings, in flight and the Tracking Station: each body's real
    /// colour map (BodyLooks), so themes and visual mods show on the Pi. Poll Revision() (cheap), call List() when
    /// it changes and Look(name) only for the bodies whose hash changed. All three only read BodyLookCache.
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
    }
}
