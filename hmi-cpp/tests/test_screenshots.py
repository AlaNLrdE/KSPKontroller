"""Exercise real CLI screenshots after warm-up, including SDL's deferred software command queue."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def navball_blue_pixels(path):
    png = path.read_bytes()
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    compressed = bytearray()
    offset = 8
    width = height = 0
    while offset < len(png):
        size = struct.unpack_from(">I", png, offset)[0]
        kind = png[offset + 4:offset + 8]
        payload = png[offset + 8:offset + 8 + size]
        if kind == b"IHDR":
            width, height, depth, color, compression, filtering, interlace = struct.unpack(">IIBBBBB", payload)
            assert (depth, color, compression, filtering, interlace) == (8, 2, 0, 0, 0)
        elif kind == b"IDAT":
            compressed.extend(payload)
        offset += size + 12
    assert (width, height) == (1920, 1080)
    raw = zlib.decompress(compressed)
    stride = width * 3 + 1
    assert len(raw) == stride * height
    count = 0
    for y in range(int(height * .50), int(height * .93)):
        assert raw[y * stride] == 0  # ksphmi's lossless RGB writer uses the unfiltered PNG row format
        for x in range(int(width * .50), int(width * .95)):
            p = y * stride + 1 + x * 3
            red, green, blue = raw[p:p + 3]
            count += green > red + 20 and blue > red + 30
    return count


def read_png(path):
    """(width, height, rows of RGB bytes) of ksphmi's unfiltered 8-bit RGB PNG."""
    png = path.read_bytes()
    assert png[:8] == b"\x89PNG\r\n\x1a\n"
    compressed = bytearray()
    offset = 8
    width = height = 0
    while offset < len(png):
        size = struct.unpack_from(">I", png, offset)[0]
        kind = png[offset + 4:offset + 8]
        payload = png[offset + 8:offset + 8 + size]
        if kind == b"IHDR":
            width, height = struct.unpack(">II", payload[:8])
        elif kind == b"IDAT":
            compressed.extend(payload)
        offset += size + 12
    raw = zlib.decompress(compressed)
    stride = width * 3 + 1
    return width, height, [raw[y * stride + 1:(y + 1) * stride] for y in range(height)]


def dual_screens(binary, folder):
    """--dual --screenshot: two portrait PNGs, the touch screen's COCKPIT in its portrait layout above the control
    strip, the main screen's CONTRACTS in its portrait layout (every main-screen flight scene has one); no game art (an
    empty XDG_CACHE_HOME)."""
    cache = Path(folder) / "cache"
    cache.mkdir()
    base = Path(folder) / "dual.png"
    env = dict(os.environ, XDG_CACHE_HOME=str(cache))
    result = subprocess.run(
        [binary, "--demo", "--dual", "--flight-scene", "contracts", "--seconds", "1.2", "--screenshot", str(base)],
        env=env, capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    log = result.stdout + result.stderr
    assert "display touch: 1080x1920 rot 0 scale 1.00" in log, log
    assert "display main: 1680x2520 rot 0 scale 1.00" in log, log
    assert "display touch: portrait layout" in log, log
    assert "display main: portrait layout" in log, log
    for name, size in (("touch", (1080, 1920)), ("main", (1680, 2520))):
        width, height, rows = read_png(Path(folder) / f"dual-{name}.png")
        assert (width, height) == size, (name, width, height)
        lit = lambda y, x: sum(rows[y][x * 3:x * 3 + 3]) > 30
        # Both portrait panels from the top (the main screen letterboxes no scene or state).
        top_lit = sum(lit(30, x) for x in range(0, width, 7))
        assert top_lit > width // 70, (name, top_lit)
        middle = height // 2 if name == "main" else 880
        assert sum(lit(middle, x) for x in range(0, width, 7)) > width // 70, name
        if name == "touch":  # the control strip along the bottom: its buttons are drawn
            assert sum(lit(1840, x) for x in range(0, width, 7)) > width // 30, "control strip missing"
        print(f"dual {name}: {width}x{height} portrait frame with its scene{' and strip' if name == 'touch' else ''}")
    assert not any(cache.iterdir()), "the screenshots wrote game art into the cache"


def dual_main_portrait(binary, folder):
    """--dual --flight-scene instruments: the main screen's INSTRUMENTS in its portrait layout, lit from the top of
    the 1680x2520 frame to the bottom (no letterbox)."""
    cache = Path(folder) / "cache-portrait"
    cache.mkdir()
    base = Path(folder) / "portrait.png"
    env = dict(os.environ, XDG_CACHE_HOME=str(cache))
    result = subprocess.run(
        [binary, "--demo", "--dual", "--flight-scene", "instruments", "--seconds", "1.2", "--screenshot", str(base)],
        env=env, capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    log = result.stdout + result.stderr
    assert "display main: portrait layout" in log, log
    width, height, rows = read_png(Path(folder) / "portrait-main.png")
    assert (width, height) == (1680, 2520), (width, height)
    lit = lambda y, x: sum(rows[y][x * 3:x * 3 + 3]) > 30
    for y in (30, height // 2, height - 60):
        assert sum(lit(y, x) for x in range(0, width, 7)) > width // 70, ("main portrait row dark", y)
    print("dual main: 1680x2520 portrait INSTRUMENTS, no letterbox")
    assert not any(cache.iterdir()), "the screenshots wrote game art into the cache"


def dual_main_never_letterboxed(binary, folder):
    """--dual: no main-screen state is letterboxed any more. Each waiting screen (LINK SEARCH, LINK LOST, NOT IN FLIGHT,
    the SIMULATOR's LINK SEARCH), a facility and the editor log the main screen's portrait layout, and the 1680x2520
    frame is lit in its top and bottom bands (a letterboxed 3:2 scene leaves 420 dark rows above and below)."""
    cache = Path(folder) / "cache-states"
    cache.mkdir()
    env = dict(os.environ, XDG_CACHE_HOME=str(cache))
    states = [("waiting-" + w, ["--demo-waiting", w]) for w in ("search", "lost", "noflight", "sim")]
    states += [("space-center", ["--demo-scene", "space_center"]), ("vab", ["--demo-scene", "vab"])]
    for name, args in states:
        base = Path(folder) / f"state-{name}.png"
        result = subprocess.run([binary, *args, "--dual", "--seconds", "1.0", "--screenshot", str(base)],
                                env=env, capture_output=True, text=True, timeout=60)
        assert result.returncode == 0, result.stdout + result.stderr
        log = result.stdout + result.stderr
        assert "display main: portrait layout" in log, (name, log)
        assert "display main: landscape layout" not in log, (name, log)
        width, height, rows = read_png(Path(folder) / f"state-{name}-main.png")
        assert (width, height) == (1680, 2520), (name, width, height)
        lit = lambda y: sum(sum(rows[y][x * 3:x * 3 + 3]) > 30 for x in range(0, width, 7))
        for band in (range(0, 400, 8), range(height - 400, height, 8)):
            assert any(lit(y) > 0 for y in band), (name, "dark band: letterboxed", band)
        print(f"dual main {name}: 1680x2520 portrait, not letterboxed")
    assert not any(cache.iterdir()), "the screenshots wrote game art into the cache"


def main(binary):
    with tempfile.TemporaryDirectory(prefix="ksphmi-shots-") as folder:
        for batching in ("1", "0"):
            for skin in ("steampunk", "apollo", "classic", "ksp1", "ksp2"):
                path = Path(folder) / f"{skin}-{batching}.png"
                env = dict(os.environ, SDL_RENDER_BATCHING=batching)
                result = subprocess.run(
                    [binary, "--demo", "--skin", skin, "--size", "1920x1080", "--seconds", "1.2",
                     "--screenshot", str(path)], env=env, capture_output=True, text=True, timeout=30)
                assert result.returncode == 0, result.stdout + result.stderr
                count = navball_blue_pixels(path)
                assert count > 2000, f"{skin}, batching={batching}: incomplete screenshot ({count} NavBall sky pixels)"
                print(f"{skin}, batching={batching}: complete warmed-up software frame")
        dual_screens(binary, folder)
        dual_main_portrait(binary, folder)
        dual_main_never_letterboxed(binary, folder)


if __name__ == "__main__":
    main(str(Path(sys.argv[1]).resolve()))
