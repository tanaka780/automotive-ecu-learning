"""正常走行（docs/scenarios.md）の結合テスト。

センサ値が正常範囲のままエンジンをかけて走り、最後にエンジンを切る流れで、警告もDTCも出ないことと、
メーターECUがずっと正しい値を表示することを、仕様の項目（N1〜N4・N6）ごとに確かめる。
N5（警告灯は確認の3秒だけ）はtest_meter_lamps.pyのMeterLampsTestで確かめる。
秒まで照合するため、時間を仮想化した版（sensor_sim_virtual）で動かす。`make scenario`で実行する。
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sensor_sim_runner import SENSOR_SIM_VIRTUAL, run_sensor_sim

# 正常範囲（車速50・回転数2000・水温70℃）のまま、1〜17秒目はエンジンがかかり、18秒目に切る
NORMAL_DRIVING_FIXTURE = "MODE=FIXED\nSPEED=50\nRPM=2000\nTEMP=70\nIGNITION=ON\nIGNITION@18=OFF\n"
ON_SAMPLES = list(range(1, 18))


def split_samples(lines):
    """標準出力の行を、"[Sample NN]"ごとに{サンプル番号: その間に出た行のリスト}へ分ける（"--- Stats"以降は含めない）。
    test_fan_control.py・test_fault_occurrence.pyにも同じ関数がある"""
    samples = {}
    current = None
    for line in lines:
        if line.startswith("[Sample "):
            current = int(line[len("[Sample "):-1])
            samples[current] = []
        elif line.startswith("--- Stats"):
            current = None
        elif current is not None:
            samples[current].append(line)
    return samples


class NormalDrivingTest(unittest.TestCase):
    """N1・N2・N3・N4・N6：正常走行：エンジンをかけて正常範囲のまま走り、エンジンを切る"""

    @classmethod
    def setUpClass(cls):
        cls.result = run_sensor_sim({"fixture.txt": NORMAL_DRIVING_FIXTURE}, SENSOR_SIM_VIRTUAL)
        cls.lines = cls.result.stdout.splitlines()
        cls.samples = split_samples(cls.lines)

    def samples_with_prefix(self, prefix):
        return [n for n, lines in sorted(self.samples.items()) if any(line.startswith(prefix) for line in lines)]

    def test_flow(self):
        """前提：20サンプル最後まで実行され、1秒目にエンジンがかかり、18秒目に切れる"""
        self.assertEqual(0, self.result.returncode)
        self.assertEqual(list(range(1, 21)), sorted(self.samples))
        self.assertIn("[IGN] OFF -> ON", self.samples[1])
        self.assertIn("[IGN] ON -> OFF", self.samples[18])

    def test_status_always_normal(self):
        """N1：エンジンがかかっている1〜17秒目の状態表示は、3つともNORMAL"""
        normal = "[STATUS] Speed: NORMAL   | RPM: NORMAL   | Temp: NORMAL  "
        statuses = [line for line in self.lines if line.startswith("[STATUS]")]
        self.assertEqual([normal] * len(ON_SAMPLES), statuses)

    def test_no_alert(self):
        """N2：警告ログは出ない"""
        self.assertFalse([line for line in self.lines if line.startswith("[ALERT]")])

    def test_no_dtc(self):
        """N3：DTCの発生回数は0のままで、フリーズフレームも記録されない"""
        dtc_lines = [line for line in self.lines if line.startswith("[DTC]")]
        self.assertEqual(5, len(dtc_lines))
        for line in dtc_lines[:4]:
            self.assertIn("NONE     occurrences: 0", line)
        self.assertEqual("[DTC] Freeze Frame: not captured (no DTC occurred)", dtc_lines[4])

    def test_meter_shows_received_values(self):
        """N4：メーターECUは、エンジンがかかっている間ずっと、受け取った値と、確定異常もオーバーヒートも無いことを表示する。
        エンジンを切った後は表示しない。警告灯データは200ms周期なので、FaultStatusの行は1秒に何回も出る"""
        engine = "[METER] EngineStatus[OK] speed=50 rpm=2000 temp=70"
        fault = "[METER] FaultStatus[OK] speed=0 rpm=0 temp=0 overheat=0"
        for prefix, expected in (("[METER] EngineStatus", engine), ("[METER] FaultStatus", fault)):
            shown = [line for line in self.lines if line.startswith(prefix)]
            self.assertEqual(ON_SAMPLES, self.samples_with_prefix(prefix))
            self.assertEqual({expected}, set(shown))

    def test_fan_stays_off(self):
        """N6：水温はON閾値未満のままなので、ファンはOFFのまま一度も切り替わらない"""
        self.assertFalse([line for line in self.lines if line.startswith("[FAN] Fan ")])
        fan_shown = [line for line in self.lines if line.startswith("[METER] FanStatus")]
        self.assertTrue(fan_shown)
        self.assertEqual(["[METER] FanStatus[OK] fan=0 percent=0"] * len(fan_shown), fan_shown)


if __name__ == "__main__":
    unittest.main()
