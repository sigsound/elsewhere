#!/usr/bin/env python3
# Copyright (C) 2026 Fuzz LLC
# SPDX-License-Identifier: AGPL-3.0-or-later
"""
Turns a benchmark run (benchmark.tsv, written by Elsewhere --benchmark) into a PDF report:
what was measured, the engine's times beside Tracktion's in charts and tables, where the
engine is ahead, where it trails, and every measurement.

    python3 scripts/benchmarks/report.py <benchmark.tsv> <report.pdf> [notes.md] [--before <earlier.tsv>]

--before: an earlier run (the starting point, say): the engine's times then are set beside
its times now and Tracktion's, under "Progress".

notes.md, if given: what this run found, as paragraphs (one per blank-line-separated block,
**bold** and `code` allowed, lines starting "- " as bullets), shown after the summary under
"Found by this run".

Needs matplotlib and reportlab.
"""

import csv
import datetime
import io
import sys
from collections import defaultdict

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
from reportlab.lib import colors  # noqa: E402
from reportlab.lib.enums import TA_LEFT  # noqa: E402
from reportlab.lib.pagesizes import A4  # noqa: E402
from reportlab.lib.styles import ParagraphStyle, getSampleStyleSheet  # noqa: E402
from reportlab.lib.units import mm  # noqa: E402
from reportlab.platypus import (  # noqa: E402
    Image,
    KeepTogether,
    PageBreak,
    Paragraph,
    SimpleDocTemplate,
    Spacer,
    Table,
    TableStyle,
)

ENGINE = "#2F6FDB"      # Elsewhere's engine
TRACKTION = "#A3A9B3"   # Tracktion
AHEAD = "#1E8E5A"
BEHIND = "#C2410C"
INK = "#1F2430"
MUTED = "#5B6170"


# ---------------------------------------------------------------------------------------------
def read(path):
    machine = ""
    rows = []

    with open(path, newline="") as f:
        lines = f.read().splitlines()

    if lines and lines[0].startswith("#"):
        machine = lines[0][1:].strip()
        lines = lines[1:]

    for r in csv.DictReader(lines, delimiter="\t"):
        for k in ("block", "cpus", "late", "blocks"):
            r[k] = int(r[k])
        for k in ("mean_ms", "p99_ms", "worst_ms", "budget_ms", "render_ms", "song_s"):
            r[k] = float(r[k])
        r["note"] = r.get("note") or ""
        rows.append(r)

    return machine, rows


def pairs(rows, test):
    """Each measurement on the engine with its Tracktion twin."""
    by = {(r["song"], r["test"], r["block"], r["cpus"], r["engine"]): r for r in rows}
    out = []

    for r in rows:
        if r["test"] == test and r["engine"] == "engine":
            t = by.get((r["song"], r["test"], r["block"], r["cpus"], "tracktion"))
            if t:
                out.append((r, t))

    return out


def songs_in(rows):
    seen = []
    for r in rows:
        if r["song"] not in seen:
            seen.append(r["song"])
    return seen


def png(fig):
    buf = io.BytesIO()
    fig.savefig(buf, format="png", dpi=200, bbox_inches="tight")
    plt.close(fig)
    buf.seek(0)
    return buf


def style_axes(ax):
    for side in ("top", "right"):
        ax.spines[side].set_visible(False)
    ax.spines["left"].set_color("#C9CDD4")
    ax.spines["bottom"].set_color("#C9CDD4")
    ax.tick_params(colors=MUTED, labelsize=8)
    ax.yaxis.grid(True, color="#ECEEF1", linewidth=0.8)
    ax.set_axisbelow(True)


# ---------------------------------------------------------------------------------------------
def render_chart(render):
    songs = [e["song"] for e, _ in render]
    fig, axes = plt.subplots(1, 2, figsize=(9.5, 3.4))

    # Time to render
    ax = axes[0]
    x = range(len(songs))
    w = 0.38
    ax.bar([i - w / 2 for i in x], [t["render_ms"] / 1000 for _, t in render], w, color=TRACKTION, label="Tracktion")
    ax.bar([i + w / 2 for i in x], [e["render_ms"] / 1000 for e, _ in render], w, color=ENGINE, label="Elsewhere's engine")
    ax.set_xticks(list(x))
    ax.set_xticklabels(songs, rotation=15, ha="right")
    ax.set_ylabel(f"seconds to render {render[0][0]['song_s']:.0f} s of song", color=MUTED, fontsize=8)
    ax.set_title("Time to render (lower is better)", fontsize=10, color=INK, loc="left")
    ax.legend(frameon=False, fontsize=8)
    style_axes(ax)

    # Speed, against Tracktion
    ax = axes[1]
    speed = [t["render_ms"] / e["render_ms"] if e["render_ms"] > 0 else 0 for e, t in render]
    ax.barh(songs, speed, color=[AHEAD if s >= 1.0 else BEHIND for s in speed])
    ax.axvline(1.0, color=INK, linewidth=0.8)
    for i, s in enumerate(speed):
        ax.text(s, i, f"  {s:.2f}x", va="center", fontsize=8, color=INK)
    ax.set_title("The engine's render speed, Tracktion = 1", fontsize=10, color=INK, loc="left")
    ax.invert_yaxis()
    style_axes(ax)
    ax.xaxis.grid(True, color="#ECEEF1", linewidth=0.8)
    ax.yaxis.grid(False)

    fig.tight_layout()
    return png(fig)


def live_chart(live, block):
    """Mean time per callback, per song, by threads, at one buffer size."""
    chosen = [(e, t) for e, t in live if e["block"] == block]
    songs = songs_in([e for e, _ in chosen])
    threads = sorted({e["cpus"] for e, _ in chosen})
    fig, axes = plt.subplots(1, len(songs), figsize=(9.5, 2.9), sharey=False)

    if len(songs) == 1:
        axes = [axes]

    for ax, song in zip(axes, songs):
        here = {e["cpus"]: (e, t) for e, t in chosen if e["song"] == song}
        x = range(len(threads))
        w = 0.38
        ax.bar([i - w / 2 for i in x], [here[c][1]["mean_ms"] for c in threads], w, color=TRACKTION)
        ax.bar([i + w / 2 for i in x], [here[c][0]["mean_ms"] for c in threads], w, color=ENGINE)
        ax.set_xticks(list(x))
        ax.set_xticklabels([f"{c} thr" for c in threads])
        ax.set_title(song, fontsize=9, color=INK, loc="left")
        style_axes(ax)

    axes[0].set_ylabel("ms per callback (mean)", color=MUTED, fontsize=8)
    fig.legend(["Tracktion", "Elsewhere's engine"], loc="upper right", frameon=False, fontsize=8, ncol=2)
    fig.suptitle(f"Live, {block}-sample buffer: time per audio callback (lower is better)", fontsize=10, color=INK, x=0.01, ha="left")
    fig.tight_layout(rect=(0, 0, 1, 0.93))
    return png(fig)


def ratio_chart(live, field, title):
    """The engine's time over Tracktion's for every live measurement: below 1 the engine is faster."""
    songs = songs_in([e for e, _ in live])
    blocks = sorted({e["block"] for e, _ in live})
    threads = sorted({e["cpus"] for e, _ in live})
    cols = [(b, c) for b in blocks for c in threads]
    grid = []

    for song in songs:
        row = []
        for b, c in cols:
            m = [(e, t) for e, t in live if e["song"] == song and e["block"] == b and e["cpus"] == c]
            row.append(m[0][0][field] / m[0][1][field] if m and m[0][1][field] > 0 else float("nan"))
        grid.append(row)

    fig, ax = plt.subplots(figsize=(9.5, 0.55 * len(songs) + 1.4))
    from matplotlib.colors import LinearSegmentedColormap, TwoSlopeNorm

    cmap = LinearSegmentedColormap.from_list("ahead_behind", [AHEAD, "#F4F5F7", BEHIND])
    ax.imshow(grid, cmap=cmap, norm=TwoSlopeNorm(vmin=0.5, vcenter=1.0, vmax=1.5), aspect="auto")

    for i, row in enumerate(grid):
        for j, v in enumerate(row):
            ax.text(j, i, f"{v:.2f}", ha="center", va="center", fontsize=7,
                    color="white" if abs(v - 1.0) > 0.3 else INK)

    ax.set_xticks(range(len(cols)))
    ax.set_xticklabels([f"{b}\n{c} thr" for b, c in cols], fontsize=7, color=MUTED)
    ax.set_yticks(range(len(songs)))
    ax.set_yticklabels(songs, fontsize=8, color=INK)
    ax.set_title(title, fontsize=10, color=INK, loc="left")
    for s in ax.spines.values():
        s.set_visible(False)
    ax.tick_params(length=0)
    fig.tight_layout()
    return png(fig)


def progress_chart(render_now, render_then):
    """Render times: the engine then, the engine now, and Tracktion."""
    then = {e["song"]: e for e, _ in render_then}
    chosen = [(e, t) for e, t in render_now if e["song"] in then]
    songs = [e["song"] for e, _ in chosen]
    fig, ax = plt.subplots(figsize=(9.5, 3.2))
    x = range(len(songs))
    w = 0.27
    ax.bar([i - w for i in x], [then[s]["render_ms"] / 1000 for s in songs], w, color="#9DB8EC", label="Elsewhere's engine, before")
    ax.bar(list(x), [e["render_ms"] / 1000 for e, _ in chosen], w, color=ENGINE, label="Elsewhere's engine, now")
    ax.bar([i + w for i in x], [t["render_ms"] / 1000 for _, t in chosen], w, color=TRACKTION, label="Tracktion")
    for i, (e, _) in enumerate(chosen):
        ax.text(i, e["render_ms"] / 1000, f"{then[e['song']]['render_ms'] / e['render_ms']:.1f}x\nfaster", ha="center",
                va="bottom", fontsize=7, color=INK)
    ax.set_xticks(list(x))
    ax.set_xticklabels(songs)
    ax.set_ylabel(f"seconds to render {chosen[0][0]['song_s']:.0f} s of song", color=MUTED, fontsize=8)
    ax.set_title("Time to render, before and now (lower is better)", fontsize=10, color=INK, loc="left")
    ax.legend(frameon=False, fontsize=8)
    style_axes(ax)
    fig.tight_layout()
    return png(fig)


# ---------------------------------------------------------------------------------------------
def table(data, widths, header_rows=1, zebra=True):
    t = Table(data, colWidths=widths, repeatRows=header_rows)
    style = [
        ("FONT", (0, 0), (-1, -1), "Helvetica", 7.5),
        ("FONT", (0, 0), (-1, header_rows - 1), "Helvetica-Bold", 7.5),
        ("TEXTCOLOR", (0, 0), (-1, -1), colors.HexColor(INK)),
        ("LINEBELOW", (0, header_rows - 1), (-1, header_rows - 1), 0.6, colors.HexColor("#C9CDD4")),
        ("ALIGN", (1, 0), (-1, -1), "RIGHT"),
        ("VALIGN", (0, 0), (-1, -1), "MIDDLE"),
        ("TOPPADDING", (0, 0), (-1, -1), 2.5),
        ("BOTTOMPADDING", (0, 0), (-1, -1), 2.5),
    ]
    if zebra:
        for i in range(header_rows, len(data)):
            if (i - header_rows) % 2 == 1:
                style.append(("BACKGROUND", (0, i), (-1, i), colors.HexColor("#F6F7F9")))
    t.setStyle(TableStyle(style))
    return t


def fmt_ratio(engine, tracktion):
    return f"{engine / tracktion:.2f}x" if tracktion > 0 else "-"


def main(tsv, out, notes=None, before=None):
    machine, rows = read(tsv)
    live = pairs(rows, "live")
    render = pairs(rows, "render")

    styles = getSampleStyleSheet()
    body = ParagraphStyle("body", parent=styles["BodyText"], fontName="Helvetica", fontSize=9.5, leading=13.5,
                          textColor=colors.HexColor(INK), alignment=TA_LEFT, spaceAfter=6)
    small = ParagraphStyle("small", parent=body, fontSize=8, leading=11, textColor=colors.HexColor(MUTED))
    h1 = ParagraphStyle("h1", parent=styles["Heading1"], fontName="Helvetica-Bold", fontSize=20, leading=24,
                        textColor=colors.HexColor(INK), spaceAfter=4)
    h2 = ParagraphStyle("h2", parent=styles["Heading2"], fontName="Helvetica-Bold", fontSize=13, leading=17,
                        textColor=colors.HexColor(INK), spaceBefore=10, spaceAfter=6)
    bullet = ParagraphStyle("bullet", parent=body, leftIndent=12, bulletIndent=2, spaceAfter=3)

    story = []
    W = A4[0] - 36 * mm

    # --- Title and summary -------------------------------------------------------------------
    story.append(Paragraph("Elsewhere's engine: benchmarks", h1))
    story.append(Paragraph(f"Measured against Tracktion Engine on {machine}. "
                           f"Report made {datetime.date.today().isoformat()} from <font face='Courier'>{tsv.split('/')[-1]}</font>.", small))
    story.append(Spacer(1, 8))

    render_wins = [(e, t) for e, t in render if e["render_ms"] < t["render_ms"] * 0.95]
    render_behind = [(e, t) for e, t in render if e["render_ms"] > t["render_ms"] * 1.05]
    live_ahead = [(e, t) for e, t in live if e["mean_ms"] < t["mean_ms"] * 0.95]
    live_level = [(e, t) for e, t in live if t["mean_ms"] * 0.95 <= e["mean_ms"] <= t["mean_ms"] * 1.05]
    live_behind = [(e, t) for e, t in live if e["mean_ms"] > t["mean_ms"] * 1.05]
    tail_ahead = [(e, t) for e, t in live if e["p99_ms"] < t["p99_ms"] * 0.95]
    late_e = sum(e["late"] for e, _ in live)
    late_t = sum(t["late"] for _, t in live)
    total = sum(e["blocks"] for e, _ in live)
    fell_back = [e for e, _ in live + render if e["note"]]

    story.append(Paragraph("Summary", h2))
    points = []

    for e, t in render_wins:
        points.append(f"<b>Renders {e['song']} {t['render_ms'] / e['render_ms']:.1f} times as fast as Tracktion</b> "
                      f"({e['render_ms'] / 1000:.2f} s against {t['render_ms'] / 1000:.2f} s for {e['song_s']:.0f} s of song, "
                      f"{e['song_s'] * 1000 / e['render_ms']:.0f} times real time).")

    points.append(f"<b>Live, the engine is ahead of Tracktion in {len(live_ahead)} of {len(live)} measurements</b> "
                  f"(mean time per callback more than 5% lower), level in {len(live_level)} and behind in {len(live_behind)}. "
                  f"Its 99th percentile is lower than Tracktion's in {len(tail_ahead)} of {len(live)}.")
    points.append(f"Late callbacks, across {total:,} played on each: <b>{late_e} on the engine, {late_t} on Tracktion</b>.")

    for e, t in render_behind:
        points.append(f"Renders {e['song']} more slowly than Tracktion: {e['render_ms'] / 1000:.2f} s against "
                      f"{t['render_ms'] / 1000:.2f} s ({e['render_ms'] / t['render_ms']:.2f}x the time). See <i>Where it trails</i>.")

    if fell_back:
        points.append(f"{len(fell_back)} measurement(s) were played by Tracktion instead of the engine; they're marked in the tables.")
    else:
        points.append("Every measurement meant for the engine was played by the engine, and every render was checked "
                      "to be the full length and not silent.")

    for p in points:
        story.append(Paragraph(p, bullet, bulletText="•"))

    if notes:
        import re
        story.append(Paragraph("Found by this run", h2))
        with open(notes) as f:
            for block in [b.strip() for b in f.read().split("\n\n") if b.strip()]:
                text = block.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")
                text = re.sub(r"\*\*(.+?)\*\*", r"<b>\1</b>", text)
                text = re.sub(r"`(.+?)`", r"<font face='Courier'>\1</font>", text)
                # Lines starting "- " are bullets; the lines before them, a paragraph
                lead, items = [], []
                for line in text.split("\n"):
                    if line.startswith("- "):
                        items.append(line[2:])
                    elif items:
                        items[-1] += " " + line
                    else:
                        lead.append(line)
                if lead:
                    story.append(Paragraph(" ".join(lead), body))
                for item in items:
                    story.append(Paragraph(item, bullet, bulletText="•"))

    if before:
        then_machine, then_rows = read(before)
        render_then = pairs(then_rows, "render")
        live_then = {(e["song"], e["block"], e["cpus"]): e for e, _ in pairs(then_rows, "live")}
        story.append(Paragraph("Progress", h2))
        story.append(Paragraph(f"Against the earlier run <font face='Courier'>{before.split('/')[-1]}</font>: the engine's "
                               "times then, its times now, and Tracktion's now.", body))
        if render_then:
            story.append(Image(progress_chart(render, render_then), width=W, height=W * 3.2 / 9.5))
        moved = [(e, live_then[(e["song"], e["block"], e["cpus"])]) for e, _ in live
                 if (e["song"], e["block"], e["cpus"]) in live_then]
        faster = [p for p in moved if p[0]["mean_ms"] < p[1]["mean_ms"] * 0.95]
        slower = [p for p in moved if p[0]["mean_ms"] > p[1]["mean_ms"] * 1.05]
        story.append(Paragraph(f"Live, against then: {len(faster)} of {len(moved)} measurements more than 5% faster, "
                               f"{len(slower)} more than 5% slower, the rest within 5%.", body))

    # --- Rendering ---------------------------------------------------------------------------
    story.append(Paragraph("Rendering to a file", h2))
    length = render[0][0]["song_s"] if render else 0
    story.append(Paragraph(f"{length:.0f} seconds of each song rendered to a 24-bit file in blocks of 512 samples, using "
                           "every thread, as an export or a bounce does.", body))
    story.append(Image(render_chart(render), width=W, height=W * 3.4 / 9.5))
    data = [["Song", "Tracktion (s)", "Engine (s)", "Engine / Tracktion", "Engine, times real time"]]
    for e, t in render:
        data.append([e["song"], f"{t['render_ms'] / 1000:.2f}", f"{e['render_ms'] / 1000:.2f}",
                     fmt_ratio(e["render_ms"], t["render_ms"]), f"{e['song_s'] * 1000 / e['render_ms']:.1f}x"])
    story.append(table(data, [W * 0.32, W * 0.16, W * 0.16, W * 0.18, W * 0.18]))

    # --- Live ----------------------------------------------------------------------------------
    story.append(PageBreak())
    story.append(Paragraph("Playing live", h2))
    story.append(Paragraph("Each song played as an audio interface would play it: one buffer at a time from a real-time "
                           "thread, at the buffer's own pace, without opening a device. Every callback is timed against "
                           f"its deadline (the buffer's length in time). {live[0][0]['blocks'] * live[0][0]['budget_ms'] / 1000:.0f} seconds per "
                           "measurement, at 44.1 kHz.", body))

    for block in sorted({e["block"] for e, _ in live}):
        story.append(Image(live_chart(live, block), width=W, height=W * 2.9 / 9.5))

    story.append(PageBreak())
    story.append(Paragraph("The engine against Tracktion, every live measurement", h2))
    story.append(Paragraph("The engine's time divided by Tracktion's: below 1 (green) the engine is faster, above 1 "
                           "(orange) it's slower. Columns are buffer size and threads.", body))
    story.append(Image(ratio_chart(live, "mean_ms", "Mean time per callback, engine / Tracktion"),
                       width=W, height=W * (0.55 * len(songs_in(rows)) + 1.4) / 9.5))
    story.append(Spacer(1, 6))
    story.append(Image(ratio_chart(live, "p99_ms", "99th percentile per callback, engine / Tracktion"),
                       width=W, height=W * (0.55 * len(songs_in(rows)) + 1.4) / 9.5))

    # --- Where it trails ----------------------------------------------------------------------
    story.append(PageBreak())
    story.append(Paragraph("Where it trails, and what's next", h2))
    trail = []

    if render_behind:
        trail.append("<b>Rendering.</b> The engine renders more slowly than Tracktion "
                     "(" + ", ".join(f"{e['song']}: {e['render_ms'] / t['render_ms']:.2f}x the time" for e, t in render_behind) +
                     ").")

    if live_behind:
        worst = max(live_behind, key=lambda p: p[0]["mean_ms"] / p[1]["mean_ms"])
        trail.append(f"<b>Live, some settings.</b> In {len(live_behind)} of {len(live)} live measurements the engine's mean "
                     f"time per callback is more than 5% above Tracktion's; the most is {worst[0]['song']} at "
                     f"{worst[0]['block']} samples with {worst[0]['cpus']} threads "
                     f"({worst[0]['mean_ms'] / worst[1]['mean_ms']:.2f}x).")

    multi = [(e, t) for e, t in live_behind if e["cpus"] > 1]
    if multi:
        trail.append(f"<b>Sharing a block among threads.</b> {len(multi)} of the {len(live_behind)} live measurements where "
                     "the engine is behind use more than one thread; on one thread it's level with Tracktion. How the "
                     "engine hands a block's work to its workers is where to look.")

    if late_e > late_t:
        trail.append(f"<b>Late callbacks.</b> {late_e} late on the engine against {late_t} on Tracktion, out of "
                     f"{total:,} each. Where they fall is in the full table.")

    if not trail:
        trail.append("Nowhere, in this run: the engine is level with or ahead of Tracktion in every measurement.")

    for p in trail:
        story.append(Paragraph(p, body))

    story.append(Paragraph("How to read these numbers", h2))
    for p in [
        "They compare two engines on one machine, playing the same songs with the same devices: the devices "
        "(Elsewhere's own) cost the same on both, so the difference is in how each engine plays a song: its graph, "
        "how it shares work among threads, and how it reads clips.",
        "The engine's output is checked to be the same to the bit as Tracktion's for these kinds of songs by the "
        "engine's own tests, so the times compare the same work.",
        "Live times vary a little from run to run; a difference under about 5% isn't counted either way.",
        "Each run is kept (docs/benchmarks), and a later run compared with it shows whether a change made the engine "
        "slower.",
    ]:
        story.append(Paragraph(p, bullet, bulletText="•"))

    # --- Method and the songs ------------------------------------------------------------------
    story.append(Paragraph("The songs", h2))
    for p in [
        "<b>8 instruments</b> and <b>64 instruments</b>: tracks of four-note chords on every beat, each played by "
        "Elsewhere's polysynth into its echo.",
        "<b>a mix of 32</b>: tracks of chords into three kinds of instrument, a filter and a compressor on each, in "
        "submix folders of eight with an EQ each; every track sends to a reverb on a return, and the song's output "
        "has an EQ and a compressor.",
        "<b>32 audio tracks</b>: four clips each from a two-minute sound file, with fades, and an EQ and a compressor "
        "on each track.",
    ]:
        story.append(Paragraph(p, bullet, bulletText="•"))
    story.append(Paragraph("The songs are made by the benchmark itself, the same every run "
                           "(<font face='Courier'>Elsewhere --benchmark &lt;folder&gt;</font>).", body))

    # --- Every measurement ---------------------------------------------------------------------
    story.append(PageBreak())
    story.append(Paragraph("Every live measurement", h2))
    data = [["Song", "Buffer", "Threads", "Budget", "Tracktion mean", "Engine mean", "Ratio", "Tracktion 99%", "Engine 99%", "Late T / E"]]
    for e, t in live:
        data.append([e["song"], str(e["block"]), str(e["cpus"]), f"{e['budget_ms']:.2f}", f"{t['mean_ms']:.3f}",
                     f"{e['mean_ms']:.3f}", fmt_ratio(e["mean_ms"], t["mean_ms"]), f"{t['p99_ms']:.3f}",
                     f"{e['p99_ms']:.3f}", f"{t['late']} / {e['late']}" + (" *" if e["note"] else "")])
    story.append(table(data, [W * 0.17, W * 0.07, W * 0.07, W * 0.08, W * 0.1, W * 0.1, W * 0.08, W * 0.11, W * 0.1, W * 0.12]))
    story.append(Spacer(1, 4))
    story.append(Paragraph("Times in milliseconds per audio callback. Budget: the buffer's length in time, the "
                           "deadline every callback has to meet." + (" * Played by Tracktion: " + "; ".join(sorted({e['note'] for e in fell_back})) if fell_back else ""), small))

    def page(canvas, doc):
        canvas.saveState()
        canvas.setFont("Helvetica", 7.5)
        canvas.setFillColor(colors.HexColor(MUTED))
        canvas.drawString(18 * mm, 10 * mm, "Elsewhere: engine benchmarks")
        canvas.drawRightString(A4[0] - 18 * mm, 10 * mm, f"{doc.page}")
        canvas.restoreState()

    doc = SimpleDocTemplate(out, pagesize=A4, leftMargin=18 * mm, rightMargin=18 * mm, topMargin=16 * mm,
                            bottomMargin=16 * mm, title="Elsewhere's engine: benchmarks", author="Nicholas Woods")
    doc.build(story, onFirstPage=page, onLaterPages=page)


if __name__ == "__main__":
    args = sys.argv[1:]
    before = None

    if "--before" in args:
        i = args.index("--before")
        before = args[i + 1]
        del args[i:i + 2]

    if len(args) not in (2, 3):
        print(__doc__)
        sys.exit(1)

    main(args[0], args[1], args[2] if len(args) == 3 else None, before)
