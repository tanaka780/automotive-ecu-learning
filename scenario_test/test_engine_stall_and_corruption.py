"""エンジン監視ECUの処理の停止と、警告灯データの破損（docs/scenarios.mdの「通信故障」、Phase34）の結合テスト。

エンジン監視ECU役のサンプルの処理を止めたとき（task_stall.txtのTARGET=ENGINE_SAMPLE）と、
送った後のバスの上で警告灯データのビットを反転させたとき（can_fault.txtのMODE=FLIP）に、
メーターECU役の灯と水温の表示、ファン制御ECU役のファンが安全側に倒れることを確かめる。
サンプルの番号まで照合するため、時間を仮想化した版（sensor_sim_virtual）で動かす。`make scenario`で実行する。
止めている間はサンプルの番号が進まないので、止めている間の出来事は、止める前の最後のサンプルの番号に入る。
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sensor_sim_runner import SENSOR_SIM_VIRTUAL, run_sensor_sim

LAMPS_PREFIX = "[METER] Lamps "


def fixture(temp):
    return f"MODE=FIXED\nSPEED=50\nRPM=2000\nTEMP={temp}\nIGNITION=ON\n"


def stall(start_ms, end_ms):
    return f"TARGET=ENGINE_SAMPLE\nSTART_MS={start_ms}\nEND_MS={end_ms}\n"


def flip(mask, start_ms, end_ms):
    return f"MODE=FLIP\nTARGET=FAULT_STATUS\nFLIP_MASK={mask}\nSTART_MS={start_ms}\nEND_MS={end_ms}\n"


def run(files):
    """filesで動かし、(終了コード, 出力の行, 灯が変わった (サンプル番号, エンジン警告灯, 水温警告灯) の並び) を返す"""
    result = run_sensor_sim(files, SENSOR_SIM_VIRTUAL)
    lines = result.stdout.splitlines()
    changes, sample = [], None
    for line in lines:
        if line.startswith("[Sample "):
            sample = int(line[len("[Sample "):-1])
        elif line.startswith(LAMPS_PREFIX) and sample is not None:
            values = dict(kv.split("=") for kv in line[len(LAMPS_PREFIX):].split())
            changes.append((sample, int(values["engine"]), int(values["temp"])))
    return result.returncode, lines, changes


class EngineStallTest(unittest.TestCase):
    """C4・C9：エンジン監視ECUの判断が止まり、警告灯データを送るのをやめる"""

    def test_stall_lights_both_lamps_and_hides_temp(self):
        """70℃で5サンプル目の後（4.5〜9.5秒）にサンプルの処理を止めると、エンジン監視ECUは警告灯データを送るのをやめる。
        メーターはゲージデータより先に警告灯データの途絶を見つけて2つとも点け、水温を「--」にし、ファンはONになる。
        再開すると6サンプル目に警告灯データが回復して灯が消え、ゲージデータも回復した8サンプル目にファンがOFFになる"""
        code, lines, changes = run({"fixture.txt": fixture(70), "task_stall.txt": stall(4500, 9500)})
        self.assertEqual(0, code)
        self.assertEqual([(1, 1, 1), (4, 0, 0), (5, 1, 1), (6, 0, 0)], changes)
        self.assertIn("[FAULT] No decision for too long, FaultStatus not sent", lines)
        self.assertLess(lines.index("[CAN] FaultStatus link lost"), lines.index("[CAN] EngineStatus link lost"))
        self.assertIn("[METER] EngineStatus[LOST] speed=50 rpm=2000 temp=--", lines)
        self.assertIn("[FAN] Fan ON (link lost)", lines)
        self.assertIn("[FAULT] Decision resumed", lines)

    def test_stall_during_start_check_keeps_lamps_lit(self):
        """エンジンをかけた直後（0.5秒から）に止めると、3秒の確認が終わっても灯は消えず、
        再開して警告灯データが回復した2サンプル目に、届いた通知（異常なし）に従って消える"""
        _, _, changes = run({"fixture.txt": fixture(70), "task_stall.txt": stall(500, 9500)})
        self.assertEqual([(1, 1, 1), (2, 0, 0)], changes)

    def test_no_stale_log_without_stall(self):
        """止めなければ、判断が古いというログは出ない"""
        _, lines, _ = run({"fixture.txt": fixture(70)})
        self.assertFalse([line for line in lines if line.startswith("[FAULT] No decision")])


class FaultStatusCorruptionTest(unittest.TestCase):
    """C1・C2・C8：警告灯データのフレームが途中で化ける"""

    def test_single_flip_changes_nothing(self):
        """水温センサの断線（確定異常）中に、警告灯データの水温のビットを1回だけ（8.2秒）反転させても、
        CRCが合わないフレームは使われないので、灯もファンも変わらず、途絶にもならない"""
        _, lines, changes = run({"fixture.txt": fixture("OPEN"), "can_fault.txt": flip(4, 8100, 8250)})
        self.assertEqual([(1, 1, 1), (4, 1, 0)], changes)
        self.assertNotIn("[FAN] Fan OFF", lines)
        self.assertFalse([line for line in lines if line.endswith("link lost")])   # 最後の記録の一覧の行は含めない

    def test_continuous_flip_is_treated_as_link_lost(self):
        """同じビットを続けて（8.1〜14秒）反転させると、3回続いた9サンプル目に警告灯データの途絶となり、
        灯は2つとも点く。その間もファンはONのままで、メーターは差し替えた25℃を表示しない"""
        _, lines, changes = run({"fixture.txt": fixture("OPEN"), "can_fault.txt": flip(4, 8100, 14000)})
        self.assertEqual([(1, 1, 1), (4, 1, 0), (9, 1, 1), (15, 1, 0)], changes)
        self.assertIn("[CAN] FaultStatus link lost", lines)
        self.assertIn("[FAN] FaultStatus link lost", lines)
        self.assertNotIn("[FAN] Fan OFF", lines)
        after_confirm = lines[lines.index("[FAN] Fan ON (temp sensor fault)"):]
        self.assertFalse([line for line in after_confirm if line.endswith("temp=25")])


if __name__ == "__main__":
    unittest.main()
