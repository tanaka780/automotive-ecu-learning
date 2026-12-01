/* インクルードガード */
#ifndef FAULTMGR_H
#define FAULTMGR_H

#include <stdint.h>   /* uint8_t を使うために必要 */
#include <stdbool.h>  /* bool を使うために必要 */
#include "sensor.h"   /* SensorId / VehicleSensorData / SENSOR_COUNT を参照するために必要 */
#include "status.h"   /* SensorStatus を参照するために必要 */

/* bad_count/good_count（uint8_t）と直接比較するため符号なしリテラルにする（MISRA 10.4） */
/* 悪い状態（車速・回転数はCRITICAL・値域外、水温は値域外）が何サンプル連続したら
   「一時的なノイズ」ではなく確定した異常(Degraded)とみなすか */
#define FAULTMGR_DEBOUNCE_COUNT 3U
/* Degraded中に良い状態（車速・回転数はNORMAL、水温は値域内）が何サンプル連続したら
   復帰(Recovery)とみなすか（Debounceと対称の回数） */
#define FAULTMGR_RECOVERY_COUNT 3U

/* Degraded中にalert_check/stats_updateへ渡す、センサ別のフェイルセーフ値（安全側の固定値） */
#define FAULTMGR_SAFE_SPEED 0     /* 停車相当 [km/h] */
#define FAULTMGR_SAFE_RPM   800   /* アイドリング相当 [rpm] */
#define FAULTMGR_SAFE_TEMP  25    /* 常温相当 [℃] */

/* 警告灯データを送ってよい、最後の判断からの時間の上限 [ms]（Phase34）。判断はサンプルの周期（1000ms）ごとなので、
   それに実時間版で判断が遅れる分の余裕（500ms）を足した。超えたら警告灯データを送らず、受け取る側に途絶として伝える */
#define FAULTMGR_DECISION_STALE_MS 1500U

/* センサ1つ分の確定状態：まだ確定した異常が無いか、Debounceで確定し縮退動作中か */
typedef enum {
    FAULT_NORMAL = 0,
    FAULT_DEGRADED
} FaultState;

/* センサ別にDebounce/Recoveryの連続回数と確定状態を持つ。添字はSensorId（sensor_types.h）を共有する */
typedef struct {
    uint8_t    bad_count[SENSOR_COUNT];  /* FAULT_NORMAL中の、悪い状態の連続回数（Debounce用） */
    uint8_t    good_count[SENSOR_COUNT]; /* FAULT_DEGRADED中の、良い状態の連続回数（Recovery用） */
    FaultState state[SENSOR_COUNT];
    /* 確定前の値域外の値の代わりに使う、値域内だった直前の値（Phase27）。
       起動してから値域内の値が一度も無いセンサは、フェイルセーフ値のまま */
    VehicleSensorData last_valid;
    bool       out_of_range[SENSOR_COUNT];   /* 今回の値が値域外か（faultmgr_checkが書き、差し替えで読む） */
    bool       overheat;   /* 高温の通知を出しているか（Phase33。切るときに前回の判断が要るため、判断の状態として持つ） */
    /* 最後に判断した時刻（Phase34）。警告灯データの送信は判断とは別のタスクなので、判断が止まっても
       止まる前の状態を送り続けてしまう。送る前にこの時刻で古さを確かめる */
    bool       decided;          /* 初期化してから一度でも判断したか */
    uint32_t   decided_ms;       /* 最後に判断した時刻（faultmgr_mark_decidedに渡された値） */
    bool       decision_stale;   /* 前回の確かめで古かったか（古くなった・戻った瞬間だけログを出すため） */
} FaultManager;

/* 状態を初期値（FAULT_NORMAL、カウンタ0）にリセットする */
void faultmgr_init(FaultManager *fm);

/* status_checkの分類結果を見て、センサ別にDebounce/Recoveryのカウントを進め
   （何を悪い・良いとするかはセンサごとに違う。FAULTMGR_DEBOUNCE_COUNTのコメント参照）、
   確定(FAULT_DEGRADED)・復帰(FAULT_NORMAL)への遷移を判定する。遷移した瞬間だけログを出す。
   あわせて、rawのうち値域内の値をlast_validに覚え、値域外のセンサをout_of_rangeに記録する（Phase27） */
void faultmgr_check(FaultManager *fm, const SensorStatus *status, const VehicleSensorData *raw);

/* rawのセンサ値は変更せず、FAULT_DEGRADED中のセンサはフェイルセーフ値に、
   まだ確定していない値域外のセンサは値域内だった直前の値（last_valid）に差し替えたコピーをeffectiveに作る（Phase27）。
   status_check/diag_checkはraw（本当の値）を見て診断の正確性を保ち、alert_check/stats_updateはeffective
   （縮退後の値）を見て動作を継続する、という役割分担にするための関数 */
void faultmgr_apply_safe_values(const FaultManager *fm, const VehicleSensorData *raw, VehicleSensorData *effective);

/* 高温（オーバーヒート）の判断に使える水温を返す（Phase27）。値域内なら今回の本当の値、
   値域外なら（確定の前も後も）値域内だった直前の値（起動してから値域内の値が無ければフェイルセーフ値）。
   確定中もフェイルセーフ値に差し替えないため、オーバーヒートの途中で水温センサが壊れても、
   壊れる前の高温で高温の通知を続けられる */
uint8_t faultmgr_usable_temperature(const FaultManager *fm);

/* 判断に使える水温と前回の判断から、高温の通知を出すかを決め直す（Phase33）。faultmgr_checkの後に、
   1サンプルに1回呼ぶ。決め方はstatus_is_overheat（入れる閾値と切る閾値が違う） */
void faultmgr_check_overheat(FaultManager *fm, const ConfigData *config);

/* 最後にfaultmgr_check_overheatで決めた、高温の通知を出すかを返す（Phase33） */
bool faultmgr_is_overheat(const FaultManager *fm);

/* 1サンプルの判断（faultmgr_check・faultmgr_check_overheat）を終えた時刻now_msを覚える（Phase34）。
   このファイルは時計を読まないので、時刻は呼び出し側（main.c）が渡す */
void faultmgr_mark_decided(FaultManager *fm, uint32_t now_ms);

/* now_msの時点で、最後の判断からFAULTMGR_DECISION_STALE_MS以内ならtrueを返す（Phase34）。
   まだ一度も判断していなければfalse。古くなった瞬間と、また新しくなった瞬間だけログを出す */
bool faultmgr_decision_is_fresh(FaultManager *fm, uint32_t now_ms);

#endif /* FAULTMGR_H */
