/* インクルードガード */
#ifndef FIXTURE_H
#define FIXTURE_H

#include <stdbool.h>  /* bool を使うために必要 */
#include "sensor.h"   /* VehicleSensorData を参照するために必要 */
#include "ignition.h" /* IgnitionState を参照するために必要 */

/* 固定値注入ファイルのデフォルトのファイル名 */
#define FIXTURE_FILENAME "fixture.txt"

/* TEMP=・TEMP@N=にOPEN・SHORTと書いたときの水温（Phase27）。
   実車の水温センサは、断線すると低い側・短絡すると高い側の、ありえない値になる。
   それを再現するため、値域（validate.cの25〜130℃）の外の値にする */
#define FIXTURE_TEMP_OPEN  0U     /* 断線：低い側の値域外 */
#define FIXTURE_TEMP_SHORT 255U   /* 短絡：高い側の値域外（uint8_tの最大値） */

/* 指定したファイルをKEY=VALUE形式（MODE=FIXED/RANDOM, SPEED=, RPM=, TEMP=）で読み込む。
   TEMP=には数値のほか、OPEN・SHORTも書ける（値域外の値として入れる）。
   MODE=FIXEDであれば、指定されたセンサ値をdataに反映してtrueを返す
   （SPEED/RPM/TEMPのうち指定の無いキーはdataの値をそのまま保持する）。
   ファイルが無い場合・MODE=RANDOMの場合・MODE行が無い場合はdataを変更せずfalseを返す
   （呼び出し側はsensor_updateによるランダム動作を使う） */
bool fixture_apply(VehicleSensorData *data, const char *filename);

/* 指定したファイルからIGNITION行（IGNITION=ON/OFF）だけを読み込む（Phase25）。
   有効な行があれば最後に書かれた値をstateに入れてtrueを返す（MODEの値には関係しない）。
   ファイルが無い場合・IGNITION行が無い場合・値がON/OFF以外の場合はstateを変更せずfalseを返す
   （呼び出し側はignition_updateによるランダム動作を使う） */
bool fixture_load_ignition(IgnitionState *state, const char *filename);

/* 指定したファイルにTEMP_MODEL=ONの行があればtrueを返す（Phase35）。水温を固定値ではなく、水温のモデル（plant.c）で
   決める指定。TEMP=の値は最初の水温として使い、TEMP@N=の行は、その秒からの水温センサの読み値の差し替えとして使う。
   TEMP_MODEL=OFFの行・ON/OFF以外の値・行が無い・ファイルが無い場合はfalseを返す（ON/OFFの行が2つ以上あれば後勝ち） */
bool fixture_load_temp_model(const char *filename);

/* SPEED@N・RPM@N・TEMP@N=値 の行を、センサごとに覚えておける数。冷却ファンのON/OFFを確かめる流れ（数回の上下）に足りる数にする */
#define FIXTURE_SENSOR_STEP_MAX 16U

/* 実行の途中でセンサの値を変える指定（SPEED@N=値・RPM@N=値・TEMP@N=値：N秒目のサンプル以降は、その値にする）。
   1つのセンサにつき1つ使う。最初は水温だけ（TEMP@N）だったが、車速・回転数の復帰を確かめるため、
   同じ仕組みを3つ写さずに、センサの値の分を1つにした（Day88）。値の読み方だけがセンサごとに違う。
   センサ値は1秒に1回しか読まないので、ミリ秒ではなくサンプル番号で指定する。
   実時間版・仮想時間版のどちらでも、同じサンプルで同じ値になる */
typedef struct {
    uint8_t  count;
    int      from_sample[FIXTURE_SENSOR_STEP_MAX];   /* N（1始まりのサンプル番号） */
    uint16_t value[FIXTURE_SENSOR_STEP_MAX];         /* その値（回転数の6000が入るようuint16_tにする） */
} FixtureSensorSteps;

/* 指定したファイルからsensorの@Nの行（SPEED@N・RPM@N・TEMP@N）だけを読み込み、stepsに入れる（MODEの値には関係しない。
   固定値を使うかどうかはfixture_applyの戻り値で呼び出し側が決める）。
   水温の値はTEMP=と同じく、数値のほかOPEN・SHORTも書ける。車速・回転数は数値だけ。
   Nが1以上の整数でない行・値域外の数値の行は無視する。同じNが2回あれば後に書かれた値を使う。
   FIXTURE_SENSOR_STEP_MAXを超えた分は無視する。ファイルが無い場合・行が無い場合はcount=0にしてfalseを返す */
bool fixture_load_sensor_steps(FixtureSensorSteps *steps, SensorId sensor, const char *filename);

/* sample_indexのサンプルで使う値をvalueに入れてtrueを返す。sample_index以下で一番大きいNの値を使う。
   当てはまる行が無ければvalueを変更せずfalseを返す（呼び出し側はSPEED=・RPM=・TEMP=の値をそのまま使う） */
bool fixture_sensor_at(const FixtureSensorSteps *steps, int sample_index, uint16_t *value);

/* sample_indexのサンプルで使う車速・回転数・水温を、steps（SensorIdの順に3つ）に従ってdataへ入れる。
   当てはまる行が無いセンサは、dataの値を変えない */
void fixture_apply_sensor_steps(const FixtureSensorSteps steps[SENSOR_COUNT], int sample_index, VehicleSensorData *data);

/* IGNITION@N=ON/OFF の行を覚えておける数 */
#define FIXTURE_IGNITION_STEP_MAX 16U

/* 実行の途中でイグニッションを切り替える指定（IGNITION@N=ON/OFF：N秒目のサンプル以降は、その状態にする）。
   決め方はTEMP@N等と同じ。エンジンを切っている間の動きと、かけ直したときの動きを、決まった秒で再現するため。
   値がセンサの値ではなくON/OFFなので、FixtureSensorStepsには入れずに分けている */
typedef struct {
    uint8_t       count;
    int           from_sample[FIXTURE_IGNITION_STEP_MAX];   /* N（1始まりのサンプル番号） */
    IgnitionState state[FIXTURE_IGNITION_STEP_MAX];
} FixtureIgnitionSteps;

/* 指定したファイルからIGNITION@N=ON/OFFの行だけを読み込み、stepsに入れる。
   使うのはIGNITION=の行でイグニッションを固定したとき（fixture_load_ignitionがtrueのとき）だけで、
   固定しないランダム動作には混ぜない。不正な行の扱い・後勝ち・上限はTEMP@N等と同じ */
bool fixture_load_ignition_steps(FixtureIgnitionSteps *steps, const char *filename);

/* sample_indexのサンプルで使うイグニッションの状態をstateに入れてtrueを返す。決め方はfixture_sensor_atと同じ。
   当てはまる行が無ければstateを変更せずfalseを返す（呼び出し側はIGNITION=の状態をそのまま使う） */
bool fixture_ignition_at(const FixtureIgnitionSteps *steps, int sample_index, IgnitionState *state);

#endif /* FIXTURE_H */
