/* インクルードガード */
#ifndef CAN_H
#define CAN_H

#include <stdint.h>
#include <stdbool.h>
#include "sensor_types.h"  /* VehicleSensorData を参照するために必要 */

/* CAN通信の実現方式（Phase20、Day43決定）：実プロセス分離は行わず、単一プロセス内で
   エンジンECU役／メーターECU役をSchedulerタスクとして表現する。CanBusは両役が共有する
   「バス役」のメールボックス（メッセージごとに最新の1フレームだけを保持する） */

/* このプロジェクトで扱うCANメッセージの種別。CanBus/CanMonitorの配列添字として使う */
typedef enum {
    CAN_MSG_FAULT_STATUS = 0,  /* 警告灯データ（確定異常フラグ、200ms周期） */
    CAN_MSG_ENGINE_STATUS,     /* ゲージデータ（speed/rpm/tempの生値、1000ms周期） */
    CAN_MSG_FAN_STATUS,        /* ファン状態（ファン制御ECU→メーターECU、1000ms周期、Phase26） */
    CAN_MSG_COUNT
} CanMessageId;

/* メッセージのID。値が小さいほど実車のバス調停で優先される慣例に合わせ、
   異常系（警告灯）を優先させるため小さい値にした */
#define CAN_ID_FAULT_STATUS  0x100U
#define CAN_ID_ENGINE_STATUS 0x200U
#define CAN_ID_FAN_STATUS    0x300U

/* 警告灯データ(data[0])のビット割り当て。SensorId(sensor_types.h)の並びに合わせる */
#define CAN_FAULT_BIT_SPEED 0x01U
#define CAN_FAULT_BIT_RPM   0x02U
#define CAN_FAULT_BIT_TEMP  0x04U
/* 高温（オーバーヒート）の通知（Phase27）。センサの確定異常ではないので、センサのビットの後ろに置く */
#define CAN_FAULT_BIT_OVERHEAT 0x08U

/* 警告灯データのデータ長（Phase34）。data[0]がビット、data[1]がdata[0]のCRC（can_crc8）。
   受け取る側は、データ長とCRCが合わないフレームを、届かなかったときと同じく途絶の数え方に入れる */
#define CAN_FAULT_STATUS_DLC 2U

/* ファン状態(data[0])のビット割り当て（Phase26） */
#define CAN_FAN_BIT_ON 0x01U

/* ファン状態のデータ長と、割合の上限（Phase35）。data[0]がビット、data[1]がファンを回す割合 [%] */
#define CAN_FAN_STATUS_DLC  2U
#define CAN_FAN_PERCENT_MAX 100U

/* 診断（UDS）の要求・応答のID（Phase30）。OBDのエンジンECU用の物理アドレスの慣例に合わせる。
   周期のメッセージより値が大きいので、バス調停では後回しになる */
#define CAN_ID_DIAG_REQUEST  0x7E0U
#define CAN_ID_DIAG_RESPONSE 0x7E8U

/* 1フレーム（Single Frame）で送れる診断データの最大バイト数。data[0]は長さに使うため、8-1=7 */
#define CAN_DIAG_SF_MAX_LEN 7U

/* Timeout/Invalid Dataの確定・復帰に必要な連続回数。faultmgr.cのDebounce/Recoveryと同じ3回 */
#define CAN_DEBOUNCE_COUNT 3U
#define CAN_RECOVERY_COUNT 3U

/* 実CANに準拠したフレーム構造（ID・DLC・data配列）。timestamp_msは送信時刻
   （timer_get_elapsed_msの値）で、受信側が「新しいデータか」「Timeoutしていないか」を
   同じ値から判定するために使う（非ブロッキング方式、Day43決定） */
typedef struct {
    uint32_t id;
    uint8_t  dlc;
    uint8_t  data[8];
    uint32_t timestamp_ms;
    bool     valid;   /* まだ一度も送信されていない（起動直後）かどうかの判定用 */
} CanFrame;

/* バス役：メッセージごとに最新の1フレームだけを保持する（実プロセス分離無しの簡易モデル）。
   診断の要求・応答は、要求があったときだけ流れ、届かないのが普通なので、途絶の監視・記録・保存の対象に
   しない。そのためframes（CanMessageIdの添字）には入れず、別の枠として持つ（Phase30） */
typedef struct {
    CanFrame frames[CAN_MSG_COUNT];
    CanFrame diag_request;    /* スキャンツール役→エンジン監視ECU */
    CanFrame diag_response;   /* エンジン監視ECU→スキャンツール役 */
} CanBus;

/* 受信側が復元したゲージデータ */
typedef struct {
    uint8_t  speed;
    uint16_t rpm;
    uint8_t  temperature;
} CanEngineStatus;

/* 警告灯データの中身（センサ別の確定異常フラグと、高温の通知）。送信側はこれを詰め、受信側はこれに復元する */
typedef struct {
    bool fault_speed;
    bool fault_rpm;
    bool fault_temp;
    bool overheat;   /* 水温が危険な高さ（Phase27）。水温センサの故障とは別に知らせる */
} CanFaultStatus;

/* ファン状態の中身（Phase26）。送信側はこれを詰め、受信側はこれに復元する */
typedef struct {
    bool    fan_on;
    uint8_t percent;   /* ファンを回す割合 [%]。OFFなら0（Phase35） */
} CanFanStatus;

/* メッセージ単位の通信リンク状態。物理センサの異常(FaultState)とは別カテゴリとして扱う
   （実車のDTC分類、P-code=センサ等の物理故障とU-code=ECU間通信異常が別カテゴリなのに倣う） */
typedef enum {
    CAN_LINK_OK = 0,
    CAN_LINK_LOST
} CanLinkState;

/* メーターECU役が持つ、メッセージ別の受信監視状態。最後に有効受信した値をキャッシュしておき、
   Timeout中でも直近の値を表示できるようにする */
typedef struct {
    uint32_t        last_seen_timestamp_ms[CAN_MSG_COUNT];
    /* 中身が正しかった最後のフレームの送信時刻（Phase34）。last_seenは中身が正しくないフレームでも進むので、
       中身を使う判断（ファン制御ECU役の水温の確かめ）はこちらを見る */
    uint32_t        last_valid_timestamp_ms[CAN_MSG_COUNT];
    uint8_t         bad_count[CAN_MSG_COUNT];
    uint8_t         good_count[CAN_MSG_COUNT];
    CanLinkState    state[CAN_MSG_COUNT];
    CanEngineStatus last_engine_status;
    CanFaultStatus  last_fault_status;
    CanFanStatus    last_fan_status;   /* Phase26 */
} CanMonitor;

/* busの全フレームをvalid=falseの初期状態にする */
void can_bus_init(CanBus *bus);
/* monの状態を初期値（CAN_LINK_OK、カウンタ0、キャッシュ0相当）にリセットする */
void can_monitor_init(CanMonitor *mon);
/* 受信するECUがエンジンのかけ直し（イグニッションOFF→ON）を見つけたときに、途絶の判断の途中経過（連続回数）と
   途絶の状態だけを初期値に戻す。送信時刻の記録と最後に受け取った値は残す */
void can_monitor_restart(CanMonitor *mon);

/* エンジンECU役：dataの生値をゲージデータとしてbusへ書く */
void can_send_engine_status(CanBus *bus, const VehicleSensorData *data);
/* lenバイトのdataのCRC-8を返す（Phase34）。多項式0x1D・初期値0xFF・最後に0xFFと排他的論理和を取る形
   （SAE J1850の形。AUTOSARのE2EのProfile 1でも使われる）。"123456789"の9バイトで0x4Bになる */
uint8_t can_crc8(const uint8_t *data, uint8_t len);

/* エンジンECU役：statusのセンサ別の確定異常フラグをビット詰めし、警告灯データとしてbusへ書く。
   data[1]にはdata[0]のCRCを入れる（Phase34）。
   FaultManagerからフラグを作るのは送る側（main.c）で、このファイルはFaultManagerを知らない */
void can_send_fault_status(CanBus *bus, const CanFaultStatus *status);
/* ファン制御ECU役：まとめた後のファン出力（ON/OFFと割合）をファン状態としてbusへ書く（Phase26・35）。
   水温による要求・強制ONの区別は送らず、実際の出力だけを送る */
void can_send_fan_status(CanBus *bus, const CanFanStatus *status);

/* メーターECU役：busから最新のゲージデータを読み、Timeout（新しいフレームが来ていない）・
   Invalid Data（値域外、validate.cで判定）を検知してmonの状態を更新する。
   outには常に最後に有効受信した値（Timeout中は直近のキャッシュ）を返す */
CanLinkState can_receive_engine_status(CanMonitor *mon, const CanBus *bus, CanEngineStatus *out);
/* メーターECU役：busから最新の警告灯データを読み、Timeoutを検知してmonの状態を更新する。
   データ長かCRCが合わない新しいフレームは中身を使わず、届かなかったときと同じく数える（Phase34） */
CanLinkState can_receive_fault_status(CanMonitor *mon, const CanBus *bus, CanFaultStatus *out);
/* メーターECU役：busから最新のファン状態を読み、Timeout・Invalid Data（データ長が違う・割合が100を超える、Phase35）を
   検知してmonの状態を更新する（Phase26） */
CanLinkState can_receive_fan_status(CanMonitor *mon, const CanBus *bus, CanFanStatus *out);

/* 診断の要求・応答（Phase30）。payload（UDSのサービスIDから始まるlenバイト）を、data[0]に長さを入れた
   1フレーム（Single Frame）にしてbusへ書く。lenが0、またはCAN_DIAG_SF_MAX_LENを超える場合は書かずにfalseを返す */
bool can_send_diag_request(CanBus *bus, const uint8_t *payload, uint8_t len);
bool can_send_diag_response(CanBus *bus, const uint8_t *payload, uint8_t len);
/* busから診断の要求・応答を読む。last_seen_msは受け取る側が持つ「最後に受け取ったフレームの送信時刻」。
   新しいフレームで、1フレームとして正しい形（長さが1〜7でDLCに収まる）なら、payload（CAN_DIAG_SF_MAX_LEN
   バイト以上の配列）に中身を、lenに
   バイト数を入れてtrueを返す。新しいフレームが無い・形が正しくない場合はfalseを返す（形が正しくない
   フレームも、受け取り済みとして記録する） */
bool can_receive_diag_request(const CanBus *bus, uint32_t *last_seen_ms, uint8_t *payload, uint8_t *len);
bool can_receive_diag_response(const CanBus *bus, uint32_t *last_seen_ms, uint8_t *payload, uint8_t *len);

#endif /* CAN_H */
