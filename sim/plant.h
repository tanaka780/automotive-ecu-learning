/* インクルードガード */
#ifndef PLANT_H
#define PLANT_H

#include <stdint.h>
#include <stdbool.h>

/* 水温のモデル（Phase35）。ファン制御ECUが制御する相手（エンジンと冷却水）の役をする。
   1秒ごとに「回転数で上がる分 - ファンで下がる分 - 走行風で下がる分」だけ水温を変える。
   20秒の実行の中でファンのON/OFFの繰り返しが見えるよう、実車より速く変わる値にしている。
   ここで持つのは本当の水温で、水温センサの読み値（断線・短絡のときの値）は扱わない */

/* 水温の下限・上限 [0.1℃]。validate.cの水温の値域（25〜130℃）に合わせる。
   足し引きだけの式では外気温に近づいて止まる動きを表せないため、ここで止める */
#define PLANT_TEMP_MIN_X10 250
#define PLANT_TEMP_MAX_X10 1300

/* ファンを100%で回したときに1秒で下がる分 [0.1℃]。6000rpm（1秒に6.0℃上がる）でも、
   ファンを回していれば水温が上がり続けない大きさにする */
#define PLANT_FAN_COOL_X10 60

/* この回転数ごとに、1秒で0.1℃上がる（2000rpmで2.0℃） */
#define PLANT_RPM_PER_X10 100

/* この車速ごとに、1秒で0.1℃下がる（100km/hで1.0℃） */
#define PLANT_SPEED_PER_X10 10

/* 1℃より小さい変化を切り捨てて失わないよう、0.1℃単位の整数で持つ */
typedef struct {
    int temp_x10;   /* 本当の水温 [0.1℃] */
} Plant;

/* 1秒分の計算に使う入力 */
typedef struct {
    bool     engine_on;     /* falseなら発熱は0、ファンは止まっているものとして計算する */
    uint16_t rpm;           /* 回転数 [rpm] */
    uint8_t  speed;         /* 車速 [km/h] */
    uint8_t  fan_percent;   /* ファンを回す割合 [%]。100を超える値は100として扱う */
} PlantInput;

/* 水温をtemp [℃]にする。下限・上限の外の値は、下限・上限にする */
void plant_init(Plant *plant, uint8_t temp);

/* 水温を1秒分進める */
void plant_step(Plant *plant, const PlantInput *input);

/* 今の水温を1℃単位で返す（小数は切り捨て） */
uint8_t plant_get_temp(const Plant *plant);

#endif /* PLANT_H */
