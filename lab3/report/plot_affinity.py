import csv
from pathlib import Path
from subprocess import check_output

from reportlab.lib.colors import HexColor
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen.canvas import Canvas


def main():
    report = Path(__file__).resolve().parent
    with (report / "affinity_summary.csv").open(newline="") as source:
        rows = {row["profile"]: row for row in csv.DictReader(source)}
    labels = {
        "one_core": "1 поток, 1 ядро",
        "four_cores": "4 потока, 4 ядра",
        "eight_unrestricted": "8 потоков, CPU 0–15",
        "eight_cores": "8 потоков, 8 ядер без SMT-соседа",
        "eight_smt_four_cores": "8 потоков, 4 ядра с SMT",
        "sixteen_unrestricted": "16 потоков, CPU 0–15",
    }
    regular = check_output(["fc-match", "-f", "%{file}", "Liberation Sans"], text=True)
    pdfmetrics.registerFont(TTFont("Label", regular))
    plot = Canvas(str(report / "figures" / "affinity.pdf"), pagesize=(451, 235))
    plot.setTitle("Ускорение при разных масках CPU")
    ink, blue, grid = map(HexColor, ("#20313b", "#165278", "#dfe5e8"))
    baseline = float(rows["one_core"]["median"])
    max_speedup = max(baseline / float(row["minimum"]) for row in rows.values())
    max_tick = int(max_speedup) + 1
    left, right, bottom, top = 171, 414, 38, 193

    def x(speedup):
        return left + speedup * (right - left) / max_tick

    plot.setFont("Label", 9.5)
    for tick in range(max_tick + 1):
        plot.setStrokeColor(grid)
        plot.line(x(tick), bottom, x(tick), top)
        plot.setFillColor(ink)
        plot.drawCentredString(x(tick), 25, str(tick))
    plot.drawCentredString((left + right) / 2, 9, "Ускорение  T(1) / T(p)")
    plot.drawRightString(448, 207, "Медиана")
    plot.setStrokeColor(blue)
    plot.setLineWidth(1.5)
    plot.line(left, 218, left + 22, 218)
    plot.setFillColor(blue)
    plot.circle(left + 11, 218, 3, fill=1, stroke=0)
    plot.setFillColor(ink)
    plot.drawString(left + 29, 215, "Медиана и диапазон по семи запускам")

    for index, (key, label) in enumerate(labels.items()):
        row = rows[key]
        y = 184 - index * 26
        low = x(baseline / float(row["maximum"]))
        high = x(baseline / float(row["minimum"]))
        speedup = float(row["speedup"])
        plot.setFillColor(ink)
        plot.drawString(0, y - 3, label)
        plot.drawRightString(448, y - 3, f"{speedup:.2f}×".replace(".", ","))
        plot.setStrokeColor(blue)
        plot.line(low, y, high, y)
        plot.line(low, y - 3, low, y + 3)
        plot.line(high, y - 3, high, y + 3)
        plot.setFillColor(blue)
        plot.circle(x(speedup), y, 3.3, fill=1, stroke=0)
    plot.save()


if __name__ == "__main__":
    main()
