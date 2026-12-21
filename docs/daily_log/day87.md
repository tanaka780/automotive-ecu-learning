# Day87

## 実施内容

- 残りのシナリオの頭文字（H・T・O・D・U・P・S）を決めた
- 冷却ファン制御・水温センサ故障時の冷却ファン制御・オーバーヒート・診断コマンド・整備工場での診断（UDS）・電源再投入・設定ファイル異常時のフェイルセーフの期待結果40項目に番号（H1〜H4・T1〜T7・O1〜O4・D1〜D6・U1〜U5・P1〜P9・S1〜S5）を付け、それぞれをシナリオ検証と単体テストのどれが確かめているか突き合わせた。これで11のシナリオがすべてそろった
- 診断コマンド・UDS・電源再投入・設定ファイル異常時のフェイルセーフの25項目について、過去の日報に、コードをわざと壊してテストが落ちるかを確かめた記録があるか探した

## 確認内容

- 40項目のそれぞれが、シナリオ検証（`scenario_test/`）で確かめられているか。無ければ単体テスト（`test/`）で確かめられているか
- どのテストでも確かめていない項目があるか
- D・U・P・Sの各項目に、わざと壊して確かめた記録があるか

## 実行結果

| シナリオ | 項目 | シナリオ検証で確かめている | 一部だけ | 単体テストだけ | どこにも無い |
| --- | --- | --- | --- | --- | --- |
| 冷却ファン制御 | 4 | 4 | 0 | 0 | 0 |
| 水温センサ故障時の冷却ファン制御 | 7 | 7 | 0 | 0 | 0 |
| オーバーヒート | 4 | 4 | 0 | 0 | 0 |
| 診断コマンド | 6 | 0 | 2 | 3 | 1 |
| 整備工場での診断（UDS） | 5 | 5 | 0 | 0 | 0 |
| 電源再投入 | 9 | 9 | 0 | 0 | 0 |
| 設定ファイル異常時のフェイルセーフ | 5 | 5 | 0 | 0 | 0 |

項目ごとの対応（シナリオ検証はファイルとクラス、単体テストはファイル）

| 番号 | シナリオ検証 | シナリオ検証に無い部分と、それを確かめている単体テスト |
| --- | --- | --- |
| H1〜H3 ON・保持・OFF | `test_fan_control.py` FanHysteresisTest（95℃ちょうどでON、93・91℃は保持、90℃ちょうどでOFF） | ― |
| H4 メーターの表示 | `test_fan_control.py` FanHysteresisTest・FanSensorFaultTest・FanHoldAfterSensorFaultTest | ― |
| T1 確定異常でON | `test_fan_control.py` FanHoldAfterSensorFaultTest（OFFから`(temp sensor fault)`でON）・FanSensorFaultTest（差し替えた25℃でOFFにしない） | ― |
| T2 復帰後は水温で判断 | `test_fan_control.py` FanSensorFaultTest（復帰後の85℃でOFF） | ― |
| T3 復帰の直後も止めない | `test_fan_control.py` FanHoldAfterSensorFaultTest | ― |
| T4 確定前は直前の水温 | 直前の値：`test_fan_control.py` FanSensorFaultTest。まだ無いときの常温：`test_fault_occurrence.py` MultiSensorFaultTest | ― |
| T5 確定中は「--」 | `test_fan_control.py` FanSensorFaultTest、`test_fault_occurrence.py` OverheatThenSensorFaultTest | ― |
| T6 高温のままでも復帰 | `test_fan_control.py` FanHoldAfterSensorFaultTest（100℃）、`test_fault_occurrence.py` OverheatThenSensorFaultTest（115℃） | ― |
| T7 高温の通知を続ける | `test_fault_occurrence.py` OverheatThenSensorFaultTest | ― |
| O1 差し替えない・警告とDTC | `test_fault_occurrence.py` TempOverheatTest | ― |
| O2 水温でON | `test_fault_occurrence.py` TempOverheatTest | ― |
| O3 高温の通知と表示 | `test_fault_occurrence.py` TempOverheatTest（`overheat=1`）、灯は`test_meter_lamps.py` MeterLampsTest（L4） | ― |
| O4 切る閾値で解除・上下しても続ける | `test_fault_occurrence.py` OverheatClearsTest・OverheatHoverTest | ― |
| D1 全部消す | `test_power_cycle.py` LinkRecordPowerCycleTest（`[DTC] Cleared`の行だけ） | 記録とフリーズフレームが消えること：`test_cmd.c`。シナリオ検証では、消す前のエンジン監視ECUの記録が0件なので、消えたかを見分けられない |
| D2 途絶の記録も消す | `test_power_cycle.py` LinkRecordPowerCycleTest（メーターECU役の記録） | ファン制御ECU役の記録が消えること：`test_cmd.c`。シナリオ検証では、ファン制御ECU役の記録が最初から0件 |
| D3 水温は2つとも消す | ― | `test_cmd.c` |
| D4 センサを指定して消す | ― | `test_cmd.c` |
| D5 想定外の入力 | ― | `test_cmd.c` |
| D6 ONの間は受け付けない | ― | どこにも無い。受け付けるかを決めているのは`main.c`で、`test_cmd.c`は通らない。シナリオ検証の多くはONのまま終わるので`[CMD] Not accepted (ignition ON)`の行は出ているが、どれも照合していない |
| U1 異常中の件数 | `test_uds_diag.py` UdsReadAndClearTest | ― |
| U2 収まった後の件数 | `test_uds_diag.py` UdsReadAndClearTest | ― |
| U3 消去と保存 | `test_uds_diag.py` UdsReadAndClearTest | ― |
| U4 否定応答 | `test_uds_diag.py` UdsNegativeResponseTest | ― |
| U5 OFFの間は応答しない | `test_uds_diag.py` UdsIgnitionOffTest | ― |
| P1 記録の引き継ぎ | `test_power_cycle.py` PowerCycleTest | ― |
| P2 前回状態のリセット | `test_power_cycle.py` PowerCycleTest（P3の結果から。前回状態はログに出ない） | ― |
| P3 もう1回数える | `test_power_cycle.py` PowerCycleTest | ― |
| P4 途中でかけ直す | `test_power_cycle.py` InRunRestartTest | ― |
| P5 フリーズフレーム | `test_power_cycle.py` PowerCycleTest | ― |
| P6 ファイルが無い | `test_power_cycle.py` PowerCycleTest | ― |
| P7 前の形のファイル | `test_power_cycle.py` OldFormatSaveFileTest | ― |
| P8 起動時自己診断 | `test_power_cycle.py` PowerCycleTest・OldFormatSaveFileTest、`test_config_failsafe.py` NoConfigWithSavedDtcTest・BrokenConfigTest | ― |
| P9 途絶の記録 | `test_power_cycle.py` LinkRecordPowerCycleTest | ― |
| S1・S3 閾値・最後まで動く | `test_config_failsafe.py` NoConfigFirstBootTest・BrokenConfigTest | ― |
| S2 ログレベル | `test_config_failsafe.py` NoConfigFirstBootTest（INFOの`[PERSIST] Saved DTC data`が出る） | ― |
| S4 ファイルが無い | `test_config_failsafe.py` NoConfigFirstBootTest | ― |
| S5 中身が壊れている | `test_config_failsafe.py` BrokenConfigTest | ― |

- 診断コマンドには、そのシナリオを確かめるシナリオ検証が無かった。`clear`を入力するシナリオ検証は、通信の途絶の記録を引き継ぐ`LinkRecordPowerCycleTest`の中の1回だけ
- `test_uds_diag.py`の説明は「docs/scenarios.mdの診断コマンド」と書いてあるが、照合しているのはUDSのシナリオ
- T4の後半・T7・O1〜O4は、故障発生のファイル（`test_fault_occurrence.py`）にだけあった（T5・T6は両方のファイル）。ファイルの名前からは、ファンとオーバーヒートのテストだと分からない
- P8は、4通り（`dtc_data.txt`が無い・前の形・`config.txt`が無い・中身が壊れている）が2つのファイルに分かれていた。`dtc_data.txt`が壊れている場合は、前の形のファイルで確かめている
- T2はF10の水温の分、O1はF8、T5はF9と同じクラスで確かめている
- 期待結果に書いていないことまで照合しているものがあった。H4は、ファン状態が1秒遅れて届くこと（送信が1000ms周期のため）。H2は、OFFの後の閾値の間（94℃）でOFFを保つこと

過去の日報にあった、わざと壊して確かめた記録（D・U・P・S）

| 項目 | 記録 |
| --- | --- |
| D2 | Day65：メーターを消さない・ファンの記録を2回渡す・保存を点検コマンドの前に移す・`clear speed`でも消す → 4つとも落ちた |
| U1・U2 | Day69：bit5をHISTORYのときだけ立てる・状態区分を見ずに立てない → 単体が落ちた。Day70：bit5の誤りは、シナリオ検証も直した後に落ちた |
| U3 | Day69・70：消去の要求で記録を消さない → 単体・シナリオ検証とも落ちた |
| U4 | Day69：FFFFFF以外の消去も受け付ける・サブファンクションより先に長さを見る → 単体が落ちた |
| U5 | Day69・70：イグニッションを見ない → 単体・シナリオ検証とも落ちた |
| P1 | Day53：保存しない → 6件FAIL。Day65：回数と状態区分の並びを入れ替える → 単体が落ちた |
| P2・P3 | Day53：前回状態をCRITICALで読み込む → 1件FAIL |
| P4 | Day60：`main.c`で切り替えを呼ばない → 4件FAIL。Day65：故障の判断を戻さないなど4つ → シナリオ検証が落ちた |
| P5 | Day53：フリーズフレームを毎回上書きする → 1件FAIL |
| P7 | Day65：値が5個でも読む → 単体が落ちた |
| P8・S4 | Day53：自己診断の判定から`config_ok`を外す → 1件FAIL |
| P9 | Day65：メーターの記録を読まない・ファンの記録を保存しない・2つの記録を互いのファイルに保存する → シナリオ検証が落ちた |
| D1・D3〜D6・P6・S1〜S3・S5 | 見つからなかった |

## 判定

- 11のシナリオがすべてそろった。Day86の分と合わせて、どのテストでも確かめていない部分は3つ。N4（異常の無い実行で最後まで表示を照合すること）、C6（ファン制御ECUが途絶中に届いた水温を使わないこと）、D6（ONの間は点検コマンドを受け付けないこと）
- 診断コマンドは、シナリオ検証で確かめているのがD1・D2の一部だけで、11のシナリオの中でいちばん弱い。次に弱いのは正常走行（Day86）
- 今日の7つのうち、診断コマンド以外の6つは、どれもシナリオ検証で確かめていた
- わざと壊して確かめた記録は、D・U・P・Sの25項目のうち16項目にあった。UDSは5項目とも単体とシナリオ検証の両方にあった。ただし、どれもDay53〜70の記録で、その後にテストを書き足しているので、今のテストでも同じ結果になるかは分からない
- 確かめたのは、テストがその項目を照合しているかまで。記録の無い項目について、コードを誤らせたときにテストが落ちるかは、まだ見ていない

## 今回の設計方針

- 診断コマンド・UDSも、UDSの拡張の前に突き合わせる。拡張で文が変わっても、変わらない文は番号を残し、消える文は番号ごと消し（その番号は使い回さない）、新しい文には続きの番号を付ける。番号の増減が、拡張でどのテストを直すかの一覧になる
- 2つのシナリオに同じ期待結果がある場合（T2とF10の水温の分など）も、それぞれの文に番号を付け、表には同じテストを書く。片方を「F10と同じ」とする書き方は、文を変えないという決まりと合わないので選ばない
- H4の1秒遅れは期待結果の文に足さない。今の文が誤っているわけではなく、Day86のN4のような書き漏れとは違う

## 次回やること

- N・F・C・L・H・T・Oの各項目について、過去の日報にあるわざと壊して確かめた記録を集め、記録の無い項目のうち壊れやすいものを、わざと壊して確かめる
