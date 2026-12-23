"""水温のモデル（sim/plant.c、Phase35）をつないだ実行の結合テスト。

fixture.txtのTEMP_MODEL=ONで、ファンの出力が次の水温に返ってくる形（閉ループ）で動かす。
何秒目に何℃になるかまで照合するため、時間を仮想化した版（sensor_sim_virtual）で動かす。`make scenario`で実行する。
期待値は手計算（2000rpmで1秒に+2℃、ファンONで-6℃）。
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sensor_sim_runner import SENSOR_SIM_VIRTUAL, run_sensor_sim

FIXTURE = "MODE=FIXED\nSPEED=0\nRPM=2000\nTEMP=90\nIGNITION=ON\nTEMP_MODEL=ON\n"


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


class TempModelTest(unittest.TestCase):
    def test_on_off_control_keeps_cycling(self):
        """今のON/OFFの制御では、水温が88〜96℃の間を6秒の周期で上下し続ける。
        96℃でON、88℃でOFFになり、閾値（95・90℃）を1秒分だけ行き過ぎる"""
        code, lines, temps, fan = run(FIXTURE)
        self.assertEqual(0, code)
        self.assertIn("[FIXTURE] Temp model: ON", lines)
        cycle = [90, 92, 94, 96, 92, 88]
        self.assertEqual({n: cycle[(n - 1) % 6] for n in range(1, 21)}, temps)
        on, off = "[FAN] Fan ON (temp)", "[FAN] Fan OFF"
        self.assertEqual({4: on, 6: off, 10: on, 12: off, 16: on, 18: off}, fan)

    def test_first_sample_is_initial_temperature(self):
        """最初のサンプルはTEMP=の90℃のまま。1秒たった2サンプル目から変わる（100km/hの走行風で1℃下がり、+2-1で91℃）。
        停車中だと、最初に余分に1回進めても水温が変わらず見つけられないので、走行中で確かめる"""
        _, _, temps, _ = run(FIXTURE.replace("SPEED=0", "SPEED=100"))
        self.assertEqual((90, 91), (temps[1], temps[2]))

    def test_temperature_moves_while_engine_ecu_is_stalled(self):
        """エンジン監視ECUの処理が5サンプル目の後に6回分止まっても、本当の水温は変わり続ける。
        止まる前の92℃から、ファンがONのまま7秒で28℃下がり、再開した6サンプル目は64℃になる"""
        stall = "TARGET=ENGINE_SAMPLE\nSTART_MS=4500\nEND_MS=10500\n"
        _, _, temps, _ = run(FIXTURE, **{"task_stall.txt": stall})
        self.assertEqual((92, 64), (temps[5], temps[6]))

    def test_engine_off_stops_heat_and_fan(self):
        """5〜7サンプル目にエンジンを切ると、発熱もファンも止まるので水温は92℃のまま。
        ファンは切る前にONだったが、切っている間は回っていないものとして扱う"""
        _, _, temps, _ = run(FIXTURE + "IGNITION@5=OFF\nIGNITION@8=ON\n")
        self.assertNotIn(5, temps)
        self.assertEqual([92, 94, 96, 92], [temps[n] for n in (8, 9, 10, 11)])

    def test_sensor_fault_overrides_reading(self):
        """TEMP@N=OPENは、モデルを使っていても、その秒からセンサの読み値を断線の値(0)にする"""
        _, lines, temps, _ = run(FIXTURE + "TEMP@6=OPEN\n")
        self.assertEqual([92] + [0] * 15, [temps[n] for n in range(5, 21)])
        self.assertIn("[FAULT] Degraded: Temp", lines)

    def test_not_used_without_fixed_mode(self):
        """MODE=RANDOMでは、TEMP_MODEL=ONがあっても使わない"""
        _, lines, _, _ = run("MODE=RANDOM\nIGNITION=ON\nTEMP_MODEL=ON\n")
        self.assertNotIn("[FIXTURE] Temp model: ON", lines)


if __name__ == "__main__":
    unittest.main()
