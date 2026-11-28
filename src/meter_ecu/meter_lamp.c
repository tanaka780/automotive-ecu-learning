#include "meter_lamp.h"

void meter_lamp_init(MeterLampState *st) {
    st->started      = false;
    st->start_ms     = 0U;
    st->lamps.engine = false;
    st->lamps.temp   = false;
}

bool meter_lamp_update(MeterLampState *st, const CanFaultStatus *status, bool link_lost, uint32_t now_ms) {
    if (!st->started) {
        st->started  = true;
        st->start_ms = now_ms;
    }
    /* 符号なしの引き算にすると、時刻が桁あふれして0へ戻っても経過時間は正しく出る */
    bool checking = ((uint32_t)(now_ms - st->start_ms) < METER_LAMP_CHECK_MS);

    MeterLamps next;
    next.engine = checking || link_lost || status->fault_speed || status->fault_rpm || status->fault_temp;
    next.temp   = checking || link_lost || status->overheat;

    bool changed = (next.engine != st->lamps.engine) || (next.temp != st->lamps.temp);
    st->lamps = next;
    return changed;
}
