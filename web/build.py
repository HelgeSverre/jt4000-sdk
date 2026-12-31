# /// script
# requires-python = ">=3.11"
# dependencies = ["pillow"]
# ///
"""Collect what the web flasher serves: every example firmware, the stock images and a
manifest that describes them.

    uv run web/build.py            # build the examples, copy stock from firmware/
    uv run web/build.py --no-make  # use what is already in sdk/build

Writes web/firmware/*.bin and web/firmware/manifest.json. Nothing in web/firmware is
committed: a deploy runs this first. Stock firmware is Behringer's; it is fetched with
tools/fwfetch.py when firmware/ does not hold it yet.
"""

from __future__ import annotations

import argparse
import base64
import hashlib
import html
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from fwcrypt import cbc_decrypt
from fwpack import KEY, MARKER, SIZE, trailer

OUT = ROOT / "web" / "firmware"
PLAY_OUT = ROOT / "web" / "play"
SHOTS = ROOT / "docs" / "assets" / "shots"
SITE = "https://jt4000.vercel.app"
OLED = (
    808,
    348,
    384,
    96,
)  # the display in a tools/panel.py picture: 128 x 32, three each

# Which shelf each example sits on. An example that is not listed here is not served.
SHELVES = {
    "Synths": ["mono", "drone", "choir", "strum", "wavetable", "trance", "spore", "bioswarm", "rungler", "zapbox"],
    "Beats": ["acid", "groove", "gatehouse", "override"],
    "Toys": ["speak", "simon", "soundbox", "demo"],
    "Starters": ["tone", "hello", "panel"],
}  # fmt: skip
# One line for the examples the README lists together on its last row.
SMALL = {
    "tone": "A playable monosynth voice: one oscillator through the analog filter",
    "hello": "The starting point for a new firmware: text on the display and USB",
    "panel": "A panel explorer that shows the knobs, the key scan and the buttons",
}


def font() -> list[list[int]]:
    rows = re.findall(
        r"\{((?:\s*0x[0-9A-Fa-f]{2},?){8})\s*\}",
        (ROOT / "sdk/third_party/font8x8_basic.h").read_text(),
    )
    return [[int(v, 16) for v in re.findall(r"0x([0-9A-Fa-f]{2})", r)] for r in rows]


def pack_bits(px: list[int]) -> str:
    """128 x 32 pixels, row by row, most significant bit first, as hex."""
    out = bytearray(512)
    for i, on in enumerate(px):
        if on:
            out[i >> 3] |= 0x80 >> (i & 7)
    return out.hex()


def frame_from_shot(name: str) -> str | None:
    path = SHOTS / f"{name}.png"
    if not path.is_file():
        return None
    im = Image.open(path).convert("RGB")
    x0, y0, _, _ = OLED
    px = []
    for y in range(32):
        for x in range(128):
            _r, g, b = im.getpixel((x0 + x * 3 + 1, y0 + y * 3 + 1))
            px.append(1 if b > 140 and g > 100 else 0)
    return pack_bits(px)


def frame_from_text(lines: list[str], glyphs: list[list[int]]) -> str:
    px = [0] * (128 * 32)
    top = (32 - 10 * len(lines) + 2) // 2
    for n, text in enumerate(lines):
        left = (128 - 8 * len(text)) // 2
        for c, ch in enumerate(text[:16]):
            for gy, bits in enumerate(glyphs[ord(ch) & 127]):
                for gx in range(8):
                    if bits >> gx & 1:
                        px[(top + n * 10 + gy) * 128 + left + c * 8 + gx] = 1
    return pack_bits(px)


def readme_lines() -> dict[str, str]:
    """The one-line descriptions from the table in the top README."""
    out = {}
    for m in re.finditer(
        r"^\| `(\w+)` \| (.+?) \|$", (ROOT / "README.md").read_text(), re.MULTILINE
    ):
        out[m[1]] = m[2]
    return out


def about(name: str) -> str:
    """The first paragraph of the example's README, or of the comment that opens main.c."""
    ex = ROOT / "sdk" / "examples" / name
    if (ex / "README.md").is_file():
        body = (ex / "README.md").read_text().split("\n", 1)[1]
        para = next(
            (p for p in re.split(r"\n\s*\n", body) if p.strip() and not p.lstrip().startswith(("```", "!", "#", "|", "-"))),
            "",
        )  # fmt: skip
    else:
        m = re.match(r"/\*(.*?)\*/", (ex / "main.c").read_text(), re.DOTALL)
        text = re.sub(r"^\s*\* ?", "", m[1] if m else "", flags=re.MULTILINE)
        para = re.split(r"\n\s*\n", text.strip())[0]
    para = re.sub(r"\*\*(.+?)\*\*", r"\1", " ".join(para.split()))
    return re.sub(r"\s*\(`make[^)]*\)", "", para).replace("`", "")


def describe(enc: bytes) -> dict:
    plain = cbc_decrypt(KEY, enc)
    length, _, marker = trailer(plain)
    if len(enc) != SIZE or marker != MARKER:
        sys.exit("error: not a packaged image")
    end = max((i for i in range(length + 1) if plain[i]), default=0) + 1
    return {"bytes": len(enc), "used": end, "sha256": hashlib.sha256(enc).hexdigest()}


HOST_SRC = [
    "src/dsp.c",
    "src/lpc.c",
    "src/menu.c",
    "src/oled.c",
    "src/store.c",
    "host/host.c",
]
HOST_API = ["start", "input", "midi", "display", "leds", "audio", "eeprom"]


def wasm(name: str) -> str | None:
    """The example's own source as WebAssembly, as `make host` builds it for the computer:
    what "Play it here" runs. Needs zig (for its wasm32 C compiler and libc)."""
    if not shutil.which("zig"):
        return None
    sdk = ROOT / "sdk"
    exports = ",".join(f"--export=jt_host_{f}" for f in HOST_API) + ",--export=malloc"
    cmd = [
        "zig", "cc", "-target", "wasm32-wasi", "-mexec-model=reactor", "-O2", "-s",
        "-DJT_HOST", "-Dmain=jt_firmware_main", "-Wall", "-Wextra", "-Wno-override-init",
        "-Wno-initializer-overrides", "-Iinclude", *HOST_SRC,
        *sorted(str(p.relative_to(sdk)) for p in (sdk / "examples" / name).glob("*.c")),
        f"-Wl,{exports}", "-o", str(OUT / f"{name}.wasm"),
    ]  # fmt: skip
    subprocess.run(cmd, cwd=sdk, check=True)
    return f"{name}.wasm"


def stock_images() -> list[Path]:
    src = ROOT / "firmware"
    found = sorted(src.glob("JT-4000*_CRY*.bin"), reverse=True)
    if not any(p.name.startswith("JT-4000_") for p in found):
        subprocess.run(["uv", "run", "tools/fwfetch.py", "--all"], cwd=ROOT, check=True)
        found = sorted(src.glob("JT-4000*_CRY*.bin"), reverse=True)
    return found


def write_poster(name: str, oled_hex: str, dst: Path) -> None:
    """Write a 1000x720 poster PNG for X/OG cards into web/firmware/shots/<name>.png."""
    src = SHOTS / f"{name}.png"
    if src.is_file():
        im = Image.open(src).convert("RGB")
    else:
        im = Image.open(SHOTS / "tone.png").convert("RGB")
        # Clear the "CUSTOM FIRMWARE: TONE" line with the surrounding panel blue and paint this app's OLED.
        panel_rgb = im.getpixel((900, 225))
        for y in range(165, 225):
            for x in range(810, 1240):
                im.putpixel((x, y), panel_rgb)
        x0, y0, _, _ = OLED
        bits = bytes.fromhex(oled_hex)
        for y in range(32):
            for x in range(128):
                idx = y * 128 + x
                on = bits[idx >> 3] & (0x80 >> (idx & 7))
                rgb = (67, 181, 255) if on else (6, 11, 21)
                for dy in range(3):
                    for dx in range(3):
                        im.putpixel((x0 + x * 3 + dx, y0 + y * 3 + dy), rgb)
    im = im.resize((1000, 720), Image.Resampling.LANCZOS)
    dst.parent.mkdir(parents=True, exist_ok=True)
    im.save(dst, format="PNG", optimize=True)


def write_play_card(item: dict) -> None:
    """Write a static Twitter Player Card page at web/play/<id>/index.html.

    X's crawler reads these meta tags without running JS; human visitors are immediately
    sent to the full flasher with this firmware selected.
    """
    fid = item["id"]
    name = item["name"].upper()
    title = f"JT-4000 · {name} (Playable in Tweet)"
    desc = (
        item["line"]
        or item["about"]
        or f"Play the {name} custom firmware for the Behringer JT-4000 Micro right inside the post."
    )
    image = f"{SITE}/firmware/shots/{fid}.png"
    player = f"{SITE}/embed.html?fw={fid}"
    url = f"{SITE}/?fw={fid}"
    esc = html.escape
    page = f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{esc(title)}</title>
<meta name="description" content="{esc(desc)}">
<meta name="twitter:card" content="player">
<meta name="twitter:site" content="@HelgeSverre">
<meta name="twitter:title" content="{esc(title)}">
<meta name="twitter:description" content="{esc(desc)}">
<meta name="twitter:image" content="{esc(image)}">
<meta name="twitter:player" content="{esc(player)}">
<meta name="twitter:player:width" content="640">
<meta name="twitter:player:height" content="480">
<meta property="og:title" content="{esc(title)}">
<meta property="og:description" content="{esc(desc)}">
<meta property="og:image" content="{esc(image)}">
<meta property="og:url" content="{esc(url)}">
<script>location.replace("/#{fid}");</script>
</head>
<body style="margin:0;background:#1f2025;color:#eef1f8;font:500 15px/1.5 system-ui,sans-serif;display:grid;place-items:center;min-height:100svh;padding:24px;text-align:center">
<main>
  <h1 style="margin:0 0 8px;color:#f79a2c">JT-4000 · {esc(name)}</h1>
  <p style="margin:0 0 16px;color:#ccd3e8">{esc(desc)}</p>
  <p><a href="/#{fid}" style="color:#f79a2c">Open in JT-4000 Web Flasher &rarr;</a></p>
</main>
</body>
</html>
"""
    dst = PLAY_OUT / fid / "index.html"
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_text(page)


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--no-make", action="store_true", help="do not rebuild the examples")
    p.add_argument("--no-stock", action="store_true", help="leave the stock images out")
    p.add_argument(
        "--inline",
        type=Path,
        help="also write one manifest with the images inside it (base64), for hosts that "
        "serve no .bin files",
    )
    a = p.parse_args()

    shutil.rmtree(OUT, ignore_errors=True)
    shutil.rmtree(PLAY_OUT, ignore_errors=True)
    OUT.mkdir(parents=True)
    PLAY_OUT.mkdir(parents=True)
    glyphs, lines, items = font(), readme_lines() | SMALL, []

    for shelf, names in SHELVES.items():
        for name in names:
            if not a.no_make:
                subprocess.run(["make", "-s", "-C", "sdk", f"APP={name}"], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)  # fmt: skip
            enc = (ROOT / "sdk" / "build" / name / f"{name}.cry.bin").read_bytes()
            (OUT / f"{name}.bin").write_bytes(enc)
            shot = frame_from_shot(name)
            oled = shot or frame_from_text([name.upper()], glyphs)
            item = {
                "id": name, "name": name, "shelf": shelf, "kind": "sdk", "model": None,
                "file": f"{name}.bin", "line": lines.get(name, ""), "about": about(name),
                "oled": oled,
                "picture": "simulator" if shot else "name",
                "source": f"sdk/examples/{name}", "sim": wasm(name),
                **describe(enc),
            }  # fmt: skip
            write_poster(name, oled, OUT / "shots" / f"{name}.png")
            write_play_card(item)
            items.append(item)

    for path in [] if a.no_stock else stock_images():
        m = re.search(r"V(\d)(\d)(\d)", path.name)
        version = ".".join(m.groups()) if m else "?"
        is_m = path.name.startswith("JT-4000M")
        enc = path.read_bytes()
        (OUT / path.name).write_bytes(enc)
        synth = "JT-4000M" if is_m else "JT-4000 Micro"
        items.append({
            "id": f"stock-{'m-' if is_m else ''}{version}", "name": f"stock {'M ' if is_m else ''}{version}",
            "shelf": "Stock", "kind": "stock", "model": "m" if is_m else "micro",
            "file": path.name, "line": f"Behringer's factory firmware {version} for the {synth}",
            "about": f"The firmware the {synth} ships with, as SynthTribe downloads it from Music "
                     "Tribe's update server. Flash it to go back to the synth you bought. Your "
                     "presets are kept in a separate memory chip and are not touched.",
            "oled": frame_from_text(["JT-4000M" if is_m else "JT-4000 MICRO", f"V{version}"], glyphs),
            "picture": "name", "source": None, "sim": None, "version": version,
            **describe(enc),
        })  # fmt: skip

    # Examples keep their shelf order; the stock images go last, by name.
    items.sort(
        key=lambda i: (i["kind"] == "stock", i["name"] if i["kind"] == "stock" else "")
    )
    if a.inline:
        full = [
            i | {"data": base64.b64encode((OUT / i["file"]).read_bytes()).decode()}
            for i in items
        ]
        a.inline.write_text(json.dumps({"size": SIZE, "firmware": full}))
    (OUT / "manifest.json").write_text(
        json.dumps({"size": SIZE, "firmware": items}, indent=1)
    )
    print(f"wrote {len(items)} images and manifest.json to {OUT.relative_to(ROOT)}")


if __name__ == "__main__":
    main()
