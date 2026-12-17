#!/usr/bin/env python3
"""Generate benchmark_graph.png from benchmark_data.csv produced by -BoidsBenchmark."""

import csv
import math
import os
import sys
from collections import defaultdict
from datetime import datetime

from PIL import Image, ImageDraw, ImageFont

MODE_NAMES = [
    "Sequential",
    "Parallel",
    "ParallelFlat",
    "SpatialParition",
    "FlatGrid",
    "FlatGridParallel",
    "GPUCompute",
]
COLORS = {
    "Sequential": (200, 50, 50),
    "Parallel": (220, 130, 30),
    "ParallelFlat": (180, 160, 30),
    "SpatialParition": (40, 160, 70),
    "FlatGrid": (30, 140, 180),
    "FlatGridParallel": (80, 90, 200),
    "GPUCompute": (170, 50, 180),
}
COUNTS = [500, 1000, 2000, 5000, 10000, 15000, 20000, 30000, 40000, 50000, 70000, 100000]


def load_rows(path):
    rows = []
    with open(path, newline="") as f:
        for raw in csv.DictReader(f):
            row = {
                "ModeIndex": int(raw["ModeIndex"]),
                "Mode": raw["Mode"],
                "Boids": int(raw["Boids"]),
                "CPUBoidsMs": float(raw["CPUBoidsMs"]),
                "GPUBoidMs": float(raw["GPUBoidMs"]),
                "GPUTotalMs": float(raw["GPUTotalMs"]),
                "FrameMs": float(raw["FrameMs"]),
                "FPS": float(raw["FPS"]),
                "Frames": int(raw["Frames"]),
            }
            rows.append(row)
    return rows


def fmt_ms(v):
    if v == 0:
        return "0"
    if abs(v) < 0.01:
        return f"{v:.5f}"
    if abs(v) < 1:
        return f"{v:.4f}"
    return f"{v:.3f}"


def fmt_fps(v):
    return f"{v:.1f}"


def nice_log_ticks(vmin, vmax):
    lo = math.floor(math.log10(vmin))
    hi = math.ceil(math.log10(vmax))
    if lo == hi:
        hi += 1
    if hi - lo <= 2:
        ticks = []
        for e in range(lo, hi + 1):
            for m in (1, 2, 5):
                v = m * (10.0 ** e)
                if 10.0 ** lo <= v <= 10.0 ** hi:
                    ticks.append(v)
        ticks = sorted(set(ticks))
    else:
        ticks = [10.0 ** e for e in range(lo, hi + 1)]
    return lo, hi, ticks


def nice_linear_ticks(vmin, vmax, target=8):
    span = vmax - vmin
    if span <= 0:
        return [vmin]
    raw = span / max(1, target)
    mag = 10.0 ** math.floor(math.log10(raw))
    norm = raw / mag
    if norm <= 1:
        step = mag
    elif norm <= 2:
        step = 2 * mag
    elif norm <= 5:
        step = 5 * mag
    else:
        step = 10 * mag
    first = math.ceil((vmin - 1e-9) / step) * step
    ticks = []
    v = first
    while v <= vmax + step * 1e-6:
        ticks.append(0.0 if abs(v) < 1e-12 else v)
        v += step
    return ticks


def fmt_tick(v):
    if abs(v) < 1e-12:
        return "0"
    if v >= 1000:
        if v % 1000 == 0:
            return f"{int(v // 1000)}k"
        return f"{v:.0f}"
    if v >= 1:
        return f"{v:.0f}"
    if v >= 0.001:
        return f"{v:g}"
    return f"{v:.0e}"


def draw_panel(draw, box, title, xvals, yvals_by_mode, log_x=False, log_y=False, font=None, bold=None, height_legend=False, x_min=None, y_max=None, log_y_bounds=None):
    left, top, right, bottom = box
    plot_left = left + 75
    plot_right = right - 20
    plot_top = top + 42
    plot_bottom = bottom - 38
    pw = plot_right - plot_left
    ph = plot_bottom - plot_top
    draw.rectangle([plot_left, plot_top, plot_right, plot_bottom], outline=(40, 40, 40), width=2)
    draw.text((left + 12, top + 8), title, fill=(20, 20, 20), font=bold)

    all_x = sorted({v for vals in xvals.values() for v in vals})
    if not all_x:
        return
    xmin, xmax = min(all_x), max(all_x)
    if log_x:
        lxmin, lxmax = math.log10(xmin), math.log10(xmax)
        xticks = all_x

        def map_x(v):
            return plot_left + (math.log10(v) - lxmin) / (lxmax - lxmin) * pw
    else:
        xmin_plot = 0.0 if x_min is None else float(x_min)
        xmax_plot = xmax * 1.05
        xticks = nice_linear_ticks(xmin_plot, xmax_plot)

        def map_x(v):
            return plot_left + (v - xmin_plot) / (xmax_plot - xmin_plot) * pw

    all_y = [y for series in yvals_by_mode.values() for y in series if y > 0]
    if not all_y:
        return
    ymin, ymax = min(all_y), max(all_y)
    if log_y:
        if log_y_bounds is not None:
            ymin_plot, ymax_plot = log_y_bounds
            ly_lo = math.log10(ymin_plot)
            ly_hi = math.log10(ymax_plot)
            _, _, all_ticks = nice_log_ticks(ymin_plot, ymax_plot)
            yticks = [t for t in all_ticks if ymin_plot <= t <= ymax_plot]
        else:
            ly_lo, ly_hi, yticks = nice_log_ticks(ymin, ymax)
            ymin_plot = 10.0 ** ly_lo
            ymax_plot = 10.0 ** ly_hi

        def map_y(v):
            return plot_bottom - (math.log10(max(v, ymin_plot)) - ly_lo) / (ly_hi - ly_lo) * ph
    else:
        ymin_plot = 0.0
        ymax_plot = float(y_max) if y_max is not None else ymax * 1.05
        span = ymax_plot - ymin_plot or 1.0
        yticks = nice_linear_ticks(ymin_plot, ymax_plot)

        def map_y(v):
            return plot_bottom - (v - ymin_plot) / (ymax_plot - ymin_plot) * ph

    # Grid lines and y ticks
    for yt in yticks:
        y = map_y(yt)
        if plot_top <= y <= plot_bottom:
            draw.line([plot_left, y, plot_right, y], fill=(220, 220, 220), width=1)
            label = fmt_tick(yt)
            tw = draw.textlength(label, font=font)
            draw.text((plot_left - 10 - tw, y - 8), label, fill=(50, 50, 50), font=font)
    # X ticks
    for xv in xticks:
        x = map_x(xv)
        draw.line([x, plot_bottom, x, plot_bottom + 5], fill=(40, 40, 40), width=1)
        draw.line([x, plot_top, x, plot_bottom], fill=(235, 235, 235), width=1)
        label = fmt_tick(xv)
        tw = draw.textlength(label, font=font)
        draw.text((x - tw / 2, plot_bottom + 8), label, fill=(50, 50, 50), font=font)
    draw.text((plot_left + pw / 2 - 30, plot_bottom + 24), "Boids", fill=(30, 30, 30), font=font)
    draw.text((left + 8, plot_top - 22), "ms" if "FPS" not in title else "FPS", fill=(30, 30, 30), font=font)

    # Lines
    for mode, series in yvals_by_mode.items():
        if not series:
            continue
        points = []
        for xv, yv in zip(xvals[mode], series):
            if yv <= 0:
                continue
            points.append((map_x(xv), map_y(yv)))
        if len(points) >= 2:
            draw.line(points, fill=COLORS.get(mode, (0, 0, 0)), width=3)
        for px, py in points:
            r = 3
            draw.ellipse([px - r, py - r, px + r, py + r], fill=COLORS.get(mode, (0, 0, 0)))
    return


def make_graph(rows, output_png_path):
    width, height = 1600, 1540
    img = Image.new("RGB", (width, height), (255, 255, 255))
    draw = ImageDraw.Draw(img)
    font_path = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    bold_path = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
    try:
        font = ImageFont.truetype(font_path, 16)
        small = ImageFont.truetype(font_path, 13)
        bold = ImageFont.truetype(bold_path, 20)
    except Exception:
        font = small = bold = ImageFont.load_default()

    # Gather series
    data = defaultdict(list)
    for r in sorted(rows, key=lambda r: (r["ModeIndex"], r["Boids"])):
        data[r["Mode"]].append(r)

    def series_for(field, modes=None, min_boids=None):
        xvals = {}
        yvals = {}
        for mode in (modes if modes is not None else MODE_NAMES):
            rs = data.get(mode, [])
            if min_boids is not None:
                rs = [r for r in rs if r["Boids"] >= min_boids]
            if not rs:
                continue
            xvals[mode] = [r["Boids"] for r in rs]
            yvals[mode] = [r[field] for r in rs]
        return xvals, yvals

    margin = 40
    gap = 40
    box_w = (width - 2 * margin - gap) / 2
    box_h = 400
    row1_top = margin
    row2_top = row1_top + box_h + gap
    row3_top = row2_top + box_h + gap
    boxes = [
        dict(box=(margin, row1_top, margin + box_w, row1_top + box_h), title="CPUBoids (ms, linear)", field="CPUBoidsMs", modes=None),
        dict(box=(margin + box_w + gap, row1_top, margin + box_w * 2 + gap, row1_top + box_h), title="GPUTotal (ms, linear)", field="GPUTotalMs", modes=None),
        dict(box=(margin, row2_top, margin + box_w, row2_top + box_h), title="GPUBoid (ms, linear, GPU only)", field="GPUBoidMs", modes=["GPUCompute"]),
        dict(box=(margin + box_w + gap, row2_top, margin + box_w * 2 + gap, row2_top + box_h), title="FPS (log)", field="FPS", modes=None, log_y=True, log_y_bounds=(5.0, 100.0)),
        dict(box=(margin, row3_top, width - margin, row3_top + box_h), title="FPS 50k-100k (log, zoom)", field="FPS", modes=None, min_boids=50000, x_min=45000.0, log_y=True, log_y_bounds=(5.0, 20.0)),
    ]
    for panel in boxes:
        xvals, yvals = series_for(panel["field"], panel.get("modes"), panel.get("min_boids"))
        draw_panel(
            draw,
            panel["box"],
            panel["title"],
            xvals,
            yvals,
            log_x=False,
            log_y=panel.get("log_y", False),
            font=small,
            bold=font,
            x_min=panel.get("x_min"),
            y_max=panel.get("y_max"),
            log_y_bounds=panel.get("log_y_bounds"),
        )
    # Shared legend at bottom
    legend_y = height - 100
    draw.text((margin, legend_y - 25), "Modes", fill=(20, 20, 20), font=font)
    x = margin
    col_w = (width - 2 * margin) / 4
    for i, mode in enumerate(MODE_NAMES):
        col = i % 4
        row = i // 4
        lx = margin + col * col_w
        ly = legend_y + row * 28
        color = COLORS[mode]
        draw.line([lx, ly + 9, lx + 35, ly + 9], fill=color, width=4)
        draw.ellipse([lx + 14, ly + 6, lx + 20, ly + 12], fill=color)
        draw.text((lx + 45, ly), mode, fill=(30, 30, 30), font=font)
    img.save(output_png_path)
    print(f"Wrote {output_png_path}")


def main():
    benchmark_data_path = sys.argv[1] if len(sys.argv) > 1 else "benchmark_data.csv"
    output_dir = sys.argv[2] if len(sys.argv) > 2 else os.getcwd()
    rows = load_rows(benchmark_data_path)
    benchmark_graph_path = os.path.join(output_dir, "benchmark_graph.png")
    make_graph(rows, benchmark_graph_path)


if __name__ == "__main__":
    main()
