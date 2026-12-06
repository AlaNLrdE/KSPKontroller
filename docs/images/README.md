# Screenshot sources

Every image here is rendered by the real applications from built-in demo or simulator data: no game
session, no mockup and **no game art** (rendered with an empty `XDG_CACHE_HOME` and `HOME`, so nothing a
real session cached on disk can reach the frame; planets come from the HMI's bundled `assets/bodies`).
Rendered 2026-12-05 from commit 0423b67 on Linux/WSL (`./ci build_hmi`, FreeSansBold from the unpacked
SDL2 packages as `KSPHMI_FONT`, `SDL_VIDEODRIVER=dummy`), off-screen with the software renderer.

| File | Source | Rendered at | Post-processing |
| --- | --- | --- | --- |
| `readme-dual-apollo.png` | `ksphmi --demo --dual --skin apollo --flight-scene instruments` (touch COCKPIT + main INSTRUMENTS) | 1080x1920 + 1680x2520 | both scaled to 1000 px high, side by side, 192 colours |
| `readme-dual-map-ksp1.png` | `ksphmi --demo --dual --skin ksp1 --flight-scene map --touch-sheet controls` | 1080x1920 + 1680x2520 | scaled to 1000 px high, side by side |
| `readme-dual-vab-ksp2.png` | `ksphmi --dual --demo-scene vab --skin ksp2` | 1080x1920 + 1680x2520 | scaled to 1000 px high, side by side |
| `readme-touch-ksp1.png` | touch canvases (KSP1 skin): `--demo --dual --flight-scene mechjeb --mechjeb-page menu`; `KSPHMI_SHOTS=DIR ksphmi_render_tests touch_portrait_mechjeb_review` (`ksp1_touch_mechjeb_rendezvous_2.png`, the scene area only); `--dual --demo-scene space_center` | 1080x1920, 1080x1700, 1080x1920 | scaled to 600 px wide, top-aligned in a row, then to 1000 px high |
| `readme-instruments-classic.png` | `ksphmi --demo --skin classic --flight-scene instruments --size 1680x1120` | 1680x1120 | scaled to 1260x840, 192 colours |
| `readme-instruments-steampunk.png` | the same with `--skin steampunk` | 1680x1120 | scaled to 1260x840, 160 colours |
| `readme-waiting-ksp1.png` | `ksphmi --dual --demo-waiting search --skin ksp1` from a build configured with `-DKSPHMI_HIDE_ADDRESSES=ON` (no cached planet: the waiting screens draw Kerbin only from the game's cached look) | 1080x1920 + 1680x2520 | scaled to 900 px high, side by side |
| `readme-kspsim-web.png` | kspsim web control page (`python -m kspsim --headless --no-board --scenario mun_transfer --web-port 18090`), Windows Chrome `--headless=new --window-size=1280,1000` | 1280x1000 | cropped to 1280x972 |

The `--demo` values are a fixed synthetic orbit ("Demo Orbiter"); the addresses on the touch screen's
waiting panel are the demo's fixed sample (`192.168.1.20`). Scaling and colour quantisation were done with
ImageMagick (`convert -resize`, `+dither -colors N`, `-strip -define png:compression-level=9`) to keep each
file under about 400 KB; nothing was redrawn or retouched. Side-by-side images separate the two screens with
a 20-24 px dark gap.

## Regenerate

The procedure (environment, demo flags, `KSPHMI_SHOTS`, the hidden-address build, compositing) is in the
`hmi-design-doc` skill (`.claude/skills/hmi-design-doc/SKILL.md`), section "Rendering on the PC" and
"README screenshots". In short, from `build/hmi-cpp` after `./ci build_hmi`:

```bash
D=../hmi-cpp-deps/root/usr; C=$(mktemp -d)
LD_LIBRARY_PATH=$D/lib/x86_64-linux-gnu:$D/lib/x86_64-linux-gnu/pulseaudio \
KSPHMI_FONT=$D/share/fonts/truetype/freefont/FreeSansBold.ttf \
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy XDG_CACHE_HOME=$C HOME=$C \
  ./ksphmi --no-audio --demo --dual --skin apollo --flight-scene instruments --screenshot /abs/path/shot.png
# -> /abs/path/shot-touch.png (1080x1920) and /abs/path/shot-main.png (1680x2520)
```

Review the full-resolution frames before replacing an image, check that no address, host name or game art
is visible, and keep the file names stable for the README.
