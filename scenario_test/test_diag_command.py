"""診断コマンド（docs/scenarios.md、点検用のコマンド`clear`）の結合テスト。

今はD6（エンジンがかかっている間はコマンドを受け付けない）だけを確かめる。受け付けるかを決めているのは`main.c`で、
`test/test_cmd.c`の単体テストはそこを通らないため（Day88で、受け付けるように書き換えても、どのテストも落ちなかった）。
D1〜D5は、今は`test/test_cmd.c`の単体テストだけで確かめている（D1・D2の一部はtest_power_cycle.py）。
UDSの消去（0x14）はtest_uds_diag.pyで確かめる。
"""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sensor_sim_runner import SENSOR_SIM_VIRTUAL, run_in_dir

# 車速110（危険）のままエンジンがかかり続け、車速の記録が1回付いた状態で終わる
SPEED_FAULT_ON_FIXTURE = "MODE=FIXED\nSPEED=110\nRPM=2000\nTEMP=70\nIGNITION=ON\n"
# 2回目はエンジンを切ったまま起動し、1回目に保存した記録を読み込んで表示するだけ
IGNITION_OFF_FIXTURE = "MODE=FIXED\nSPEED=50\nRPM=2000\nTEMP=70\nIGNITION=OFF\n"
SPEED_RECORD = "[DTC] Speed      ACTIVE   occurrences: 1"


class ClearRejectedWhileIgnitionOnTest(unittest.TestCase):
    """D6：エンジンがかかったまま終わった実行に`clear`を入力しても、受け付けず、記録は消えない"""

    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as workdir:
            cls.first = run_in_dir(workdir, {"fixture.txt": SPEED_FAULT_ON_FIXTURE}, SENSOR_SIM_VIRTUAL,
                                   stdin_text="clear\n")
            cls.second = run_in_dir(workdir, {"fixture.txt": IGNITION_OFF_FIXTURE}, SENSOR_SIM_VIRTUAL)

    def test_record_exists_before_clear(self):
        """前提：1回目の終わりに、車速の記録が1回付いている"""
        self.assertEqual(0, self.first.returncode)
        self.assertIn(SPEED_RECORD, self.first.stdout.splitlines())

    def test_not_accepted(self):
        """D6：`[CMD] Not accepted (ignition ON)`が表示され、入力を求めず、消去もしない"""
        lines = self.first.stdout.splitlines()
        self.assertIn("[CMD] Not accepted (ignition ON)", lines)
        self.assertFalse([line for line in lines if line.startswith("Enter command")])
        self.assertFalse([line for line in lines if "Cleared" in line])

    def test_record_kept_after_restart(self):
        """D6：起動し直しても、1回目の記録がそのまま読み込まれる（保存した記録も消えていない）"""
        self.assertEqual(0, self.second.returncode)
        lines = self.second.stdout.splitlines()
        self.assertIn("[PERSIST] Loaded saved DTC data", lines)
        self.assertIn(SPEED_RECORD, lines)


if __name__ == "__main__":
    unittest.main()
