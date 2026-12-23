#include "plant.h"

/* 水温を下限・上限の中に収める */
static int plant_clamp(int temp_x10) {
    if (temp_x10 < PLANT_TEMP_MIN_X10) {
        return PLANT_TEMP_MIN_X10;
    }
    if (temp_x10 > PLANT_TEMP_MAX_X10) {
        return PLANT_TEMP_MAX_X10;
    }
    return temp_x10;
}

void plant_init(Plant *plant, uint8_t temp) {
    plant->temp_x10 = plant_clamp((int)temp * 10);
}

void plant_step(Plant *plant, const PlantInput *input) {
    int heat     = 0;   /* 回転数で上がる分 [0.1℃] */
    int fan_cool = 0;   /* ファンで下がる分 [0.1℃] */

    if (input->engine_on) {
        int percent = (input->fan_percent > 100U) ? 100 : (int)input->fan_percent;
        heat     = (int)input->rpm / PLANT_RPM_PER_X10;
        fan_cool = (PLANT_FAN_COOL_X10 * percent) / 100;   /* 先に割ると0になるので、掛けてから割る */
    }
    /* 走行風は、エンジンを切っても車が動いていれば当たる */
    int wind_cool = (int)input->speed / PLANT_SPEED_PER_X10;

    plant->temp_x10 = plant_clamp(plant->temp_x10 + heat - fan_cool - wind_cool);
}

uint8_t plant_get_temp(const Plant *plant) {
    int temp = plant->temp_x10 / 10;
    return (uint8_t)temp;
}
