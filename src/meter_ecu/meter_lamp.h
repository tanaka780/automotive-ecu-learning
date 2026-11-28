/* インクルードガード */
#ifndef METER_LAMP_H
#define METER_LAMP_H

#include <stdint.h>
#include <stdbool.h>
#include "can.h"   /* CanFaultStatus を参照するために必要 */

/* メーターECUの警告灯の判断（Phase33）。受信・表示・時計は扱わず、受け取った値と今の時刻から灯を決めるだけにする
   （ファン制御ECUのfan_ctrl.cと同じ分け方。受信と表示はmeter.cが担う） */

/* エンジンをかけてから、すべての灯を点けておく時間 [ms]。運転手が、灯が壊れていないことを確かめるため */
#define METER_LAMP_CHECK_MS 3000U

/* 2つの警告灯。それぞれ独立に点き、どちらかを優先して消すことはしない */
typedef struct {
    bool engine;   /* エンジン警告灯：車速・回転数・水温のどれかの確定異常 */
    bool temp;     /* 水温警告灯：高温（オーバーヒート）の通知 */
} MeterLamps;

typedef struct {
    bool       started;    /* エンジンをかけてから、一度でも判断したか */
    uint32_t   start_ms;   /* 最初に判断した時刻（始動の確認の起点） */
    MeterLamps lamps;      /* 今の灯 */
} MeterLampState;

/* 灯をすべて消し、始動の確認をまだしていない状態にする。起動したときと、イグニッションOFFの間に呼ぶ */
void meter_lamp_init(MeterLampState *st);

/* 警告灯データを受け取るたびに呼び、灯を決め直す。灯が変わったらtrueを返す（表示を1行出すかを呼び出し側が決めるため）。
   status   : 最後に受け取った警告灯データ
   link_lost: 警告灯データの途絶が確定しているか。確定している間は、異常が無いことを確かめられないので2つとも点ける
   now_ms   : 今の時刻。initの後の最初の呼び出しからMETER_LAMP_CHECK_MSの間は、2つとも点ける */
bool meter_lamp_update(MeterLampState *st, const CanFaultStatus *status, bool link_lost, uint32_t now_ms);

#endif /* METER_LAMP_H */
