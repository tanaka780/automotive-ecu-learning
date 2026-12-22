"""冷却ファン制御・水温センサ故障時の冷却ファン制御（docs/scenarios.md）と、通信故障のうちファン制御ECUの動き（C4・C6）の結合テスト。

fixture.txtのTEMP@N行で実行の途中に水温を変え、sensor_sim_virtual（時間を仮想化した検証用のビルド）を
外から実行して期待結果と照合する。`make scenario`で実行する。仮想時間版はタスクが常に周期ちょうどに動き、
同じ入力なら出力が毎回同じになるので、「何秒目にファンがON/OFFするか」まで照合できる。
実時間のsensor_simでは、タスクの遅れで切り替わるサンプルがずれることがあり、秒単位の照合には使えない。

水温センサの確定の瞬間にファンが一瞬OFFになる誤り（Day58で修正）は、タスクの開始がずれたときにしか
起きないため、このテストでは見張れない。test/test_fan_ecu.cの単体テストが見張る。
復帰の瞬間の誤り（同じくDay58で修正）は、ずれが無い並びでも起きるので、FanSensorFaultTestで見張る。
"""
import os
import sys
import unittest

# リポジトリ直下からモジュール名で実行した場合（python3 -m unittest scenario_test.test_xxx）も
# sensor_sim_runnerが見つかるよう、このフォルダをimportの検索先に加える
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sensor_sim_runner import SENSOR_SIM_VIRTUAL, run_sensor_sim

# 70℃ → 4秒目95（ON閾値ちょうど） → 93・91（閾値の間） → 7秒目90（OFF閾値ちょうど） → 94（閾値の間） → 9秒目95。
# 危険（110℃超）の警告や記録が混ざらないよう、110℃以下だけを使う
HYSTERESIS_FIXTURE = (
    "MODE=FIXED\nSPEED=50\nRPM=2000\nTEMP=70\n"
    "TEMP@4=95\nTEMP@5=93\nTEMP@6=91\nTEMP@7=90\nTEMP@8=94\nTEMP@9=95\n"
    "IGNITION=ON\n"
)

# 100℃でファンが回っている → 3秒目に断線（値域外）して5秒目に故障確定 → 10秒目から93℃（閾値の間・正常範囲）で
# 12秒目に復帰 → 14秒目から85℃（OFF閾値以下）
SENSOR_FAULT_FIXTURE = (
    "MODE=FIXED\nSPEED=50\nRPM=2000\nTEMP=100\n"
    "TEMP@3=OPEN\nTEMP@10=93\nTEMP@14=85\n"
    "IGNITION=ON\n"
)


def split_samples(lines):
    """標準出力の行を、"[Sample NN]"ごとに{サンプル番号: その間に出た行のリスト}へ分ける。

    "--- Stats"以降（サンプルループ終了後の出力）はどのサンプルにも含めない。
    test_fault_occurrence.pyにも同じ関数がある（使うのが2か所のうちは、それぞれに置く）。
    """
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


def fan_events(samples):
    """ファン出力が変わった行（"[FAN] Fan ON (...)"/"[FAN] Fan OFF"）を{サンプル番号: 行}で返す。"""
    events = {}
    for number, lines in samples.items():
        for line in lines:
            if line.startswith("[FAN] Fan "):
                events[number] = line
    return events


def meter_value(samples, number, message, key):
    """number秒目のメーター表示（"[METER] message[...] ... key=値"）から、keyの値を返す。無ければNone。"""
    for line in samples[number]:
        if line.startswith("[METER] " + message + "["):
            for item in line.split():
                if item.startswith(key + "="):
                    value = item[len(key) + 1:]
                    # 水温センサの故障中、メーターは水温を"--"と表示する（Phase27）。その場合は文字のまま返す
                    return int(value) if value.isdigit() else value
    return None


class FanHysteresisTest(unittest.TestCase):
    """N6・H1・H2・H3・H4：冷却ファン制御：水温の上下に対し、ON閾値でON・閾値の間は保持・OFF閾値でOFFになる。"""

    @classmethod
    def setUpClass(cls):
        cls.result = run_sensor_sim({"fixture.txt": HYSTERESIS_FIXTURE}, SENSOR_SIM_VIRTUAL)
        cls.lines = cls.result.stdout.splitlines()
        cls.samples = split_samples(cls.lines)
        cls.events = fan_events(cls.samples)

    def test_runs_to_the_end(self):
        """前提：20サンプル最後まで実行され、終了コードは0"""
        self.assertEqual(0, self.result.returncode)
        self.assertEqual(list(range(1, 21)), sorted(self.samples))

    def test_temperature_follows_fixture(self):
        """前提：TEMP@N行どおりに、ファン制御ECUへ届く水温が変わる"""
        expected = [70, 70, 70, 95, 93, 91, 90, 94] + [95] * 12
        actual = [meter_value(self.samples, n, "EngineStatus", "temp") for n in range(1, 21)]
        self.assertEqual(expected, actual)

    def test_fan_switches_only_at_thresholds(self):
        """ON閾値(95)の4秒目でON、OFF閾値(90)の7秒目でOFF、再びON閾値の9秒目でON。それ以外では切り替わらない"""
        self.assertEqual({4: "[FAN] Fan ON (temp)", 7: "[FAN] Fan OFF", 9: "[FAN] Fan ON (temp)"}, self.events)

    def test_meter_shows_fan_state_one_sample_later(self):
        """ファン状態がメーターECUに届き、表示される（ファン状態の送信は1000ms周期のため、1秒遅れで届く）"""
        expected = [0, 0, 0, 0, 1, 1, 1, 0, 0] + [1] * 11
        actual = [meter_value(self.samples, n, "FanStatus", "fan") for n in range(1, 21)]
        self.assertEqual(expected, actual)

    def test_no_sensor_fault(self):
        """前提：値域内の値だけなので水温センサの故障判定は出ず、通信の途絶も記録されない"""
        self.assertFalse([line for line in self.lines if line.startswith("[FAULT]")])
        for line in self.lines:
            if line.startswith("[FAN-DTC]") or line.startswith("[CAN-DTC]"):
                self.assertIn("NONE", line)


class FanSensorFaultTest(unittest.TestCase):
    """H4・T1・T2・T4・T5・F10（水温だけ）：水温センサ故障時の冷却ファン制御：確定中も復帰後もファンを止めず、水温が下がってからOFFにする。"""

    @classmethod
    def setUpClass(cls):
        cls.result = run_sensor_sim({"fixture.txt": SENSOR_FAULT_FIXTURE}, SENSOR_SIM_VIRTUAL)
        cls.lines = cls.result.stdout.splitlines()
        cls.samples = split_samples(cls.lines)
        cls.events = fan_events(cls.samples)

    def test_runs_to_the_end(self):
        """前提：20サンプル最後まで実行され、終了コードは0"""
        self.assertEqual(0, self.result.returncode)
        self.assertEqual(list(range(1, 21)), sorted(self.samples))

    def test_degraded_and_recovered(self):
        """前提：断線（値域外）が3回続いた5秒目に確定し、値域内の93℃が3回続いた12秒目に復帰する"""
        self.assertIn("[FAULT] Degraded: Temp", self.samples[5])
        self.assertIn("[FAULT] Recovered: Temp", self.samples[12])

    def test_meter_hides_temperature_while_degraded(self):
        """確定中（5〜11秒目）は、ゲージデータの水温がフェイルセーフ値(25)に差し替わるため、
        メーターは水温を「--」と表示する（Phase27）。確定前の3・4秒目にメーターへ届く水温は、
        断線の値(0)ではなく、直前の100℃のまま"""
        expected = [100] * 4 + ["--"] * 7 + [93] * 2 + [85] * 7
        actual = [meter_value(self.samples, n, "EngineStatus", "temp") for n in range(1, 21)]
        self.assertEqual(expected, actual)

    def test_open_value_not_used_in_stats(self):
        """確定前の3・4秒目の断線の値(0)は統計に入らず、直前の100℃として数える（Phase27）。
        100が4回・25が7回・93が2回・85が7回で、最小25・最大100・平均67"""
        self.assertIn("Temp : min= 25  max=100  avg= 67 C", self.lines)

    def test_temp_fault_bit_follows_degraded_and_recovered(self):
        """ファン制御ECUへ届く警告灯データの水温ビットは、確定した5サンプル目から1になり、
        復帰した12サンプル目から0に戻る（どのサンプルも、その秒に届いたビットはすべて同じ値）。
        回復で0に戻ることは、ファンが14サンプル目に止まることでも間接的に分かるが、
        ファンの判断に頼らず、main.cが送る中身を直接確かめるために置く"""
        expected = [0] * 4 + [1] * 7 + [0] * 9
        actual = []
        for n in range(1, 21):
            bits = {line.split("temp=")[1].split()[0] for line in self.samples[n]
                    if line.startswith("[METER] FaultStatus[")}
            actual.append(int(bits.pop()) if len(bits) == 1 else bits)
        self.assertEqual(expected, actual)

    def test_fan_not_turned_off_by_substituted_temperature(self):
        """1秒目に100℃でONになり、断線中も確定中も、閾値の間の93℃で復帰した後もOFFにしない。
        OFFになるのは、OFF閾値以下の85℃になった14秒目だけ"""
        self.assertEqual({1: "[FAN] Fan ON (temp)", 14: "[FAN] Fan OFF"}, self.events)

    def test_meter_shows_fan_on_until_temperature_drops(self):
        """メーターECUには、2〜14秒目はON、15秒目からOFFが届く（1秒遅れ）"""
        expected = [0] + [1] * 13 + [0] * 6
        actual = [meter_value(self.samples, n, "FanStatus", "fan") for n in range(1, 21)]
        self.assertEqual(expected, actual)

    def test_no_link_lost(self):
        """前提：通信の途絶は記録されない（メーターの表示が、途絶中の古い値ではなく届いた値であること）"""
        for line in self.lines:
            if line.startswith("[FAN-DTC]") or line.startswith("[CAN-DTC]"):
                self.assertIn("NONE", line)


# 97℃（ファンON閾値以上・注意の閾値以下）のまま、5秒目にエンジンを切り、8秒目にかけ直す（IGNITION@N行）
ENGINE_RESTART_FIXTURE = (
    "MODE=FIXED\nSPEED=50\nRPM=2000\nTEMP=97\n"
    "IGNITION=ON\nIGNITION@5=OFF\nIGNITION@8=ON\n"
)


class EngineRestartTest(unittest.TestCase):
    """エンジンを切っている間は何もせず、かけ直すとファン係は判断をやり直す。"""

    @classmethod
    def setUpClass(cls):
        cls.result = run_sensor_sim({"fixture.txt": ENGINE_RESTART_FIXTURE}, SENSOR_SIM_VIRTUAL)
        cls.lines = cls.result.stdout.splitlines()
        cls.samples = split_samples(cls.lines)
        cls.events = fan_events(cls.samples)

    def test_runs_to_the_end(self):
        """前提：20サンプル最後まで実行され、終了コードは0"""
        self.assertEqual(0, self.result.returncode)
        self.assertEqual(list(range(1, 21)), sorted(self.samples))

    def test_ignition_switches_at_given_samples(self):
        """IGNITION@N行どおりに、5〜7秒目だけエンジンが切れる"""
        expected = ["ON"] * 4 + ["OFF"] * 3 + ["ON"] * 13
        actual = ["ON" if "[IGN] ON" in self.samples[n] else "OFF" for n in range(1, 21)]
        self.assertEqual(expected, actual)

    def test_nothing_happens_while_engine_off(self):
        """エンジンを切っている間は、メーターの表示もファンの判断も出ない"""
        for n in (5, 6, 7):
            self.assertFalse([l for l in self.samples[n] if l.startswith("[METER]") or l.startswith("[FAN]")])

    def test_fan_decides_again_after_restart(self):
        """1秒目にONになり、かけ直した8秒目にも判断をやり直してONになる
        （エンジンを切ったときに止まるのはログを出さないので、[FAN] Fan OFFの行は出ない）"""
        self.assertEqual({1: "[FAN] Fan ON (temp)", 8: "[FAN] Fan ON (temp)"}, self.events)

    def test_meter_shows_off_right_after_restart(self):
        """かけ直した直後の8秒目は、判断をやり直したばかりなのでメーターにはOFFが届き、9秒目からON"""
        expected = [0, 1, 1, 1, None, None, None, 0] + [1] * 12
        actual = [meter_value(self.samples, n, "FanStatus", "fan") for n in range(1, 21)]
        self.assertEqual(expected, actual)

    def test_no_link_lost(self):
        """前提：エンジンを切っている間に連絡が届かなくても、通信の途絶としては記録しない"""
        for line in self.lines:
            if line.startswith("[FAN-DTC]") or line.startswith("[CAN-DTC]"):
                self.assertIn("NONE", line)


# 最初から断線（値域外）→ 3秒目に故障確定 → 8秒目に100℃（ON閾値以上）で直り10秒目に復帰
START_OPEN_FIXTURE = (
    "MODE=FIXED\nSPEED=50\nRPM=2000\nTEMP=OPEN\n"
    "TEMP@8=100\n"
    "IGNITION=ON\n"
)


class FanHoldAfterSensorFaultTest(unittest.TestCase):
    """H4・T1・T3・T6：故障の前の要求がOFFのまま故障し、高温で直る場合も、復帰の瞬間にファンを止めない（Phase27）。
    水温センサの確定異常の解除は、解除後の水温より先に届く。使える水温が決まるまではONを保つ"""

    @classmethod
    def setUpClass(cls):
        cls.result = run_sensor_sim({"fixture.txt": START_OPEN_FIXTURE}, SENSOR_SIM_VIRTUAL)
        cls.lines = cls.result.stdout.splitlines()
        cls.samples = split_samples(cls.lines)
        cls.events = fan_events(cls.samples)

    def test_runs_to_the_end(self):
        """前提：20サンプル最後まで実行され、終了コードは0"""
        self.assertEqual(0, self.result.returncode)
        self.assertEqual(list(range(1, 21)), sorted(self.samples))

    def test_degraded_and_recovered(self):
        """前提：断線が3回続いた3秒目に確定し、値域内の100℃が3回続いた10秒目に復帰する"""
        self.assertIn("[FAULT] Degraded: Temp", self.samples[3])
        self.assertIn("[FAULT] Recovered: Temp", self.samples[10])

    def test_fan_not_stopped_at_recovery(self):
        """ファンは3秒目に水温センサの故障でONになり、最後まで一度も止まらない
        （復帰の10秒目に、故障の前の要求(OFF)で止めない）"""
        self.assertEqual({3: "[FAN] Fan ON (temp sensor fault)"}, self.events)

    def test_meter_shows_fan_on_after_fault(self):
        """メーターには、1・2秒目はOFF、ONになった3秒目から最後までONが届き、復帰の10秒目もOFFにならない
        （仮想時間版では、確定の秒に警告灯データを受けてファンの出力を決めた後でファン状態を送るので、同じ秒に届く。
        実時間版では、タスクの遅れが周期ごとに積み重なり（timer_is_dueは実行した時刻から次の周期を数える）、
        200ms周期の警告灯データの受信がファン状態の送信より後になるため、4回動かしたところ、どれも4秒目に届いた）"""
        expected = [0] * 2 + [1] * 18
        actual = [meter_value(self.samples, n, "FanStatus", "fan") for n in range(1, 21)]
        self.assertEqual(expected, actual)


# 警告灯データ（確定異常のビット）の送信だけを2.5〜12.5秒目に止める。4秒目に途絶、14秒目に回復する。
# ゲージデータ（水温の値）は届き続ける。test_fault_occurrence.pyのDROP_FAULT_STATUSと同じ
DROP_FAULT_STATUS = "MODE=DROP\nTARGET=FAULT_STATUS\nSTART_MS=2500\nEND_MS=12500\n"
FLAT_70_FIXTURE = "MODE=FIXED\nSPEED=50\nRPM=2000\nTEMP=70\nIGNITION=ON\n"
# 途絶前は70℃（要求はOFF）。途絶中の6秒目に100℃（ON閾値以上）、10秒目に92℃（閾値の間）になり、92℃のまま回復する
RISE_DURING_LOSS_FIXTURE = "MODE=FIXED\nSPEED=50\nRPM=2000\nTEMP=70\nTEMP@6=100\nTEMP@10=92\nIGNITION=ON\n"


class FanFaultStatusLostTest(unittest.TestCase):
    """C4・C6：通信故障のファン制御ECU：警告灯データだけが途絶してもファンをONにし、途絶中に届いた水温は判断に使わない。
    ゲージデータも止まる条件はtest_engine_stall_and_corruption.pyのEngineStallTestにあるが、
    そこではゲージデータの途絶だけでもONになるため、警告灯データの途絶を見ていなくても通ってしまう（Day88）"""

    @classmethod
    def setUpClass(cls):
        cls.flat = run_sensor_sim({"fixture.txt": FLAT_70_FIXTURE, "can_fault.txt": DROP_FAULT_STATUS},
                                  SENSOR_SIM_VIRTUAL)
        cls.rise = run_sensor_sim({"fixture.txt": RISE_DURING_LOSS_FIXTURE, "can_fault.txt": DROP_FAULT_STATUS},
                                  SENSOR_SIM_VIRTUAL)

    def test_loss_and_recovery_samples(self):
        """前提：2つとも4サンプル目に途絶、14サンプル目に回復する"""
        for result in (self.flat, self.rise):
            self.assertEqual(0, result.returncode)
            samples = split_samples(result.stdout.splitlines())
            self.assertIn("[CAN] FaultStatus link lost", samples[4])
            self.assertIn("[CAN] FaultStatus link recovered", samples[14])

    def test_on_while_fault_status_lost(self):
        """C4：警告灯データだけの途絶が確定した4秒目にON、回復した14秒目に通常の判断（70℃なのでOFF）に戻る"""
        events = fan_events(split_samples(self.flat.stdout.splitlines()))
        self.assertEqual({4: "[FAN] Fan ON (link lost)", 14: "[FAN] Fan OFF"}, events)

    def test_temp_received_during_loss_not_used(self):
        """C6：途絶中に届いた100℃で要求をONに変えないので、回復後は途絶前の要求（OFF）の続きから判断し、
        閾値の間の92℃ではOFFになる。途絶中の水温で判断を更新すると、92℃ではONを保ち続ける"""
        events = fan_events(split_samples(self.rise.stdout.splitlines()))
        self.assertEqual({4: "[FAN] Fan ON (link lost)", 14: "[FAN] Fan OFF"}, events)


if __name__ == "__main__":
    unittest.main()
