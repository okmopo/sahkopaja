"""
pov_convert.py
==============
Converts a 360-degree image or animated GIF into namespaced C++ arrays for the
ESP32 POV engine (two LED strips offset by 180 degrees).

Usage:
    python scripts/pov_convert.py image_or_gif [--columns 124] [--leds 55]
        [--crop-bottom 7] [--colors 256] [--contrast 1.5] [--saturation 1.4]
        [--out out_dir]
"""

import argparse
import os
import re
from pathlib import Path
import numpy as np
from PIL import Image, ImageEnhance, ImageSequence
from sklearn.cluster import MiniBatchKMeans


def sanitize_stem(path: str) -> str:
    # Muuntaa tiedostonimen kelvolliseksi C++-nimiavaruuden nimeksi
    stem = Path(path).stem
    stem = re.sub(r"[^A-Za-z0-9_]+", "_", stem).strip("_")
    if not stem:
        stem = "pov_image"
    if stem[0].isdigit():
        stem = f"img_{stem}"
    return stem


def load_frames(
    path: str,
    num_columns: int,
    num_leds: int,
    crop_bottom: int,
    contrast: float,
    saturation: float,
) -> tuple[list[np.ndarray], list[int]]:
    """
    Lataa kuvan tai GIFin kehykset, skaalaa kokoon (num_columns, num_leds + crop_bottom)
    ja rajaa alareunasta crop_bottom riviä pois.
    """
    if crop_bottom < 0:
        raise ValueError("crop_bottom must be >= 0")

    src = Image.open(path)
    frames_rgb: list[np.ndarray] = []
    durations_us: list[int] = []
    resize_height = num_leds + crop_bottom

    for frame in ImageSequence.Iterator(src):
        rgba = frame.convert("RGBA")
        bg = Image.new("RGBA", rgba.size, (0, 0, 0, 255))
        rgb = Image.alpha_composite(bg, rgba).convert("RGB")
        rgb = rgb.resize((num_columns, resize_height), Image.Resampling.LANCZOS)
        if crop_bottom > 0:
            rgb = rgb.crop((0, 0, num_columns, num_leds))
        if contrast != 1.0:
            rgb = ImageEnhance.Contrast(rgb).enhance(contrast)
        if saturation != 1.0:
            rgb = ImageEnhance.Color(rgb).enhance(saturation)

        frames_rgb.append(np.asarray(rgb, dtype=np.uint8))
        duration_ms = int(frame.info.get("duration", 100) or 100)
        durations_us.append(max(1, duration_ms) * 1000)

    if len(frames_rgb) == 1:
        durations_us[0] = 0

    return frames_rgb, durations_us


def build_palette(frames_rgb: list[np.ndarray], num_colors: int) -> np.ndarray:
    # Tiivistää kuvan värit enintään num_colors-kokoiseen palettiin
    pixels = np.vstack([img.reshape(-1, 3) for img in frames_rgb]).astype(np.float32)
    if len(pixels) > 100_000:
        step = len(pixels) // 100_000
        pixels = pixels[::step]

    unique_count = np.unique(pixels, axis=0).shape[0]
    k = min(num_colors, max(1, unique_count))

    km = MiniBatchKMeans(n_clusters=k, random_state=42, n_init=3, max_iter=100)
    km.fit(pixels)
    pal = np.clip(np.rint(km.cluster_centers_), 0, 255).astype(np.uint8)

    if k < num_colors:
        pad = np.zeros((num_colors - k, 3), dtype=np.uint8)
        pal = np.vstack([pal, pad])
    return pal


def quantize_image(img: np.ndarray, palette: np.ndarray) -> np.ndarray:
    # Korvaa jokaisen pikselin lähimmän palettivärin indeksillä
    pixels = img.reshape(-1, 3).astype(np.float32)
    pal_f = palette.astype(np.float32)
    out = np.empty(len(pixels), dtype=np.uint8)

    chunk = 4096
    for start in range(0, len(pixels), chunk):
        end = min(start + chunk, len(pixels))
        diff = pixels[start:end, None, :] - pal_f[None, :, :]
        out[start:end] = np.argmin(np.sum(diff * diff, axis=2), axis=1).astype(np.uint8)

    return out.reshape(img.shape[:2])


def sample_dual_strip_360(
    idx_img: np.ndarray,
    num_columns: int,
    num_leds: int,
    flip_strip_b_radial: bool = False,
) -> np.ndarray:
    """
    Järjestää pikselit kahdelle 180 asteen vastakkaiselle LED-nauhalle.
    Indeksi 0 = alareuna (napa), indeksi num_leds - 1 = yläreuna (kärki).
    """
    out = np.zeros((num_columns, 2, num_leds), dtype=np.uint8)
    half_shift = num_columns // 2

    for c in range(num_columns):
        x_a = (num_columns - 1 - c) % num_columns
        x_b = (x_a + half_shift) % num_columns

        out[c, 0, :] = idx_img[::-1, x_a]

        col_b = idx_img[::-1, x_b]
        if flip_strip_b_radial:
            col_b = col_b[::-1]
        out[c, 1, :] = col_b

    return out


def write_files(
    out_dir: str,
    stem: str,
    palette: np.ndarray,
    all_frames: np.ndarray,
    durations_us: list[int],
    num_columns: int,
    num_leds: int,
) -> None:
    # Kirjoittaa generoidut C++-otsikko- ja lähdetiedostot
    os.makedirs(out_dir, exist_ok=True)
    ns = f"pov_{stem}"
    guard = f"POV_{stem.upper()}_DATA_HPP"
    h_path = os.path.join(out_dir, f"{stem}_pov.hpp")
    c_path = os.path.join(out_dir, f"{stem}_pov.cpp")
    num_frames = len(all_frames)

    with open(h_path, "w", encoding="utf-8") as f:
        f.write(f"#ifndef {guard}\n")
        f.write(f"#define {guard}\n\n")
        f.write('#include "pov_engine.hpp"\n\n')
        f.write(f"namespace {ns} {{\n\n")
        f.write("extern const Frames kFrames;\n\n")
        f.write(f"}} // namespace {ns}\n\n")
        f.write(f"#endif // {guard}\n")

    with open(c_path, "w", encoding="utf-8") as f:
        f.write(f'#include "{stem}_pov.hpp"\n\n')
        f.write("#include <stdint.h>\n\n")
        f.write(f"namespace {ns} {{\n")
        f.write("namespace {\n\n")
        f.write(f"constexpr int kNumFrames  = {num_frames};\n")
        f.write(f"constexpr int kNumColumns = {num_columns};\n")
        f.write("constexpr int kNumStrips  = 2;\n")
        f.write(f"constexpr int kNumLeds    = {num_leds};\n")
        f.write(f"constexpr int kPaletteLen = {len(palette)};\n\n")

        f.write("const uint8_t kPalette[kPaletteLen][3] = {\n")
        for r, g, b in palette:
            f.write(f"    {{{int(r):3d}, {int(g):3d}, {int(b):3d}}},\n")
        f.write("};\n\n")

        f.write("const uint8_t kData[kNumFrames][kNumColumns][kNumStrips][kNumLeds] = {\n")
        for fi in range(num_frames):
            f.write(f"    // Frame {fi}\n    {{\n")
            for c in range(num_columns):
                f.write("        {\n")
                for s in range(2):
                    vals = ", ".join(f"{int(v)}" for v in all_frames[fi, c, s])
                    f.write(f"            {{{vals}}},\n")
                f.write("        },\n")
            f.write("    },\n")
        f.write("};\n\n")

        f.write("const Frame kFrameList[kNumFrames] = {\n")
        for fi in range(num_frames):
            f.write(f"    {{&kPalette[0][0], &kData[{fi}][0][0][0], {durations_us[fi]}u}},\n")
        f.write("};\n\n")
        f.write("} // namespace\n\n")
        f.write("const Frames kFrames = {\n")
        f.write("    kFrameList,\n")
        f.write("    kNumFrames,\n")
        f.write("    kNumColumns,\n")
        f.write("};\n\n")
        f.write(f"}} // namespace {ns}\n")


def write_preview(out_dir: str, stem: str, palette: np.ndarray, first_frame: np.ndarray) -> Path:
    # Tallentaa 8x suurennetun 2D-esikatselukuvan oikein päin käännettynä
    preview_path = Path(out_dir) / f"{stem}_pov_preview.png"
    strip_frames = first_frame[:, 0, :]
    preview_pixels = palette[strip_frames[::-1, ::-1]].transpose(1, 0, 2)
    preview = Image.fromarray(preview_pixels)
    preview = preview.resize(
        (preview.width * 8, preview.height * 8),
        Image.Resampling.NEAREST,
    )
    preview_path.parent.mkdir(parents=True, exist_ok=True)
    preview.save(preview_path)
    return preview_path


def main() -> None:
    parser = argparse.ArgumentParser(description="Convert image or GIF to 2-strip ESP32 POV C++ arrays.")
    parser.add_argument("image", help="Input image or GIF path")
    parser.add_argument("--columns", type=int, default=124, help="Angular columns per revolution (default: 124)")
    parser.add_argument("--leds", type=int, default=55, help="LEDs per strip (default: 55)")
    parser.add_argument(
        "--crop-bottom",
        type=int,
        default=7,
        help="Rows to crop from the bottom after resizing to (columns, leds + crop_bottom) (default: 7)",
    )
    parser.add_argument("--colors", type=int, default=256, help="Palette size (default: 256)")
    parser.add_argument("--contrast", type=float, default=1.5, help="Contrast multiplier (default: 1.5)")
    parser.add_argument("--saturation", type=float, default=1.4, help="Color saturation multiplier (default: 1.4)")
    parser.add_argument("--flip-b", action="store_true", help="Reverse LED order on the 180-deg opposite strip")
    parser.add_argument("--out", help="Output directory (default: assets/<image-name>)")

    args = parser.parse_args()

    stem = sanitize_stem(args.image)
    frames_rgb, durations_us = load_frames(
        args.image, args.columns, args.leds, args.crop_bottom, args.contrast, args.saturation
    )
    palette = build_palette(frames_rgb, args.colors)
    sampled = [
        sample_dual_strip_360(quantize_image(img, palette), args.columns, args.leds, args.flip_b)
        for img in frames_rgb
    ]
    all_frames = np.stack(sampled, axis=0)

    out_dir = args.out or f"assets/{stem}"
    write_files(out_dir, stem, palette, all_frames, durations_us, args.columns, args.leds)
    preview_path = write_preview(out_dir, stem, palette, all_frames[0])

    total_bytes = palette.size + all_frames.size
    print(f"Wrote {out_dir}/{stem}_pov.hpp and {out_dir}/{stem}_pov.cpp (namespace pov_{stem})")
    print(f"Wrote 2D preview {preview_path}")
    print(f"Frames: {len(all_frames)}, Flash size: {total_bytes:,} bytes ({total_bytes / 1024:.2f} KB)")


if __name__ == "__main__":
    main()
