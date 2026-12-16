#!/usr/bin/env python3
"""Compare deterministic frame captures.

Two subcommands, both driven by normalized regions so the same numbers can be
quoted regardless of a capture's pixel size:

  compare A B [--region X0 Y0 X1 Y1] [--expect-identical] [--expect-max-diff N]
              [--expect-luma-ratio LO HI] [--expect-channel-ratio LO HI]
      Print luma p10/p50/p90 and their B/A ratios, per-channel mean values and
      their B/A ratios, and the largest single-channel difference. Exit code 1
      when either image cannot be read, the sizes differ, the reference (A) is
      entirely black inside the region, any ratio is not finite, or an
      --expect-* condition does not hold. With no --expect-* flag it is a pure
      report (exit 0) unless one of the structural checks above fails.

  spread A B C [--region X0 Y0 X1 Y1]
      Print each image's in-region luma p50 and the spread between them,
      defined as (max - min) / min. This quantifies how much a scene varies
      run to run (gameplay: bots/particles), which bounds any later comparison
      threshold for that scene. Exit code 1 if the images are unreadable,
      differ in size, or the spread is not finite.

Luma uses Rec.709 weights (0.2126 R + 0.7152 G + 0.0722 B) on the raw 0-255
sRGB values, with no linearization: these are "is this the same picture?"
gates, not colorimetric measurements. --region coordinates are 0..1 fractions
of the image and default to the whole image.
"""

import argparse
import math
import sys

import numpy as np
from PIL import Image

REC709 = np.array([0.2126, 0.7152, 0.0722], dtype=np.float64)
CHANNEL_NAMES = ("R", "G", "B")


def fail(message):
    print(f"FAIL: {message}", file=sys.stderr)
    return 1


def load_rgb(path):
    with Image.open(path) as image:
        return np.asarray(image.convert("RGB"), dtype=np.uint8)


def crop(arr, region):
    """Crop arr to a normalized region; returns (cropped, pixel bounds)."""
    height, width = arr.shape[:2]
    x0, y0, x1, y1 = region
    px0, px1 = int(round(x0 * width)), int(round(x1 * width))
    py0, py1 = int(round(y0 * height)), int(round(y1 * height))
    px0, px1 = max(0, min(px0, width)), max(0, min(px1, width))
    py0, py1 = max(0, min(py0, height)), max(0, min(py1, height))
    if px1 <= px0 or py1 <= py0:
        raise ValueError("--region is empty after rounding to pixels")
    return arr[py0:py1, px0:px1], (px0, py0, px1, py1)


def luma(arr):
    return arr.astype(np.float64) @ REC709


def luma_percentiles(arr):
    return np.percentile(luma(arr), [10.0, 50.0, 90.0])


def channel_means(arr):
    return arr.reshape(-1, 3).astype(np.float64).mean(axis=0)


def finite_ratio(numerator, denominator):
    if denominator == 0.0:
        return float("inf") if numerator != 0.0 else float("nan")
    return numerator / denominator


def print_ratio(label, value_a, value_b):
    ratio = finite_ratio(value_b, value_a)
    print(f"{label}: A={value_a:.4f} B={value_b:.4f} B/A={ratio:.6f}")
    return ratio


def describe_image(path, arr):
    print(f"{path}: {arr.shape[1]}x{arr.shape[0]}")


def validate_region(region):
    if region is None:
        return (0.0, 0.0, 1.0, 1.0)
    x0, y0, x1, y1 = region
    if not (0.0 <= x0 < x1 <= 1.0 and 0.0 <= y0 < y1 <= 1.0):
        raise ValueError("--region must satisfy 0 <= X0 < X1 <= 1 and 0 <= Y0 < Y1 <= 1")
    return (x0, y0, x1, y1)


def cmd_compare(args):
    region = validate_region(args.region)
    a_full = load_rgb(args.a)
    b_full = load_rgb(args.b)

    describe_image(args.a, a_full)
    describe_image(args.b, b_full)
    if a_full.shape != b_full.shape:
        return fail("the images have different sizes; compare needs same-sized captures")

    a, bounds = crop(a_full, region)
    b, _ = crop(b_full, region)
    px0, py0, px1, py1 = bounds
    print(f"region: x {px0}..{px1}, y {py0}..{py1} ({a.shape[1]}x{a.shape[0]} px)")

    if float(np.max(luma(a))) == 0.0:
        return fail("the reference image is entirely black in the region; ratios are undefined")

    percentile_a = luma_percentiles(a)
    percentile_b = luma_percentiles(b)
    luma_ratios = []
    for percentile, value_a, value_b in zip((10, 50, 90), percentile_a, percentile_b):
        luma_ratios.append(print_ratio(f"luma p{percentile}", value_a, value_b))

    means_a = channel_means(a)
    means_b = channel_means(b)
    channel_ratios = []
    for index, name in enumerate(CHANNEL_NAMES):
        channel_ratios.append(print_ratio(f"mean {name}", means_a[index], means_b[index]))

    max_diff = int(np.max(np.abs(a.astype(np.int16) - b.astype(np.int16))))
    print(f"max single-channel diff: {max_diff}")

    if not all(math.isfinite(ratio) for ratio in luma_ratios + channel_ratios):
        return fail("a ratio is not finite (zero reference value inside the region)")

    problems = []
    if args.expect_identical:
        if max_diff == 0:
            print("PASS: images are pixel-identical in the region")
        else:
            problems.append(f"--expect-identical: max single-channel diff is {max_diff}")
    if args.expect_max_diff is not None:
        if max_diff <= args.expect_max_diff:
            print(f"PASS: max single-channel diff {max_diff} <= {args.expect_max_diff}")
        else:
            problems.append(
                f"--expect-max-diff: max single-channel diff {max_diff} > {args.expect_max_diff}")
    if args.expect_luma_ratio is not None:
        low, high = args.expect_luma_ratio
        ratio = luma_ratios[1]
        if low <= ratio <= high:
            print(f"PASS: luma p50 ratio {ratio:.6f} within [{low}, {high}]")
        else:
            problems.append(f"--expect-luma-ratio: p50 ratio {ratio:.6f} outside [{low}, {high}]")
    if args.expect_channel_ratio is not None:
        low, high = args.expect_channel_ratio
        outside = [name for name, ratio in zip(CHANNEL_NAMES, channel_ratios)
                   if not (low <= ratio <= high)]
        if not outside:
            print(f"PASS: all channel mean ratios within [{low}, {high}]")
        else:
            problems.append(
                f"--expect-channel-ratio: {', '.join(outside)} ratio(s) outside [{low}, {high}]")

    if problems:
        for problem in problems:
            print(f"FAIL: {problem}", file=sys.stderr)
        return 1
    return 0


def cmd_spread(args):
    region = validate_region(args.region)
    images = [(path, load_rgb(path)) for path in args.paths]

    for path, arr in images:
        describe_image(path, arr)
    shape = images[0][1].shape
    if any(arr.shape != shape for _, arr in images):
        return fail("the images have different sizes; spread needs same-sized captures")

    p50_values = []
    for path, arr in images:
        region_pixels, _ = crop(arr, region)
        p50 = float(np.percentile(luma(region_pixels), 50.0))
        p50_values.append(p50)
        print(f"{path}: luma p50={p50:.4f}")

    low, high = min(p50_values), max(p50_values)
    if low == 0.0:
        return fail("a luma p50 is zero; the spread is not finite")
    spread = (high - low) / low
    if not math.isfinite(spread):
        return fail("the spread is not finite")
    print(f"p50 spread: {spread:.6f} ({spread * 100.0:.3f}%)  [(max-min)/min]")
    return 0


def build_parser():
    parser = argparse.ArgumentParser(
        description="Compare deterministic frame captures (PNG).")
    subparsers = parser.add_subparsers(dest="command", required=True)

    compare = subparsers.add_parser("compare", help="compare two captures")
    compare.add_argument("a", help="reference capture (A)")
    compare.add_argument("b", help="candidate capture (B)")
    compare.add_argument("--region", nargs=4, type=float,
                         metavar=("X0", "Y0", "X1", "Y1"),
                         help="normalized region, default the whole image")
    compare.add_argument("--expect-identical", action="store_true",
                         help="require every pixel in the region to match")
    compare.add_argument("--expect-max-diff", type=float,
                         help="require max single-channel diff <= N")
    compare.add_argument("--expect-luma-ratio", nargs=2, type=float,
                         metavar=("LO", "HI"), help="require p50 luma ratio B/A in [LO, HI]")
    compare.add_argument("--expect-channel-ratio", nargs=2, type=float,
                         metavar=("LO", "HI"),
                         help="require each channel mean ratio B/A in [LO, HI]")
    compare.set_defaults(func=cmd_compare)

    spread = subparsers.add_parser("spread", help="measure run-to-run variation of a scene")
    spread.add_argument("paths", nargs=3, metavar=("A", "B", "C"),
                        help="three captures of the same scene")
    spread.add_argument("--region", nargs=4, type=float,
                        metavar=("X0", "Y0", "X1", "Y1"),
                        help="normalized region, default the whole image")
    spread.set_defaults(func=cmd_spread)

    return parser


def main():
    args = build_parser().parse_args()
    try:
        return args.func(args)
    except (OSError, ValueError) as error:
        return fail(str(error))


if __name__ == "__main__":
    sys.exit(main())
