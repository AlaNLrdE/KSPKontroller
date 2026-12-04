// The shared MAP VIEW fixture (tests/data/map_view_v1.txt, written by tools/plugin-shipreport-tests from
// KSPSerialIO.Hmi's MapViewFormat), embedded as the --demo map. Copy the file here again whenever it changes:
// test_core checks that this text equals it byte for byte.
#include "mapview.hpp"

namespace ksphmi {

std::string_view demo_map_text() {
    static const char text[] = R"MAP(v=1 rev=7 ut=1000000 warp=1 paused=0 scene=flight sun=Kerbol filter=-1 build_ms=0.8
colors patch=4dd2ff,ffa13a,c45cff,ffe24a,5cff8a target=ff5ad7,ff9ce9,b04dff
camera focus=Kerbal%20X kind=vessel map=1 fov=60 distance=1500 hdg=-60 pitch=35 pivot=-10564779985.6,-8562930664.6,0 eye=3686184.2,-6384658.3,5162187.9 fwd=-0.409576022,0.70940648,-0.573576436 up=-0.286788218,0.496731765,0.819152044
body name=Kerbol parent=- radius=261600000 mu=1172332800000000000 soi=0 atmo=0 color=fff27a spin=0.00001454441 north=0,0,1 lon0=-0.396079766,0.918216107,0 lon90=-0.918216107,-0.396079766,0 u0=0.25 u90=0.5 pos=0,0,0 orbit=0
body name=Kerbin parent=Kerbol radius=600000 mu=3531600000000 soi=84159286 atmo=70000 color=4f86e0 spin=0.000291570903 north=0,0,1 lon0=-0.823759176,-0.566939873,0 lon90=0.566939873,-0.823759176,0 u0=0.25 u90=0.5 pos=-10565458224.3,-8563103847.3,0 orbit=1 body=Kerbol sma=13599840256 ecc=0 inc=0 lan=0 argpe=0 mna=3.14 epoch=0 p=1,0,0 q=0,1,0
body name=Mun parent=Kerbin radius=200000 mu=65138398000 soi=2429559.1 atmo=0 color=9b9b9b spin=0.000045207852 north=0,0,1 lon0=-0.996477229,-0.083863765,0 lon90=0.083863765,-0.996477229,0 u0=0.25 u90=0.5 pos=-10574292925.8,-8571224687.7,0 orbit=1 body=Kerbin sma=12000000 ecc=0 inc=0 lan=0 argpe=0 mna=2.659357581 epoch=0 p=1,0,0 q=0,1,0
body name=Minmus parent=Kerbin radius=60000 mu=1765800000 soi=2247428.4 atmo=0 color=b58cd9 spin=0.000155524389 north=0,0,1 lon0=0.403695415,-0.914893443,0 lon90=0.914893443,0.403695415,0 u0=0.25 u90=0.5 pos=-10602132984.2,-8534042643.1,4405495.8 orbit=1 body=Kerbin sma=47000000 ecc=0 inc=6 lan=78 argpe=38 mna=0.9 epoch=0 p=-0.435072189,0.898092831,0.064354148 q=-0.894571573,-0.439268661,0.082369553
vessel name=Kerbal%20X type=ship situation=orbiting body=Kerbin active=1 target=0 shown=1 orbit=1 fixed=0 color=4dd2ff pos=678238.7,173182.8,0 body=Kerbin sma=700000 ecc=0 inc=0 lan=0 argpe=0 mna=0.25 epoch=1000000 p=1,0,0 q=0,1,0
vessel name=Kerbin%20Station type=station situation=orbiting body=Kerbin active=0 target=1 shown=1 orbit=1 fixed=0 color=ff5ad7 pos=-686574.1,-502489.2,4933.7 body=Kerbin sma=850000 ecc=0.001 inc=5 lan=40 argpe=10 mna=2.9 epoch=1000000 p=0.643212353,0.765538253,0.015134436 q=-0.763635602,0.639916865,0.085831651
vessel name=Kerbal%20X%20Debris type=debris situation=orbiting body=Kerbin active=0 target=0 shown=1 orbit=0 fixed=0 color=8c8c8c pos=190510.5,-671876.4,-4476.5 body=Kerbin sma=680000 ecc=0.04 inc=1.5 lan=300 argpe=120 mna=4 epoch=1000000 p=0.499742994,0.865877021,0.022669902 q=-0.865877021,0.500085669,-0.013088474
vessel name=Mun%20Probe type=probe situation=orbiting body=Mun active=0 target=0 shown=1 orbit=0 fixed=0 color=d2d2d2 pos=122067.4,52657.4,220254.8 body=Mun sma=260000 ecc=0.02 inc=85 lan=15 argpe=0 mna=1 epoch=1000000 p=0.965925826,0.258819045,0 q=-0.022557566,0.084185983,0.996194698
vessel name=KSC%20Flag type=flag situation=landed body=Kerbin active=0 target=0 shown=1 orbit=0 fixed=1 color=8c8c8c pos=-459255.9,386221.3,-1047.3
site kind=launch_site icon=launchsite name=Launch%20Pad body=Kerbin lat=-0.0972 lon=-74.5577 alt=68.2 color=ffffff shown=1 surface=1
site kind=runway icon=runway name=Runway body=Kerbin lat=-0.0486 lon=-74.7247 alt=69.9 color=ffffff shown=1 surface=1
site kind=ksc icon=ksc name=Kerbal%20Space%20Center body=Kerbin lat=-0.0912 lon=-74.6489 alt=70 color=ffffff shown=1 surface=1
site kind=launch_site icon=launchsite name=Desert%20Launch%20Site body=Kerbin lat=-6.5604 lon=-143.95 alt=822 color=ffffff shown=0 surface=1
site kind=waypoint icon=dish name=Site%20Kappa-7 body=Kerbin lat=12.25 lon=-60.5 alt=0 color=f08a24 shown=1 surface=1
patch plan=0 i=0 start=1000000 end=- from=initial to=final color=4dd2ff dashed=0 approach=1001958.128 body=Kerbin sma=700000 ecc=0 inc=0 lan=0 argpe=0 mna=0.25 epoch=1000000 p=1,0,0 q=0,1,0
patch plan=1 i=0 start=1000600 end=1026478.257 from=maneuver to=encounter color=ffa13a dashed=1 approach=- body=Kerbin sma=6750000 ecc=0.8962962963 inc=0 lan=0 argpe=124.633359 mna=0 epoch=1000600 p=-0.568322895,0.822805619,0 q=-0.822805619,-0.568322895,0
patch plan=1 i=1 start=1026478.257 end=1038309.257 from=encounter to=escape color=c45cff dashed=1 approach=- body=Mun sma=-827055.3 ecc=1.4580723487 inc=180 lan=0 argpe=104.7396 mna=-2.007281006 epoch=1026478.257 p=-0.254426415,-0.967092136,0 q=-0.967092136,0.254426415,0
patch plan=1 i=2 start=1038309.257 end=- from=escape to=final color=ffe24a dashed=1 approach=- body=Kerbin sma=18504160.1 ecc=0.6300289279 inc=0 lan=125.608802 argpe=271.346774 mna=-0.29302601 epoch=1038309.257 p=0.799101878,0.601195632,0 q=-0.601195632,0.799101878,0
node i=0 ut=1000600 dv=846.931,0,0
target kind=vessel name=Kerbin%20Station
)MAP";
    return {text, sizeof(text) - 1};
}

}  // namespace ksphmi
