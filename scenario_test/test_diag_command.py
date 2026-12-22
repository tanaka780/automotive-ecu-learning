"""診断コマンド（docs/scenarios.md、点検用のコマンド`clear`）の結合テスト。

D3〜D6を確かめる。D6（エンジンがかかっている間はコマンドを受け付けない）は、受け付けるかを`main.c`で決めていて、
`test/test_cmd.c`の単体テストはそこを通らない（Day88で、受け付けるように書き換えても、どのテストも落ちなかった）。
D3〜D5は、消した結果が保存され、次の起動で読み込まれるところまで、プログラム全体で確かめる。
D1・D2はtest_power_cycle.pyのLinkRecordPowerCycleTestで確かめる。UDSの消去（0x14）はtest_uds_diag.pyで確かめる。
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

# 車速110（危険）と水温115℃（オーバーヒート）で始まり、5秒目に水温センサがショートする。
# 車速・水温センサの故障・オーバーヒートの3つの記録が付き、フリーズフレームの原因は車速になる
THREE_RECORDS_FIXTURE = "MODE=FIXED\nSPEED=110\nRPM=2000\nTEMP=115\nTEMP@5=SHORT\nIGNITION=ON\n"
RECORDS = {
    "Speed": "[DTC] Speed      ACTIVE   occurrences: 1",
    "RPM": "[DTC] RPM        NONE     occurrences: 0",
    "TempSensor": "[DTC] TempSensor ACTIVE   occurrences: 1",
    "Overheat": "[DTC] Overheat   ACTIVE   occurrences: 1",
}
CLEARED = {
    "Speed": "[DTC] Speed      NONE     occurrences: 0",
    "TempSensor": "[DTC] TempSensor NONE     occurrences: 0",
    "Overheat": "[DTC] Overheat   NONE     occurrences: 0",
}
FREEZE_FRAME = "[DTC] Freeze Frame (trigger: Speed) Speed:110 km/h RPM:2000 Temp:115 C"
NO_FREEZE_FRAME = "[DTC] Freeze Frame: not captured (no DTC occurred)"


def run_clear(command):
    """記録を3つ付ける → エンジンを切ったまま起動してcommandを入力する → もう一度起動する、を同じフォルダで行う。
    2回目の出力と、3回目に読み込まれた[DTC]の行を返す。commandがNoneなら何も入力しない（標準入力はEOF）"""
    stdin_text = None if command is None else command + "\n"
    with tempfile.TemporaryDirectory() as workdir:
        run_in_dir(workdir, {"fixture.txt": THREE_RECORDS_FIXTURE}, SENSOR_SIM_VIRTUAL)
        second = run_in_dir(workdir, {"fixture.txt": IGNITION_OFF_FIXTURE}, SENSOR_SIM_VIRTUAL, stdin_text)
        third = run_in_dir(workdir, {"fixture.txt": IGNITION_OFF_FIXTURE}, SENSOR_SIM_VIRTUAL)
    loaded = [line for line in third.stdout.splitlines() if line.startswith("[DTC]")]
    return second.stdout.splitlines(), loaded


def expected(cleared=(), freeze_frame=FREEZE_FRAME):
    """clearedに挙げた記録だけを消した[DTC]の行（車速→回転数→水温センサ→オーバーヒート→フリーズフレームの順）"""
    lines = [CLEARED[name] if name in cleared else line for name, line in RECORDS.items()]
    return lines + [freeze_frame]


class ClearTargetTest(unittest.TestCase):
    """エンジンを切ったまま`clear <センサ名>`や想定外の入力を与え、消えた記録（消えなかった記録）が保存され、
    次の起動で読み込まれる"""

    def test_records_before_clear(self):
        """前提：何も入力しなければ、3つの記録と、原因が車速のフリーズフレームが読み込まれる"""
        _, loaded = run_clear(None)
        self.assertEqual(expected(), loaded)

    def test_clear_temp_removes_both_temp_records(self):
        """D3：`clear temp`で、水温センサの故障とオーバーヒートの記録が2つとも消える。車速の記録とフリーズフレームは残る"""
        output, loaded = run_clear("clear temp")
        self.assertIn("[DTC] Cleared: Temp", output)
        self.assertEqual(expected(cleared=("TempSensor", "Overheat")), loaded)

    def test_clear_speed_also_resets_its_freeze_frame(self):
        """D4：`clear speed`で車速の記録だけが消え、原因が車速のフリーズフレームも合わせて消える"""
        output, loaded = run_clear("clear speed")
        self.assertIn("[DTC] Cleared: Speed", output)
        self.assertEqual(expected(cleared=("Speed",), freeze_frame=NO_FREEZE_FRAME), loaded)

    def test_clear_rpm_keeps_other_freeze_frame(self):
        """D4：`clear rpm`では、原因が車速のフリーズフレームは消えず、ほかの記録も変わらない"""
        output, loaded = run_clear("clear rpm")
        self.assertIn("[DTC] Cleared: RPM", output)
        self.assertEqual(expected(), loaded)

    def test_unexpected_input_changes_nothing(self):
        """D5：不正なセンサ名・余分なトークン・空の入力・知らないコマンドでは、記録は変わらない"""
        for command, message in (("clear xyz", "[CMD] Unknown target for clear (use speed/rpm/temp)"),
                                 ("clear speed rpm", "[CMD] Unknown command"),
                                 ("", None),
                                 ("hello", "[CMD] Unknown command")):
            with self.subTest(command=command):
                output, loaded = run_clear(command)
                if message is not None:
                    self.assertIn(message, output)
                self.assertFalse([line for line in output if "Cleared" in line])
                self.assertEqual(expected(), loaded)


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
