import csv
from collections import defaultdict
from pathlib import Path
from statistics import median
from subprocess import check_output

from reportlab.lib.colors import HexColor
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen.canvas import Canvas


def main():
    report = Path(__file__).resolve().parent
    samples = defaultdict(list)
    with (report / "pinning_measurements.csv").open(newline="") as source:
        for row in csv.DictReader(source):
            key = row["placement"], int(row["threads"])
            samples[key].append(float(row["seconds"]))

    font = check_output(["fc-match", "-f", "%{file}", "Liberation Sans"], text=True)
    pdfmetrics.registerFont(TTFont("Label", font))
    plot = Canvas(str(report / "figures" / "pinning.pdf"), pagesize=(451, 245))
    plot.setTitle("Ускорение с закреплением потоков за CPU")
    ink, grid, ideal, pinned, free = map(
        HexColor, ("#263542", "#dfe5e8", "#697983", "#17649a", "#ad4715")
    )
    plot.setFont("Label", 9)
    left, bottom, width, height = 47, 41, 385, 164

    def x(threads):
        return left + (threads - 1) * width / 15

    def y(speedup):
        return bottom + speedup * height / 16

    plot.setFillColor(ink)
    plot.drawString(left, 214, "Ускорение S(p) = T(1) / T(p)")
    plot.drawCentredString(left + width / 2, 12, "Число потоков p")
    for tick in range(0, 17, 2):
        plot.setStrokeColor(grid)
        plot.line(left, y(tick), left + width, y(tick))
        plot.drawRightString(left - 9, y(tick) - 3, str(tick))
    for threads in (1, 4, 8, 16):
        plot.drawCentredString(x(threads), 28, str(threads))

    plot.setStrokeColor(ideal)
    plot.setDash(4, 3)
    plot.line(x(1), y(1), x(16), y(16))
    plot.setDash()
    plot.setFillColor(ideal)
    plot.drawString(x(12), y(10.5), "Идеал S(p) = p")

    baseline = median(samples["pinned", 1])
    points = [
        (threads, baseline / median(samples["pinned", threads]))
        for threads in (1, 4, 8, 16)
    ]
    plot.setStrokeColor(pinned)
    plot.setLineWidth(1.6)
    for (p1, s1), (p2, s2) in zip(points, points[1:]):
        plot.line(x(p1), y(s1), x(p2), y(s2))
    plot.setFillColor(pinned)
    plot.drawString(left, 231, "● Закрепление за CPU")
    for threads, speedup in points:
        plot.circle(x(threads), y(speedup), 3.1, fill=1, stroke=0)
        label = f"{speedup:.2f}×".replace(".", ",")
        if threads == 1:
            plot.drawString(x(threads) + 5, y(speedup) - 10, label)
        else:
            plot.drawRightString(x(threads) - 5, y(speedup) + 8, label)

    speedup = baseline / median(samples["free", 8])
    plot.setFillColor(free)
    plot.drawString(left + 145, 231, "■ Свободное размещение (8 потоков)")
    plot.rect(x(8) - 3, y(speedup) - 3, 6, 6, fill=1, stroke=0)
    plot.drawString(x(8) + 8, y(speedup) - 14, f"{speedup:.2f}×".replace(".", ","))
    plot.save()


if __name__ == "__main__":
    main()
