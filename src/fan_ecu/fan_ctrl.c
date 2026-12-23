#include "fan_ctrl.h"

/* ON閾値以上ならON、OFF閾値以下ならOFF、その間は前回の要求を保つ（ヒステリシス）。
   閾値付近で水温が上下しても、ON/OFFを繰り返さないようにするため */
FanState fan_ctrl_decide(uint8_t temp, FanState current) {
    if (temp >= FAN_ON_TEMP) {
        return FAN_ON;
    }
    if (temp <= FAN_OFF_TEMP) {
        return FAN_OFF;
    }
    return current;
}

/* 表の1つの軸の点の数。水温・車速とも3点なので、補間の関数を両方に使える */
#define FAN_MAP_POINTS 3

/* 軸の点xs（小さい順）での値ysから、xでの値を直線で補間する。軸の外は端の値にする。
   2点の値に、反対側の点までの距離を重みとして掛けて足し、最後に1回だけ割る
   （先に割ると小数が消える。値の差を使わないので、下がっていく並びでも負の数の割り算にならない） */
static int fan_map_interpolate(int x, const int xs[FAN_MAP_POINTS], const int ys[FAN_MAP_POINTS]) {
    if (x <= xs[0]) {
        return ys[0];
    }
    for (int i = 1; i < FAN_MAP_POINTS; i++) {
        if (x <= xs[i]) {
            return ((ys[i - 1] * (xs[i] - x)) + (ys[i] * (x - xs[i - 1]))) / (xs[i] - xs[i - 1]);
        }
    }
    return ys[FAN_MAP_POINTS - 1];
}

/* 水温ごとに車速の方向へ補間してから、その3つの値を水温の方向へ補間する */
uint8_t fan_ctrl_percent(uint8_t temp, uint8_t speed) {
    static const int temp_axis[FAN_MAP_POINTS]  = { 90, 95, 100 };   /* 水温 [℃] */
    static const int speed_axis[FAN_MAP_POINTS] = { 0, 40, 80 };     /* 車速 [km/h] */
    /* 割合 [%]。車速が高いほど走行風で冷えるので下げる。注意の段階に入る手前の100℃では、車速によらず100%にする */
    static const int percent[FAN_MAP_POINTS][FAN_MAP_POINTS] = {
        {  20,  15,  10 },   /* 90℃ */
        {  60,  50,  40 },   /* 95℃ */
        { 100, 100, 100 },   /* 100℃ */
    };

    int by_temp[FAN_MAP_POINTS];
    for (int i = 0; i < FAN_MAP_POINTS; i++) {
        by_temp[i] = fan_map_interpolate((int)speed, speed_axis, percent[i]);
    }
    int result = fan_map_interpolate((int)temp, temp_axis, by_temp);
    return (uint8_t)result;
}
