#include "can.h"
#include "timer.h"
#include "validate.h"
#include "debounce.h"

/* このファイルは、フレームの読み書きと受信の監視（途絶・値域外）だけを担う。
   受信した値の表示はメーターECU役（meter.c）が、警告灯データの中身を作るのは送る側（main.c）が行う */

/* 1フレームをvalid=falseの初期状態にする */
static void can_frame_init(CanFrame *frame) {
    frame->id           = 0U;
    frame->dlc          = 0U;
    frame->timestamp_ms = 0U;
    frame->valid        = false;
    for (int b = 0; b < 8; b++) {
        frame->data[b] = 0U;
    }
}

/* busの全フレーム（周期のメッセージと、診断の要求・応答）をvalid=falseの初期状態にする */
void can_bus_init(CanBus *bus) {
    for (int i = 0; i < (int)CAN_MSG_COUNT; i++) {
        can_frame_init(&bus->frames[i]);
    }
    can_frame_init(&bus->diag_request);
    can_frame_init(&bus->diag_response);
}

/* monの状態を初期値（CAN_LINK_OK、カウンタ0、キャッシュ0相当）にリセットする */
void can_monitor_init(CanMonitor *mon) {
    for (int i = 0; i < (int)CAN_MSG_COUNT; i++) {
        mon->last_seen_timestamp_ms[i] = 0U;
        mon->last_valid_timestamp_ms[i] = 0U;
        mon->bad_count[i]              = 0U;
        mon->good_count[i]             = 0U;
        mon->state[i]                  = CAN_LINK_OK;
    }
    mon->last_engine_status.speed       = 0U;
    mon->last_engine_status.rpm         = 0U;
    mon->last_engine_status.temperature = 0U;
    mon->last_fault_status.fault_speed  = false;
    mon->last_fault_status.fault_rpm    = false;
    mon->last_fault_status.fault_temp   = false;
    mon->last_fault_status.overheat     = false;
    mon->last_fan_status.fan_on         = false;
    mon->last_fan_status.percent        = 0U;
}

/* 切っている間は受信するECUも通電していないので、起動したときと同じく、かけ直した後に受け取れない回が
   3回続いたら途絶とする（切る前の回数を足さない）。送信時刻の記録は戻さない。busはOFFの間も最後のフレームを
   持ち続けるので、戻すとOFF前の古いフレームを新しいものと見誤るため */
void can_monitor_restart(CanMonitor *mon) {
    for (int i = 0; i < (int)CAN_MSG_COUNT; i++) {
        mon->bad_count[i]  = 0U;
        mon->good_count[i] = 0U;
        mon->state[i]      = CAN_LINK_OK;
    }
}

/* エンジンECU役：dataの生値をゲージデータとしてbusへ書く */
void can_send_engine_status(CanBus *bus, const VehicleSensorData *data) {
    CanFrame *frame = &bus->frames[CAN_MSG_ENGINE_STATUS];

    frame->id      = CAN_ID_ENGINE_STATUS;
    frame->dlc     = 4U;
    frame->data[0] = data->speed;
    frame->data[1] = (uint8_t)(data->rpm >> 8);
    frame->data[2] = (uint8_t)(data->rpm & 0xFFU);
    frame->data[3] = data->temperature;
    frame->timestamp_ms = timer_get_elapsed_ms();
    frame->valid        = true;
}

/* 1バイトずつ上位のビットから割り、多項式0x1Dで余りを取る（Phase34）。表を使わない書き方にして、
   1ビットずつの計算が追えるようにする */
uint8_t can_crc8(const uint8_t *data, uint8_t len) {
    uint8_t crc = 0xFFU;
    for (uint8_t i = 0U; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0U; bit < 8U; bit++) {
            if ((crc & 0x80U) != 0U) {
                crc = (uint8_t)((uint8_t)(crc << 1) ^ 0x1DU);
            } else {
                crc = (uint8_t)(crc << 1);
            }
        }
    }
    return (uint8_t)(crc ^ 0xFFU);
}

/* エンジンECU役：statusのセンサ別の確定異常フラグと高温の通知をビット詰めし、警告灯データとしてbusへ書く */
void can_send_fault_status(CanBus *bus, const CanFaultStatus *status) {
    uint8_t flags = 0U;
    if (status->fault_speed) { flags |= CAN_FAULT_BIT_SPEED; }
    if (status->fault_rpm)   { flags |= CAN_FAULT_BIT_RPM; }
    if (status->fault_temp)  { flags |= CAN_FAULT_BIT_TEMP; }
    if (status->overheat)    { flags |= CAN_FAULT_BIT_OVERHEAT; }

    CanFrame *frame = &bus->frames[CAN_MSG_FAULT_STATUS];
    frame->id           = CAN_ID_FAULT_STATUS;
    frame->dlc          = CAN_FAULT_STATUS_DLC;
    frame->data[0]      = flags;
    frame->data[1]      = can_crc8(&frame->data[0], 1U);   /* 途中で化けたことを受け取る側が見つけるため（Phase34） */
    frame->timestamp_ms = timer_get_elapsed_ms();
    frame->valid        = true;
}

/* ファン制御ECU役：ファン出力のON/OFFをdata[0]のbit0に、割合をdata[1]に入れ、ファン状態としてbusへ書く（Phase26・35） */
void can_send_fan_status(CanBus *bus, const CanFanStatus *status) {
    CanFrame *frame = &bus->frames[CAN_MSG_FAN_STATUS];
    frame->id           = CAN_ID_FAN_STATUS;
    frame->dlc          = CAN_FAN_STATUS_DLC;
    frame->data[0]      = status->fan_on ? CAN_FAN_BIT_ON : 0U;
    frame->data[1]      = status->percent;
    frame->timestamp_ms = timer_get_elapsed_ms();
    frame->valid        = true;
}

/* メーターECU役：busから最新のゲージデータを読み、Timeout/Invalid Dataを検知してmonを更新する */
CanLinkState can_receive_engine_status(CanMonitor *mon, const CanBus *bus, CanEngineStatus *out) {
    const CanFrame *frame = &bus->frames[CAN_MSG_ENGINE_STATUS];
    bool is_new = frame->valid && (frame->timestamp_ms != mon->last_seen_timestamp_ms[CAN_MSG_ENGINE_STATUS]);
    bool is_valid_data = false;

    if (is_new) {
        mon->last_seen_timestamp_ms[CAN_MSG_ENGINE_STATUS] = frame->timestamp_ms;

        uint8_t  speed = frame->data[0];
        uint16_t rpm   = (uint16_t)(((uint16_t)frame->data[1] << 8) | frame->data[2]);
        uint8_t  temp  = frame->data[3];

        is_valid_data = validate_in_range(SENSOR_SPEED, (int)speed)
                      && validate_in_range(SENSOR_RPM, (int)rpm)
                      && validate_in_range(SENSOR_TEMP, (int)temp);

        if (is_valid_data) {
            mon->last_valid_timestamp_ms[CAN_MSG_ENGINE_STATUS] = frame->timestamp_ms;   /* Phase34 */
            mon->last_engine_status.speed       = speed;
            mon->last_engine_status.rpm         = rpm;
            mon->last_engine_status.temperature = temp;
        }
    }

    bool is_bad  = (!is_new) || (!is_valid_data);
    bool is_good = is_new && is_valid_data;

    bool was_lost = (mon->state[CAN_MSG_ENGINE_STATUS] == CAN_LINK_LOST);
    bool now_lost = debounce_update(was_lost, is_bad, is_good,
                                     &mon->bad_count[CAN_MSG_ENGINE_STATUS],
                                     &mon->good_count[CAN_MSG_ENGINE_STATUS],
                                     CAN_DEBOUNCE_COUNT, CAN_RECOVERY_COUNT);

    /* Lost/Recoveryのログは呼び出し側（受信するECU）が出す。同じ受信処理を複数のECUが使っても、
       どのECUが検知したかを区別できるようにするため（Phase26） */
    mon->state[CAN_MSG_ENGINE_STATUS] = now_lost ? CAN_LINK_LOST : CAN_LINK_OK;

    *out = mon->last_engine_status;
    return mon->state[CAN_MSG_ENGINE_STATUS];
}

/* メーターECU役：busから最新の警告灯データを読み、Timeoutを検知してmonを更新する。
   ビットフラグ自体は値域チェックの対象にならないため、中身の確かめはデータ長とCRCで行う（Phase34）。
   合わないフレームは中身を使わず（直前の正しい値のまま）、届かなかったときと同じく数えるので、
   1回だけなら途絶にならず、3回続いたら途絶として確定する */
CanLinkState can_receive_fault_status(CanMonitor *mon, const CanBus *bus, CanFaultStatus *out) {
    const CanFrame *frame = &bus->frames[CAN_MSG_FAULT_STATUS];
    bool is_new = frame->valid && (frame->timestamp_ms != mon->last_seen_timestamp_ms[CAN_MSG_FAULT_STATUS]);
    bool is_valid_data = false;

    if (is_new) {
        mon->last_seen_timestamp_ms[CAN_MSG_FAULT_STATUS] = frame->timestamp_ms;
        is_valid_data = (frame->dlc == CAN_FAULT_STATUS_DLC)
                        && (can_crc8(&frame->data[0], 1U) == frame->data[1]);
        if (is_valid_data) {
            mon->last_valid_timestamp_ms[CAN_MSG_FAULT_STATUS] = frame->timestamp_ms;
            mon->last_fault_status.fault_speed = (frame->data[0] & CAN_FAULT_BIT_SPEED) != 0U;
            mon->last_fault_status.fault_rpm   = (frame->data[0] & CAN_FAULT_BIT_RPM)   != 0U;
            mon->last_fault_status.fault_temp  = (frame->data[0] & CAN_FAULT_BIT_TEMP)  != 0U;
            mon->last_fault_status.overheat    = (frame->data[0] & CAN_FAULT_BIT_OVERHEAT) != 0U;
        }
    }

    bool is_bad  = (!is_new) || (!is_valid_data);
    bool is_good = is_new && is_valid_data;

    bool was_lost = (mon->state[CAN_MSG_FAULT_STATUS] == CAN_LINK_LOST);
    bool now_lost = debounce_update(was_lost, is_bad, is_good,
                                     &mon->bad_count[CAN_MSG_FAULT_STATUS],
                                     &mon->good_count[CAN_MSG_FAULT_STATUS],
                                     CAN_DEBOUNCE_COUNT, CAN_RECOVERY_COUNT);

    /* Lost/Recoveryのログは呼び出し側が出す（can_receive_engine_statusと同じ理由） */
    mon->state[CAN_MSG_FAULT_STATUS] = now_lost ? CAN_LINK_LOST : CAN_LINK_OK;

    *out = mon->last_fault_status;
    return mon->state[CAN_MSG_FAULT_STATUS];
}

/* メーターECU役：busから最新のファン状態を読み、Timeout/Invalid Dataを検知してmonを更新する（Phase26）。
   割合を足したので、ゲージデータと同じく、値の範囲とデータ長が正しくないフレームは中身を使わない（Phase35） */
CanLinkState can_receive_fan_status(CanMonitor *mon, const CanBus *bus, CanFanStatus *out) {
    const CanFrame *frame = &bus->frames[CAN_MSG_FAN_STATUS];
    bool is_new = frame->valid && (frame->timestamp_ms != mon->last_seen_timestamp_ms[CAN_MSG_FAN_STATUS]);
    bool is_valid_data = false;

    if (is_new) {
        mon->last_seen_timestamp_ms[CAN_MSG_FAN_STATUS] = frame->timestamp_ms;
        is_valid_data = (frame->dlc == CAN_FAN_STATUS_DLC) && (frame->data[1] <= CAN_FAN_PERCENT_MAX);
        if (is_valid_data) {
            mon->last_valid_timestamp_ms[CAN_MSG_FAN_STATUS] = frame->timestamp_ms;
            mon->last_fan_status.fan_on  = (frame->data[0] & CAN_FAN_BIT_ON) != 0U;
            mon->last_fan_status.percent = frame->data[1];
        }
    }

    bool is_bad  = (!is_new) || (!is_valid_data);
    bool is_good = is_new && is_valid_data;

    bool was_lost = (mon->state[CAN_MSG_FAN_STATUS] == CAN_LINK_LOST);
    bool now_lost = debounce_update(was_lost, is_bad, is_good,
                                     &mon->bad_count[CAN_MSG_FAN_STATUS],
                                     &mon->good_count[CAN_MSG_FAN_STATUS],
                                     CAN_DEBOUNCE_COUNT, CAN_RECOVERY_COUNT);

    /* Lost/Recoveryのログは呼び出し側が出す（can_receive_engine_statusと同じ理由） */
    mon->state[CAN_MSG_FAN_STATUS] = now_lost ? CAN_LINK_LOST : CAN_LINK_OK;

    *out = mon->last_fan_status;
    return mon->state[CAN_MSG_FAN_STATUS];
}

/* 診断データを1フレーム（Single Frame）にしてframeへ書く。data[0]の上位4ビットの0がSingle Frameを、
   下位4ビットが長さを表す。使わない後ろのバイトは0で埋め、前の要求の残りを読ませない（Phase30） */
static bool can_diag_write(CanFrame *frame, uint32_t id, const uint8_t *payload, uint8_t len) {
    if ((len == 0U) || (len > CAN_DIAG_SF_MAX_LEN)) {
        return false;
    }

    frame->id      = id;
    frame->dlc     = (uint8_t)(len + 1U);
    frame->data[0] = len;
    for (uint8_t i = 1U; i < 8U; i++) {
        frame->data[i] = (i <= len) ? payload[i - 1U] : 0U;
    }
    frame->timestamp_ms = timer_get_elapsed_ms();
    frame->valid        = true;
    return true;
}

/* frameが新しく、1フレームとして正しい形なら、中身をpayloadに、バイト数をlenに入れる（Phase30）。
   形が正しくないフレームは捨てるが、同じフレームを何度も読み直さないよう、受け取り済みとして記録する */
static bool can_diag_read(const CanFrame *frame, uint32_t *last_seen_ms, uint8_t *payload, uint8_t *len) {
    bool is_new = frame->valid && (frame->timestamp_ms != *last_seen_ms);
    if (!is_new) {
        return false;
    }
    *last_seen_ms = frame->timestamp_ms;

    uint8_t frame_type = (uint8_t)(frame->data[0] >> 4);
    uint8_t sf_len     = (uint8_t)(frame->data[0] & 0x0FU);
    if ((frame_type != 0U) || (sf_len == 0U) || (sf_len > CAN_DIAG_SF_MAX_LEN)
        || ((uint8_t)(sf_len + 1U) > frame->dlc)) {
        return false;
    }

    for (uint8_t i = 0U; i < sf_len; i++) {
        payload[i] = frame->data[i + 1U];
    }
    *len = sf_len;
    return true;
}

/* スキャンツール役：診断の要求をbusへ書く（Phase30） */
bool can_send_diag_request(CanBus *bus, const uint8_t *payload, uint8_t len) {
    return can_diag_write(&bus->diag_request, CAN_ID_DIAG_REQUEST, payload, len);
}

/* エンジン監視ECU役：診断の応答をbusへ書く（Phase30） */
bool can_send_diag_response(CanBus *bus, const uint8_t *payload, uint8_t len) {
    return can_diag_write(&bus->diag_response, CAN_ID_DIAG_RESPONSE, payload, len);
}

/* エンジン監視ECU役：busから診断の要求を読む（Phase30） */
bool can_receive_diag_request(const CanBus *bus, uint32_t *last_seen_ms, uint8_t *payload, uint8_t *len) {
    return can_diag_read(&bus->diag_request, last_seen_ms, payload, len);
}

/* スキャンツール役：busから診断の応答を読む（Phase30） */
bool can_receive_diag_response(const CanBus *bus, uint32_t *last_seen_ms, uint8_t *payload, uint8_t *len) {
    return can_diag_read(&bus->diag_response, last_seen_ms, payload, len);
}
