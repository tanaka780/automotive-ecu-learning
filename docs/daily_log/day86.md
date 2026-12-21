# Day86

## 実施内容

- 正常走行・故障発生・通信故障の期待結果25項目に番号（N1〜N6・F1〜F10・C1〜C9）を付け、それぞれをシナリオ検証と単体テストのどれが確かめているか突き合わせた
- N4の期待結果の`[METER] FaultStatus[OK]`の行に`overheat=0`を足し、今の表示に合わせた（番号を付けるための書き換えではなく、Phase27の書き漏れ）

## 確認内容

- 25項目のそれぞれが、シナリオ検証（`scenario_test/`）で確かめられているか。無ければ単体テスト（`test/`）で確かめられているか
- どのテストでも確かめていない項目があるか

## 実行結果

| シナリオ | 項目 | シナリオ検証で確かめている | 一部だけ | 単体テストだけ | どこにも無い |
| --- | --- | --- | --- | --- | --- |
| 正常走行 | 6 | 2 | 1 | 3 | 0 |
| 故障発生 | 10 | 9 | 1 | 0 | 0 |
| 通信故障 | 9 | 3 | 6 | 0 | 0 |

「一部だけ」は、項目の一部はシナリオ検証にあり、残りは単体テストだけか、どこにも無いもの。

項目ごとの対応（シナリオ検証はファイルとクラス、単体テストはファイル）

| 番号 | シナリオ検証 | シナリオ検証に無い部分と、それを確かめている単体テスト |
| --- | --- | --- |
| N1 状態は常にNORMAL | ― | `test_diag.c` |
| N2 警告ログは出ない | ― | `test_alert.c` |
| N3 DTCは0のまま | ― | `test_dtc_status.c` |
| N4 メーターの表示 | `test_fault_occurrence.py` FaultStatusLostMeterTest・SingleSensorFaultTest | 異常の無い実行で最後まで照合するものは無い。どちらも故障を起こす条件の、故障の前のサンプルで見ている |
| N5 警告灯は確認の3秒だけ | `test_meter_lamps.py` MeterLampsTest（L1・L2・L8） | ― |
| N6 ON閾値未満ならファンOFF | `test_fan_control.py` FanHysteresisTest | ― |
| F1〜F3・F5 | `test_fault_occurrence.py` SingleSensorFaultTest | ― |
| F4 水温の2つの記録 | `test_fault_occurrence.py` OverheatThenSensorFaultTest | ― |
| F6 複数センサ | `test_fault_occurrence.py` MultiSensorFaultTest | ― |
| F7 Degradedと差し替え | `test_fault_occurrence.py` SingleSensorFaultTest・MultiSensorFaultTest・RpmSensorFaultTest | ― |
| F8 水温はDegradedにしない | `test_fault_occurrence.py` TempOverheatTest | ― |
| F9 Degraded中のメーター | `test_fault_occurrence.py` SingleSensorFaultTest・RpmSensorFaultTest | ― |
| F10 Recovered | 水温だけ：`test_fan_control.py` FanSensorFaultTest、`test_fault_occurrence.py` OverheatThenSensorFaultTest | 車速・回転数の復帰と、WARNING止まりでは復帰しないこと：`test_faultmgr.c` |
| C1・C2 途絶・復帰のログ | `test_fault_occurrence.py` FaultStatusLostMeterTest、`test_power_cycle.py` InRunRestartLinkTest・LinkRecordPowerCycleTest、`test_engine_stall_and_corruption.py` FaultStatusCorruptionTest | ゲージデータの値域外（`MODE=CORRUPT`）：`test_can.c` |
| C3 途絶の記録 | `test_power_cycle.py` InRunRestartLinkTest・LinkRecordPowerCycleTest | 途絶中のACTIVE：`test_can_diag.c`（シナリオ検証はHISTORYとNONEだけ） |
| C4 ファンの強制ON | `test_engine_stall_and_corruption.py` EngineStallTest | ゲージデータだけの途絶でON、回復後に水温の判断に戻ること：`test_fan_ecu.c` |
| C5 ファン状態の途絶 | `test_power_cycle.py` LinkRecordPowerCycleTest | ― |
| C6 途絶中の水温 | メーターの「--」：`test_fault_occurrence.py` FaultStatusLostMeterTest | ファン制御ECUが途絶中に届いた水温で判断を更新しないこと：どこにも無い。水温センサの確定異常の間に更新しないことは`test_fan_ecu.c`にあり、コードでは同じ分岐を通る |
| C7 かけ直し | `test_power_cycle.py` InRunRestartLinkTest | ― |
| C8 データ長・CRC | `test_engine_stall_and_corruption.py` FaultStatusCorruptionTest | データ長の違い：`test_can.c`（反転ではデータ長は変わらない） |
| C9 判断の停止 | `test_engine_stall_and_corruption.py` EngineStallTest | ― |

- 正常走行には、そのシナリオを確かめるシナリオ検証が無かった。異常の無い値で動かす実行はほかのテストの中にあるが、照合しているのはファンの切り替わりや灯や途絶で、N1〜N3は見ていない
- 突き合わせの途中で、N4の期待結果の`[METER] FaultStatus[OK]`の行が、オーバーヒートのビット（Phase27）を足す前の書き方のまま（`overheat=0`が無い）だと気づいた。テストは`overheat=0`付きで照合している
- F10の車速・回転数は、backlogに書いてあった分かっている穴のとおりだった

## 判定

- どのテストでも確かめていない部分は2つあった。N4の、異常の無い実行で最後まで表示を照合すること（メーターの表示の単体テストが無いので、シナリオ検証に無い分がそのまま残った）と、C6の、ファン制御ECUが途絶中に届いた水温を使わないこと
- ほかの「一部だけ」の項目（C1・C3・C4・C8・F10）は、シナリオ検証に無い分を単体テストで確かめていた。F10は予想どおりで、新しく見つかった穴ではない
- 3つのシナリオの中では正常走行がいちばん弱く、6項目のうちシナリオ検証で確かめているのは2つだけだった

## 今回の設計方針

- 対応の書き方の候補（別のファイルの表・テストのコメントに番号・scenarios.mdの項目の後ろ）は、どれも事実の上の欠点は無く、一目で見られるか・テストと一緒に直せるか・1か所で読めるかのどれを取るかで順位が入れ替わった。決める材料が足りないのは、電源再投入（3〜5回続けて起動する）やUDS（要求と応答の組）のような、確かめ方の形が違うシナリオをまだ見ていないこと。そろうまでの突き合わせは日報の表に残す
- 番号は、L1〜L8と同じく期待結果の文の頭に付け、文そのものは変えない
- 見つかった穴は、11のシナリオを突き合わせ終えてから埋める。途中でテストを足すと、それまでの表が古くなる

## 次回やること

- 冷却ファン制御・水温センサ故障時の冷却ファン制御・オーバーヒートの期待結果に番号を付け、テストと突き合わせる
