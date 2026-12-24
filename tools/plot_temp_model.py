"""水温のモデルをつないだ実行（TEMP_MODEL=ON、Phase35）の出力から、水温とファンの割合の時間の変化をSVGに描く。

docs/images/temp_model_example.svgの作り直し方は、docs/commands.mdにある。
水温と割合は単位が違うので、1つのグラフに重ねず、横軸をそろえて上下に並べる。
割合はメーターに届いた値なので、ファン制御ECUが決めてから約1秒遅れて変わる。
"""
import re
import sys

from plot_fan_timeline import (FAN_FILL, FAN_STROKE, FONT, GRID, LEFT, MUTED, RIGHT, TEMP_LINE, TEXT, WIDTH,
                               runs, text)

TARGET_LOW = 90    # 狙いの範囲の下限。fan_ctrl.hのFAN_OFF_TEMPと同じ値
TARGET_HIGH = 100  # 狙いの範囲の上限。表の割合が100%になる温度で、status.hのSTATUS_TEMP_WARNと同じ値

RPM_Y = 62
TEMP_TOP, TEMP_BOTTOM = 84, 244
FAN_TOP, FAN_BOTTOM = 280, 380
HEIGHT = 440


def parse(lines):
    """サンプルごとの{"rpm", "temp", "percent"}のリストを返す"""
    samples = []
    for line in lines:
        if line.startswith("[Sample "):
            samples.append({})
        elif line.startswith("--- Stats"):
            break
        elif not samples:
            continue
        elif line.startswith("Speed:"):
            samples[-1]["rpm"] = int(re.search(r"RPM:\s*(\d+)", line).group(1))
            samples[-1]["temp"] = int(re.search(r"Temp:\s*(\d+)", line).group(1))
        elif line.startswith("[METER] FanStatus["):
            samples[-1]["percent"] = int(re.search(r"percent=(\d+)", line).group(1))
    return samples


def render(samples):
    step = (RIGHT - LEFT) / len(samples)

    def x_at(i):
        return LEFT + i * step

    temps = [s["temp"] for s in samples]
    lo = min(temps + [TARGET_LOW]) - 3
    hi = max(temps + [TARGET_HIGH]) + 5

    def temp_y(t):
        return TEMP_BOTTOM - (t - lo) * (TEMP_BOTTOM - TEMP_TOP) / (hi - lo)

    def fan_y(p):
        return FAN_BOTTOM - p * (FAN_BOTTOM - FAN_TOP) / 100

    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{WIDTH}" height="{HEIGHT}" '
           f'viewBox="0 0 {WIDTH} {HEIGHT}" font-family="{FONT}">',
           f'<rect width="{WIDTH}" height="{HEIGHT}" fill="#FFFFFF"/>',
           text(24, 28, "水温とファンの割合の変化（停車中、途中で回転数を上げて戻す）", size=16, weight="bold")]

    # 狙いの範囲の帯。縦線が隠れないように、先に描く
    out.append(f'<rect x="{LEFT}" y="{temp_y(TARGET_HIGH):.1f}" width="{RIGHT - LEFT}" '
               f'height="{temp_y(TARGET_LOW) - temp_y(TARGET_HIGH):.1f}" fill="#F1EFE8"/>')

    # 回転数の区間。変わる所に縦線を引き、区間の最後の水温に値を書く
    out.append(text(24, RPM_Y, "エンジン", color=MUTED))
    labeled = set()
    for start, end, rpm in runs([s["rpm"] for s in samples]):
        out.append(text((x_at(start) + x_at(end)) / 2, RPM_Y, f"{rpm}rpm", anchor="middle"))
        if start > 0:
            out.append(f'<line x1="{x_at(start):.1f}" y1="{RPM_Y - 10}" x2="{x_at(start):.1f}" y2="{FAN_BOTTOM}" '
                       f'stroke="{GRID}" stroke-width="1" stroke-dasharray="2 3"/>')
        labeled.add(end - 1)

    # 水温
    out.append(text(24, TEMP_TOP + 8, "水温", color=MUTED))
    out.append(text(RIGHT - 6, temp_y(TARGET_HIGH) - 10, f"狙いの範囲（{TARGET_LOW}〜{TARGET_HIGH}℃）",
                    size=12, color=MUTED, anchor="end"))
    for t in (TARGET_LOW, 95, TARGET_HIGH):
        out.append(text(LEFT - 8, temp_y(t), f"{t}℃", size=12, color=MUTED, anchor="end"))
    points = [(x_at(i) + step / 2, temp_y(s["temp"])) for i, s in enumerate(samples)]
    out.append(f'<polyline points="{" ".join(f"{x:.1f},{y:.1f}" for x, y in points)}" fill="none" '
               f'stroke="{TEMP_LINE}" stroke-width="2" stroke-linejoin="round"/>')
    for i in sorted(labeled):
        x, y = points[i]
        out.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="4" fill="{TEMP_LINE}" stroke="#FFFFFF" stroke-width="2"/>')
        out.append(text(x, y - 16 if samples[i]["temp"] < 95 else y + 16, f'{samples[i]["temp"]}℃', size=12, anchor="middle"))

    # ファンの割合。値は、前の秒から変わった所にだけ書く
    out.append(text(24, FAN_TOP - 20, "ファンの割合", color=MUTED))
    for p in (0, 50, 100):
        out.append(f'<line x1="{LEFT}" y1="{fan_y(p):.1f}" x2="{RIGHT}" y2="{fan_y(p):.1f}" stroke="{GRID}" '
                   f'stroke-width="{1 if p == 0 else 0.5}"/>')
        out.append(text(LEFT - 8, fan_y(p), f"{p}%", size=12, color=MUTED, anchor="end"))
    for i, s in enumerate(samples):
        p = s["percent"]
        if p > 0:
            out.append(f'<rect x="{x_at(i) + 2:.1f}" y="{fan_y(p):.1f}" width="{step - 4:.1f}" '
                       f'height="{FAN_BOTTOM - fan_y(p):.1f}" fill="{FAN_FILL}" stroke="{FAN_STROKE}" stroke-width="1"/>')
        if i > 0 and p != samples[i - 1]["percent"]:
            out.append(text(x_at(i) + step / 2, fan_y(p) - 9, f"{p}", size=11, color=TEXT, anchor="middle"))

    for i in range(len(samples)):
        if i == 0 or (i + 1) % 5 == 0:
            out.append(text(x_at(i) + step / 2, FAN_BOTTOM + 14, f"{i + 1}", size=12, color=MUTED, anchor="middle"))
    out.append(text(RIGHT, FAN_BOTTOM + 32, "経過時間（秒）", size=12, color=MUTED, anchor="end"))
    out.append(text(24, FAN_BOTTOM + 48, "※ プログラムの出力から作図（水温は計算のモデル）。割合はメーターに届いた値で、約1秒遅れる",
                    size=11, color=MUTED))
    out.append("</svg>")
    return "\n".join(out) + "\n"


def main():
    samples = parse(sys.stdin)
    if not samples or any(set(s) != {"rpm", "temp", "percent"} for s in samples):
        sys.exit("回転数・水温・ファンの割合がそろった出力（イグニッションONのまま、LOG_LEVEL=0）が必要です")
    sys.stdout.write(render(samples))


if __name__ == "__main__":
    main()
