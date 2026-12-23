#include <stdio.h>
#include <string.h>
#include "fixture.h"
#include "logger.h"
#include "validate.h" /* validate_in_range で値域チェックするために必要 */

/* 固定値注入ファイルの1行（"MODE=FIXED"等）が収まるサイズ */
#define FIXTURE_LINE_SIZE 64

/* ファイルを読みながら組み立てる途中結果。
   mode_seen/mode_fixedでMODE行の有無と内容を、dataでSPEED/RPM/TEMPの反映結果を保持する */
typedef struct {
    bool mode_seen;
    bool mode_fixed;
    VehicleSensorData data;
} FixtureValues;

/* TEMP=・TEMP@N=の値を解釈し、有効ならtemperatureに入れてtrueを返す（Phase27）。
   OPEN・SHORTはセンサの断線・短絡を再現するため、値域外の値（0・255）をそのまま入れる。
   それ以外は数値に変換でき、値域内のときだけ有効とする（OPEN・SHORTはMODEと同じく大文字で厳密に比べる） */
static bool fixture_temp_value(const char *str_value, uint8_t *temperature) {
    int value;

    if (strcmp(str_value, "OPEN") == 0) {
        *temperature = FIXTURE_TEMP_OPEN;
        return true;
    }
    if (strcmp(str_value, "SHORT") == 0) {
        *temperature = FIXTURE_TEMP_SHORT;
        return true;
    }
    if ((sscanf(str_value, "%d", &value) != 1) || (!validate_in_range(SENSOR_TEMP, value))) {
        return false;
    }
    *temperature = (uint8_t)value;
    return true;
}

/* "KEY=VALUE" の1行を解釈する。
   MODEキーは文字列として比較し、TEMPはfixture_temp_valueで解釈し（OPEN・SHORTも使える）、
   SPEED/RPMは数値に変換できた場合だけ反映する。
   未知のキー・値欠落・数値に変換できない行・値域外の値は無視する（config.cのapply_lineと同じ考え方）。
   値域チェックはconfig.cと同じvalidate_in_range（validate.h）を使い、int型のまま検証してから
   uint8_t/uint16_tへキャストする */
/* config.cにも同名のstatic関数があり、識別子が別ファイルで重複しないよう関数名にモジュール名を付ける（MISRA 5.9） */
static void fixture_apply_line(FixtureValues *fv, const char *line) {
    char key[FIXTURE_LINE_SIZE];
    char str_value[FIXTURE_LINE_SIZE];
    int  int_value;

    if (sscanf(line, "%63[^=]=%63s", key, str_value) != 2) {
        return;
    }

    if (strcmp(key, "MODE") == 0) {
        fv->mode_seen = true;
        fv->mode_fixed = (strcmp(str_value, "FIXED") == 0);
        return;
    }
    if (strcmp(key, "TEMP") == 0) {
        (void)fixture_temp_value(str_value, &fv->data.temperature);   /* 無効な値なら変えない */
        return;
    }

    if (sscanf(str_value, "%d", &int_value) != 1) {
        return;   /* 数値に変換できない値は無視する */
    }

    if (strcmp(key, "SPEED") == 0) {
        if (validate_in_range(SENSOR_SPEED, int_value)) {
            fv->data.speed = (uint8_t)int_value;
        }
    } else if (strcmp(key, "RPM") == 0) {
        if (validate_in_range(SENSOR_RPM, int_value)) {
            fv->data.rpm = (uint16_t)int_value;
        }
    } else {
        /* 未知のキーは無視する */
    }
}

bool fixture_apply(VehicleSensorData *data, const char *filename) {
    FILE *fp = fopen(filename, "r");
    if (fp == NULL) {
        log_print_leveled(LOG_INFO, "FIXTURE", "No fixture file (using random)");
        return false;
    }

    FixtureValues fv;
    fv.mode_seen  = false;
    fv.mode_fixed = false;
    fv.data       = *data;   /* SPEED/RPM/TEMPの指定が無いキーは呼び出し時点の値のまま残す */

    char line[FIXTURE_LINE_SIZE];
    while (fgets(line, sizeof(line), fp) != NULL) {
        fixture_apply_line(&fv, line);
    }
    /* 読み込みモードのfcloseのため、失敗しても既読データの正しさに影響しない。戻り値は(void)で明示的に無視する（MISRA 17.7） */
    (void)fclose(fp);

    if (fv.mode_seen && fv.mode_fixed) {
        *data = fv.data;
        log_print_leveled(LOG_INFO, "FIXTURE", "Loaded fixture file (FIXED mode)");
        return true;
    }

    log_print_leveled(LOG_INFO, "FIXTURE", "Loaded fixture file (RANDOM mode)");
    return false;
}

/* "IGNITION=ON/OFF" の1行を解釈し、有効ならvalueに入れてtrueを返す。
   IGNITION以外のキーと、ON/OFF以外の値（小文字・数値・空を含む）は無視する（MODEと同じく厳密に比較する） */
static bool fixture_ignition_line(const char *line, IgnitionState *value) {
    char key[FIXTURE_LINE_SIZE];
    char str_value[FIXTURE_LINE_SIZE];

    if (sscanf(line, "%63[^=]=%63s", key, str_value) != 2) {
        return false;
    }
    if (strcmp(key, "IGNITION") != 0) {
        return false;
    }

    if (strcmp(str_value, "ON") == 0) {
        *value = IGNITION_ON;
        return true;
    }
    if (strcmp(str_value, "OFF") == 0) {
        *value = IGNITION_OFF;
        return true;
    }
    return false;
}

/* fixture_applyとは別に、同じファイルをもう一度開いてIGNITION行だけを読む。
   fixture_applyはIGNITIONを未知のキーとして無視するため、センサ値の固定の動作は変わらない */
bool fixture_load_ignition(IgnitionState *state, const char *filename) {
    FILE *fp = fopen(filename, "r");
    if (fp == NULL) {
        return false;   /* ファイルが無いことはfixture_applyがログに出しているため、ここでは出さない */
    }

    bool found = false;
    IgnitionState value = IGNITION_OFF;
    char line[FIXTURE_LINE_SIZE];
    while (fgets(line, sizeof(line), fp) != NULL) {
        if (fixture_ignition_line(line, &value)) {
            found = true;   /* 後に書かれた有効な行で上書きされる（後勝ち） */
        }
    }
    /* 読み込みモードのfcloseのため、失敗しても既読データの正しさに影響しない。戻り値は(void)で明示的に無視する（MISRA 17.7） */
    (void)fclose(fp);

    if (!found) {
        return false;
    }

    *state = value;
    log_print_leveled(LOG_INFO, "FIXTURE",
                      (value == IGNITION_ON) ? "Ignition fixed: ON" : "Ignition fixed: OFF");
    return true;
}

/* fixture_load_ignitionと同じく、同じファイルをもう一度開いてTEMP_MODELの行だけを読む（Phase35） */
bool fixture_load_temp_model(const char *filename) {
    FILE *fp = fopen(filename, "r");
    if (fp == NULL) {
        return false;   /* ファイルが無いことはfixture_applyがログに出しているため、ここでは出さない */
    }

    bool enabled = false;
    char line[FIXTURE_LINE_SIZE];
    while (fgets(line, sizeof(line), fp) != NULL) {
        char key[FIXTURE_LINE_SIZE];
        char str_value[FIXTURE_LINE_SIZE];
        if ((sscanf(line, "%63[^=]=%63s", key, str_value) != 2) || (strcmp(key, "TEMP_MODEL") != 0)) {
            continue;
        }
        if (strcmp(str_value, "ON") == 0) {
            enabled = true;
        } else if (strcmp(str_value, "OFF") == 0) {
            enabled = false;
        } else {
            /* ON/OFF以外の値は無視する */
        }
    }
    /* 読み込みモードのfcloseのため、失敗しても既読データの正しさに影響しない。戻り値は(void)で明示的に無視する（MISRA 17.7） */
    (void)fclose(fp);

    if (enabled) {
        log_print_leveled(LOG_INFO, "FIXTURE", "Temp model: ON");
    }
    return enabled;
}

/* センサごとの、@Nの行のキー（"SPEED"なら"SPEED@N="）と、読み込んだときのログに出す名前 */
static const char *const FIXTURE_STEP_KEY[SENSOR_COUNT]  = { "SPEED", "RPM", "TEMP" };
static const char *const FIXTURE_STEP_NAME[SENSOR_COUNT] = { "Speed", "RPM", "Temp" };

/* SPEED@N・RPM@N・TEMP@Nの値を解釈し、有効ならvalueに入れてtrueを返す。
   水温はTEMP=と同じくfixture_temp_valueで解釈し（OPEN・SHORTも使える）、
   車速・回転数はSPEED=・RPM=と同じく、数値に変換でき、値域内のときだけ有効とする */
static bool fixture_sensor_value(SensorId sensor, const char *str_value, uint16_t *value) {
    if (sensor == SENSOR_TEMP) {
        uint8_t temperature;
        if (!fixture_temp_value(str_value, &temperature)) {
            return false;
        }
        *value = temperature;
        return true;
    }

    int int_value;
    if ((sscanf(str_value, "%d", &int_value) != 1) || (!validate_in_range(sensor, int_value))) {
        return false;
    }
    *value = (uint16_t)int_value;
    return true;
}

/* "<キー>@N=値" の1行（例："TEMP@4=95"）を解釈し、有効ならfrom_sample・valueに入れてtrueを返す。
   キーはsensorのキーの直後に"@"と整数だけが続くものに限り（%cで余分な文字が残っていないかを見る）、Nは1以上とする */
static bool fixture_sensor_step_line(const char *line, SensorId sensor, int *from_sample, uint16_t *value) {
    char key[FIXTURE_LINE_SIZE];
    char str_value[FIXTURE_LINE_SIZE];
    int  n;
    char extra;

    if (sscanf(line, "%63[^=]=%63s", key, str_value) != 2) {
        return false;
    }
    size_t len = strlen(FIXTURE_STEP_KEY[sensor]);
    if ((strncmp(key, FIXTURE_STEP_KEY[sensor], len) != 0) || (key[len] != '@')) {
        return false;
    }
    if ((sscanf(&key[len + 1U], "%d%c", &n, &extra) != 1) || (n < 1)) {
        return false;
    }
    if (!fixture_sensor_value(sensor, str_value, value)) {
        return false;
    }

    *from_sample = n;
    return true;
}

/* fixture_load_ignitionと同じく、同じファイルをもう一度開いてsensorの@Nの行だけを読む。
   fixture_apply・fixture_load_ignitionは@Nの行を未知のキーとして無視するため、既存の動作は変わらない */
bool fixture_load_sensor_steps(FixtureSensorSteps *steps, SensorId sensor, const char *filename) {
    steps->count = 0U;

    FILE *fp = fopen(filename, "r");
    if (fp == NULL) {
        return false;   /* ファイルが無いことはfixture_applyがログに出しているため、ここでは出さない */
    }

    char line[FIXTURE_LINE_SIZE];
    while (fgets(line, sizeof(line), fp) != NULL) {
        int      from_sample;
        uint16_t value;
        if (!fixture_sensor_step_line(line, sensor, &from_sample, &value)) {
            continue;
        }

        /* 同じNが既にあれば上書きする（後勝ち）。無ければ空きがある間だけ足す */
        bool replaced = false;
        for (uint8_t i = 0U; i < steps->count; i++) {
            if (steps->from_sample[i] == from_sample) {
                steps->value[i] = value;
                replaced = true;
            }
        }
        if ((!replaced) && (steps->count < FIXTURE_SENSOR_STEP_MAX)) {
            steps->from_sample[steps->count] = from_sample;
            steps->value[steps->count]       = value;
            steps->count++;
        }
    }
    /* 読み込みモードのfcloseのため、失敗しても既読データの正しさに影響しない。戻り値は(void)で明示的に無視する（MISRA 17.7） */
    (void)fclose(fp);

    if (steps->count == 0U) {
        return false;
    }

    char msg[40];   /* "Speed changes loaded: 16" が収まるサイズ */
    (void)snprintf(msg, sizeof(msg), "%s changes loaded: %d", FIXTURE_STEP_NAME[sensor], (int)steps->count);
    log_print_leveled(LOG_INFO, "FIXTURE", msg);
    return true;
}

/* 行は書かれた順のまま持っているので、sample_index以下のNのうち一番大きいものを探す */
bool fixture_sensor_at(const FixtureSensorSteps *steps, int sample_index, uint16_t *value) {
    bool found = false;
    int  best  = 0;
    for (uint8_t i = 0U; i < steps->count; i++) {
        if ((steps->from_sample[i] <= sample_index) && (steps->from_sample[i] > best)) {
            best   = steps->from_sample[i];
            *value = steps->value[i];
            found  = true;
        }
    }
    return found;
}

/* 車速・水温はuint8_tなので、値域内（車速0〜120・水温は値域外の255まで）と分かっている値だけを入れている */
void fixture_apply_sensor_steps(const FixtureSensorSteps steps[SENSOR_COUNT], int sample_index, VehicleSensorData *data) {
    uint16_t value;
    if (fixture_sensor_at(&steps[SENSOR_SPEED], sample_index, &value)) {
        data->speed = (uint8_t)value;
    }
    if (fixture_sensor_at(&steps[SENSOR_RPM], sample_index, &value)) {
        data->rpm = value;
    }
    if (fixture_sensor_at(&steps[SENSOR_TEMP], sample_index, &value)) {
        data->temperature = (uint8_t)value;
    }
}

/* "IGNITION@N=ON/OFF" の1行を解釈し、有効ならfrom_sample・stateに入れてtrueを返す。
   キーの決め方はTEMP@N等と同じ。値はIGNITION=と同じく、ON/OFFを厳密に比べる */
static bool fixture_ignition_step_line(const char *line, int *from_sample, IgnitionState *state) {
    char key[FIXTURE_LINE_SIZE];
    char str_value[FIXTURE_LINE_SIZE];
    int  n;
    char extra;

    if (sscanf(line, "%63[^=]=%63s", key, str_value) != 2) {
        return false;
    }
    if ((sscanf(key, "IGNITION@%d%c", &n, &extra) != 1) || (n < 1)) {
        return false;
    }
    if (strcmp(str_value, "ON") == 0) {
        *state = IGNITION_ON;
    } else if (strcmp(str_value, "OFF") == 0) {
        *state = IGNITION_OFF;
    } else {
        return false;
    }

    *from_sample = n;
    return true;
}

/* TEMP@N等と同じく、同じファイルをもう一度開いてIGNITION@N行だけを読む。
   fixture_load_ignitionは"IGNITION"と完全に一致するキーしか読まないため、IGNITION@Nの行に影響されない。
   読み込みと後勝ちの処理はfixture_load_sensor_stepsと同じ形だが、持つ値がセンサの値ではなくON/OFFで、
   同じ形の処理は2か所（センサの値・イグニッション）なので共通化しない（Day88でセンサの値の3つは1つにした） */
bool fixture_load_ignition_steps(FixtureIgnitionSteps *steps, const char *filename) {
    steps->count = 0U;

    FILE *fp = fopen(filename, "r");
    if (fp == NULL) {
        return false;   /* ファイルが無いことはfixture_applyがログに出しているため、ここでは出さない */
    }

    char line[FIXTURE_LINE_SIZE];
    while (fgets(line, sizeof(line), fp) != NULL) {
        int           from_sample;
        IgnitionState state;
        if (!fixture_ignition_step_line(line, &from_sample, &state)) {
            continue;
        }

        bool replaced = false;
        for (uint8_t i = 0U; i < steps->count; i++) {
            if (steps->from_sample[i] == from_sample) {
                steps->state[i] = state;
                replaced = true;
            }
        }
        if ((!replaced) && (steps->count < FIXTURE_IGNITION_STEP_MAX)) {
            steps->from_sample[steps->count] = from_sample;
            steps->state[steps->count]       = state;
            steps->count++;
        }
    }
    /* 読み込みモードのfcloseのため、失敗しても既読データの正しさに影響しない。戻り値は(void)で明示的に無視する（MISRA 17.7） */
    (void)fclose(fp);

    if (steps->count == 0U) {
        return false;
    }

    char msg[40];   /* "Ignition changes loaded: 16" が収まるサイズ */
    (void)snprintf(msg, sizeof(msg), "Ignition changes loaded: %d", (int)steps->count);
    log_print_leveled(LOG_INFO, "FIXTURE", msg);
    return true;
}

/* 決め方はfixture_sensor_atと同じ */
bool fixture_ignition_at(const FixtureIgnitionSteps *steps, int sample_index, IgnitionState *state) {
    bool found = false;
    int  best  = 0;
    for (uint8_t i = 0U; i < steps->count; i++) {
        if ((steps->from_sample[i] <= sample_index) && (steps->from_sample[i] > best)) {
            best   = steps->from_sample[i];
            *state = steps->state[i];
            found  = true;
        }
    }
    return found;
}
