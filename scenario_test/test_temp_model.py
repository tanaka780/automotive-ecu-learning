"""水温のモデル（sim/plant.c、Phase35）をつないだ実行の結合テスト。

fixture.txtのTEMP_MODEL=ONで、ファンの出力が次の水温に返ってくる形（閉ループ）で動かす。
何秒目に何℃になるかまで照合するため、時間を仮想化した版（sensor_sim_virtual）で動かす。`make scenario`で実行する。
期待値は手計算（2000rpmで1秒に+2℃、ファン100%で-6℃）。
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sensor_sim_runner import SENSOR_SIM_VIRTUAL, run_sensor_sim

FIXTURE = "MODE=FIXED\nSPEED=0\nRPM=2000\nTEMP=90\nIGNITION=ON\nTEMP_MODEL=ON\n"
FIGURE_FIXTURE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools",
                              "temp_model_example_fixture.txt")


def run(fixture, **files):
    """動かして、(終了コード, 出力の行, {サンプル番号: センサの水温}, {サンプル番号: ファンが変わった行}) を返す"""
    result = run_sensor_sim({"fixture.txt": fixture, **files}, SENSOR_SIM_VIRTUAL)
    lines = result.stdout.splitlines()
    temps, fan, sample = {}, {}, None
    for line in lines:
        if line.startswith("[Sample "):
            sample = int(line[len("[Sample "):-1])
        elif line.startswith("Speed:") and "| Temp:" in line and line.endswith(" C"):
            temps[sample] = int(line.split("Temp:")[1].split()[0])
        elif line.startswith("[FAN] Fan "):
            fan[sample] = line
    return result.returncode, lines, temps, fan


def meter_percents(lines):
    """メーターに表示されたファンの割合を、出た順に返す"""
    return [int(line.split("percent=")[1]) for line in lines if line.startswith("[METER] FanStatus[")]


class TempModelTest(unittest.TestCase):
    def test_map_control_settles(self):
        """2000rpmでは、4サンプル目の96℃でONになった後、ファンの割合が下がって水温が91〜92℃に落ち着き、
        ON/OFFを繰り返さない（100%で回すと88〜96℃を上下し続けていた）"""
        code, lines, temps, fan = run(FIXTURE)
        self.assertEqual(0, code)
        self.assertIn("[FIXTURE] Temp model: ON", lines)
        expected = [90, 92, 94, 96, 94] + [92] * 10 + [91] + [92] * 4
        self.assertEqual(expected, [temps[n] for n in range(1, 21)])
        self.assertEqual({4: "[FAN] Fan ON (temp)"}, fan)
        # ファン状態は1秒遅れで届く。96℃は68%、94℃は52%、92℃は36%、91℃は28%
        self.assertEqual([0] * 4 + [68, 52] + [36] * 10 + [28] + [36] * 3, meter_percents(lines))

    def test_light_load_still_cycles(self):
        """発熱の小さい800rpmでは、弱く回しても冷えすぎるので、ON/OFFの繰り返しが残る"""
        _, _, _, fan = run(FIXTURE.replace("RPM=2000", "RPM=800"))
        on, off = "[FAN] Fan ON (temp)", "[FAN] Fan OFF"
        self.assertEqual({8: on, 11: off, 17: on}, fan)

    def test_temperature_stays_in_target_range(self):
        """90℃から始めて20秒間、水温が狙いの範囲（ファンを止める90℃〜注意レベルになる100℃）から出ない。
        800rpm・120km/hだけは、発熱より走行風のほうが大きく、ファンが一度も回らなくても90℃を下回る"""
        for rpm in (800, 1200, 2000, 3000, 4000, 5000, 6000):
            for speed in (0, 40, 80, 120):
                with self.subTest(rpm=rpm, speed=speed):
                    fixture = FIXTURE.replace("RPM=2000", f"RPM={rpm}").replace("SPEED=0", f"SPEED={speed}")
                    _, _, temps, fan = run(fixture)
                    self.assertEqual(20, len(temps))
                    self.assertLessEqual(max(temps.values()), 100)
                    if (rpm, speed) == (800, 120):
                        self.assertEqual({}, fan)
                        self.assertEqual(82, min(temps.values()))
                    else:
                        self.assertGreaterEqual(min(temps.values()), 90)

    def test_fan_follows_load_change(self):
        """回転数を8サンプル目に5000へ上げ、14サンプル目に2000へ戻すと、割合が36%→84%→36%と変わり、
        水温は98℃までで92℃に戻る。docs/images/temp_model_example.svgと同じ条件"""
        with open(FIGURE_FIXTURE, encoding="utf-8") as f:
            _, lines, temps, fan = run(f.read())
        expected = [90, 92, 94, 96, 94, 92, 92, 92, 95, 97, 97, 98, 98, 98, 95, 93, 92, 92, 92, 92]
        self.assertEqual(expected, [temps[n] for n in range(1, 21)])
        self.assertEqual([0] * 4 + [68, 52, 36, 36, 36, 60, 76, 76, 84, 84, 84, 60, 44, 36, 36, 36],
                         meter_percents(lines))
        self.assertEqual({4: "[FAN] Fan ON (temp)"}, fan)

    def test_first_sample_is_initial_temperature(self):
        """最初のサンプルはTEMP=の90℃のまま。1秒たった2サンプル目から変わる（100km/hの走行風で1℃下がり、+2-1で91℃）。
        停車中だと、最初に余分に1回進めても水温が変わらず見つけられないので、走行中で確かめる"""
        _, _, temps, _ = run(FIXTURE.replace("SPEED=0", "SPEED=100"))
        self.assertEqual((90, 91), (temps[1], temps[2]))

    def test_temperature_moves_while_engine_ecu_is_stalled(self):
        """エンジン監視ECUの処理が5サンプル目の後に6回分止まっても、本当の水温は変わり続ける。
        94℃から、途絶が確定するまでは表の52%で、確定した後は100%で下がり、再開した6サンプル目は71℃になる"""
        stall = "TARGET=ENGINE_SAMPLE\nSTART_MS=4500\nEND_MS=10500\n"
        _, _, temps, _ = run(FIXTURE, **{"task_stall.txt": stall})
        self.assertEqual((94, 71), (temps[5], temps[6]))

    def test_engine_off_stops_heat_and_fan(self):
        """5〜7サンプル目にエンジンを切ると、発熱もファンも止まるので水温は94℃のまま。
        ファンは切る前にONだったが、切っている間は回っていないものとして扱う"""
        _, _, temps, _ = run(FIXTURE + "IGNITION@5=OFF\nIGNITION@8=ON\n")
        self.assertNotIn(5, temps)
        self.assertEqual([94, 96, 94, 92], [temps[n] for n in (8, 9, 10, 11)])

    def test_sensor_fault_overrides_reading(self):
        """TEMP@N=OPENは、モデルを使っていても、その秒からセンサの読み値を断線の値(0)にする"""
        _, lines, temps, _ = run(FIXTURE + "TEMP@6=OPEN\n")
        self.assertEqual([94] + [0] * 15, [temps[n] for n in range(5, 21)])
        self.assertIn("[FAULT] Degraded: Temp", lines)

    def test_percent_is_max_on_failures(self):
        """水温センサの故障・通信の途絶・受信のタスクの停止でファンをONにしている間は、表を使わず100%で回す。
        水温93℃（表なら、停車中は44%）から始め、どの故障でも100%がメーターに届くことを確かめる"""
        base = "MODE=FIXED\nSPEED=0\nRPM=2000\nTEMP=95\nTEMP@2=93\nIGNITION=ON\n"
        during = "START_MS=4500\nEND_MS=30000\n"
        cases = {
            "水温センサの故障": (base + "TEMP@5=OPEN\n", {}),
            "警告灯データの途絶": (base, {"can_fault.txt": "MODE=DROP\nTARGET=FAULT_STATUS\n" + during}),
            "ゲージデータの途絶": (base, {"can_fault.txt": "MODE=DROP\nTARGET=ENGINE_STATUS\n" + during}),
            "判断のタスクの停止": (base, {"task_stall.txt": "TARGET=FAN_RX_FAULT_STATUS\n" + during}),
            "水温を受け取るタスクの停止": (base, {"task_stall.txt": "TARGET=FAN_RX_ENGINE_STATUS\n" + during}),
        }
        for name, (fixture, files) in cases.items():
            with self.subTest(name):
                percents = meter_percents(run(fixture, **files)[1])
                self.assertEqual([0, 60, 44, 44], percents[:4])
                self.assertEqual([100] * 10, percents[-10:])
                self.assertEqual({44, 100}, set(percents[4:]))

    def test_not_used_without_fixed_mode(self):
        """MODE=RANDOMでは、TEMP_MODEL=ONがあっても使わない"""
        _, lines, _, _ = run("MODE=RANDOM\nIGNITION=ON\nTEMP_MODEL=ON\n")
        self.assertNotIn("[FIXTURE] Temp model: ON", lines)


if __name__ == "__main__":
    unittest.main()
