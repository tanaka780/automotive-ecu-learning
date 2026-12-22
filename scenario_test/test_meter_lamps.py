"""警告灯の表示（docs/scenarios.md、Phase33）の結合テスト。

メーターECU役が、警告灯データ（確定異常のビット・高温のビット）と、その途絶から、エンジン警告灯と水温警告灯を
決めて表示することを、仕様の項目（L1〜L8、docs/scenarios.mdの「警告灯の表示」）ごとに確かめる。
灯は変わったときだけ`[METER] Lamps engine=0/1 temp=0/1`の1行が出るので、何サンプル目にどう変わったかの並びで照合する。
秒まで照合するため、時間を仮想化した版（sensor_sim_virtual）で動かす。`make scenario`で実行する。
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sensor_sim_runner import SENSOR_SIM_VIRTUAL, run_sensor_sim

LAMPS_PREFIX = "[METER] Lamps "


def fixture(temp, speed=50, extra=""):
    return f"MODE=FIXED\nSPEED={speed}\nRPM=2000\nTEMP={temp}\nIGNITION=ON\n{extra}"


def lamp_changes(files):
    """filesで動かし、灯が変わった (サンプル番号, エンジン警告灯, 水温警告灯) の並びを返す。

    サンプルの処理の後（"--- Stats"以降）に出た灯の行は、どのサンプルにも入らないので並びに含めない
    （出ないことはL7・L8の確認で並び全体を比べて確かめる）。
    """
    result = run_sensor_sim(files, SENSOR_SIM_VIRTUAL)
    changes, sample, outside = [], None, []
    for line in result.stdout.splitlines():
        if line.startswith("[Sample "):
            sample = int(line[len("[Sample "):-1])
        elif line.startswith("--- Stats"):
            sample = None
        elif line.startswith(LAMPS_PREFIX):
            values = dict(kv.split("=") for kv in line[len(LAMPS_PREFIX):].split())
            entry = (sample, int(values["engine"]), int(values["temp"]))
            (changes if sample is not None else outside).append(entry)
    return result.returncode, changes, outside


class MeterLampsTest(unittest.TestCase):

    def test_L1_L2_L8_check_then_follow_without_fault(self):
        """N5・L1・L2・L8：異常が無いとき、エンジンをかけた1サンプル目から3秒間（3サンプル分）は2つとも点き、
        4サンプル目に2つとも消える。灯が変わった2回だけ行が出る"""
        code, changes, outside = lamp_changes({"fixture.txt": fixture(temp=70)})
        self.assertEqual(0, code)
        self.assertEqual([(1, 1, 1), (4, 0, 0)], changes)
        self.assertEqual([], outside)

    def test_L2_fault_during_check_stays_lit(self):
        """L2：確認の間（3サンプル目）に車速の確定異常が起きると、確認が終わる4サンプル目に、
        エンジン警告灯は点いたまま、水温警告灯だけが消える"""
        _, changes, _ = lamp_changes({"fixture.txt": fixture(temp=70, speed=110)})
        self.assertEqual([(1, 1, 1), (4, 1, 0)], changes)

    def test_L3_engine_lamp_follows_sensor_fault(self):
        """L3：水温センサの断線（最初から）で確定した異常は、エンジン警告灯で知らせ、水温警告灯は点けない。
        8サンプル目から値域内（100℃）に戻り、3サンプル続いて復帰した10サンプル目にエンジン警告灯が消える"""
        _, changes, _ = lamp_changes({"fixture.txt": fixture(temp="OPEN", extra="TEMP@8=100\n")})
        self.assertEqual([(1, 1, 1), (4, 1, 0), (10, 0, 0)], changes)

    def test_L4_temp_lamp_follows_overheat(self):
        """O3・L4：オーバーヒート（7サンプル目に118℃）で水温警告灯だけが点き、切る閾値以下（91℃）に下がった
        13サンプル目に消える。エンジン警告灯は点かない"""
        _, changes, _ = lamp_changes({"fixture.txt": fixture(temp=70, extra="TEMP@7=118\nTEMP@13=91\n")})
        self.assertEqual([(1, 1, 1), (4, 0, 0), (7, 0, 1), (13, 0, 0)], changes)

    def test_L5_lamps_are_independent(self):
        """L5：オーバーヒート中（115℃）に水温センサがショートすると、確定した6サンプル目に2つとも点く。
        115℃に戻って復帰した14サンプル目には、エンジン警告灯だけが消え、水温警告灯は点いたまま"""
        _, changes, _ = lamp_changes({"fixture.txt": fixture(temp=115, extra="TEMP@4=SHORT\nTEMP@12=115\n")})
        self.assertEqual([(1, 1, 1), (4, 0, 1), (6, 1, 1), (14, 0, 1)], changes)

    def test_L6_link_lost_lights_both(self):
        """L6：異常が無くても、警告灯データの途絶が確定した7サンプル目に2つとも点き、
        回復した12サンプル目に、届いた通知（異常なし）に従って2つとも消える"""
        _, changes, _ = lamp_changes({
            "fixture.txt": fixture(temp=70),
            "can_fault.txt": "MODE=DROP\nTARGET=FAULT_STATUS\nSTART_MS=5500\nEND_MS=10500\n",
        })
        self.assertEqual([(1, 1, 1), (4, 0, 0), (7, 1, 1), (12, 0, 0)], changes)

    def test_L7_off_shows_nothing_and_restart_checks_again(self):
        """L7：イグニッションOFF（5〜7サンプル目）の間は行が出ない。ONに戻した8サンプル目から、
        また3秒間2つとも点き、11サンプル目に消える"""
        _, changes, outside = lamp_changes({"fixture.txt": fixture(temp=70, extra="IGNITION@5=OFF\nIGNITION@8=ON\n")})
        self.assertEqual([(1, 1, 1), (4, 0, 0), (8, 1, 1), (11, 0, 0)], changes)
        self.assertEqual([], outside)


if __name__ == "__main__":
    unittest.main()
