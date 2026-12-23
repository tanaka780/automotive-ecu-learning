#include "unity.h"
#include "plant.h"
#include "fan_ctrl.h"

void setUp(void) {}
void tearDown(void) {}

/* 期待値は、手で計算した値（2000rpmで+2.0℃、ファン100%で-6.0℃、100km/hで-1.0℃）を書く。
   plant.hの係数を変えたら、ここも計算し直す */

/* 停車・エンジンON・ファン停止の入力を作る */
static PlantInput make_input(uint16_t rpm) {
    PlantInput input = { .engine_on = true, .rpm = rpm, .speed = 0U, .fan_percent = 0U };
    return input;
}

/* 回転数の分だけ上がる */
static void test_heat_by_rpm(void) {
    Plant plant;
    PlantInput input = make_input(2000U);
    plant_init(&plant, 90U);
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_INT_MESSAGE(920, plant.temp_x10, "2000rpmなら1秒で2.0℃上がる");
}

/* 1℃より小さい変化を失わない。読む値は切り捨てる */
static void test_small_change_is_kept(void) {
    Plant plant;
    PlantInput input = make_input(800U);
    plant_init(&plant, 90U);
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(90U, plant_get_temp(&plant), "90.8℃は90と読む");
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(91U, plant_get_temp(&plant), "91.6℃は91と読む");
}

/* ファンの割合の分だけ下がる。100を超える割合は100として扱う */
static void test_cool_by_fan(void) {
    Plant plant;
    PlantInput input = make_input(2000U);

    input.fan_percent = 100U;
    plant_init(&plant, 90U);
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_INT_MESSAGE(860, plant.temp_x10, "100%なら +2.0 - 6.0");

    input.fan_percent = 50U;
    plant_init(&plant, 90U);
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_INT_MESSAGE(890, plant.temp_x10, "50%なら +2.0 - 3.0");

    input.fan_percent = 255U;
    plant_init(&plant, 90U);
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_INT_MESSAGE(860, plant.temp_x10, "255%は100%と同じ");
}

/* 走行風の分だけ下がる */
static void test_cool_by_wind(void) {
    Plant plant;
    PlantInput input = make_input(2000U);
    input.speed = 100U;
    plant_init(&plant, 90U);
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_INT_MESSAGE(910, plant.temp_x10, "100km/hなら +2.0 - 1.0");
}

/* エンジンを切っている間は、回転数とファンの割合が残っていても使わない。走行風だけが効く */
static void test_engine_off(void) {
    Plant plant;
    PlantInput input = { .engine_on = false, .rpm = 2000U, .speed = 0U, .fan_percent = 100U };
    plant_init(&plant, 90U);
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_INT_MESSAGE(900, plant.temp_x10, "停車中なら変わらない");
    input.speed = 100U;
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_INT_MESSAGE(890, plant.temp_x10, "走行風の分だけ下がる");
}

/* 下限・上限で止まる */
static void test_limits(void) {
    Plant plant;
    PlantInput input = make_input(6000U);

    plant_init(&plant, 129U);
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(130U, plant_get_temp(&plant), "上限で止まる");

    input.rpm = 800U;
    input.fan_percent = 100U;
    plant_init(&plant, 26U);
    plant_step(&plant, &input);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(25U, plant_get_temp(&plant), "下限で止まる");

    plant_init(&plant, 0U);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(25U, plant_get_temp(&plant), "初期値も下限に収める");
    plant_init(&plant, 255U);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(130U, plant_get_temp(&plant), "初期値も上限に収める");
}

/* 故障が無くファンを回しているのに、オーバーヒートへ上がり続けることがない（最大の6000rpm・停車中） */
static void test_fan_can_hold_max_rpm(void) {
    Plant plant;
    PlantInput input = make_input(6000U);
    input.fan_percent = 100U;
    plant_init(&plant, 95U);
    for (int i = 0; i < 60; i++) {
        plant_step(&plant, &input);
    }
    TEST_ASSERT_TRUE_MESSAGE(plant.temp_x10 <= 950, "ファンが回っていれば95℃より上がらない");
}

/* 今のON/OFFの判断（fan_ctrl.c）とつなぐと、水温が上下し続ける。
   CANを通る遅れとmain.cのつなぎ方は、ここでは確かめられない */
static void test_on_off_control_cycles(void) {
    static const uint8_t expected[12] = { 90U, 92U, 94U, 96U, 92U, 88U, 90U, 92U, 94U, 96U, 92U, 88U };
    Plant plant;
    PlantInput input = make_input(2000U);
    FanState fan = FAN_OFF;

    plant_init(&plant, 90U);
    for (int i = 0; i < 12; i++) {
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(expected[i], plant_get_temp(&plant), "96℃まで上がり、88℃まで下がる");
        fan = fan_ctrl_decide(plant_get_temp(&plant), fan);
        input.fan_percent = (fan == FAN_ON) ? 100U : 0U;
        plant_step(&plant, &input);
    }
}

/* 閾値を行き過ぎるのは、次の判断までの1秒分だけ。上は「ON閾値+1秒で上がる分」未満、
   下は「OFF閾値の1つ上-1秒で下がる分」以上に収まる。水温を1℃単位に切り捨てて判断するため、
   下は90.9℃までがOFFになり、ONのままなのは91.0℃以上 */
static void test_on_off_control_stays_in_range(void) {
    for (int rpm = 800; rpm <= 5000; rpm += 200) {
        int rise = rpm / 100;
        int fall = 60 - rise;
        int upper = ((int)FAN_ON_TEMP * 10) + rise;
        int lower = (((int)FAN_OFF_TEMP + 1) * 10) - fall;
        int switches = 0;
        Plant plant;
        PlantInput input = make_input((uint16_t)rpm);
        FanState fan = FAN_OFF;

        plant_init(&plant, 91U);
        for (int i = 0; i < 300; i++) {
            FanState next = fan_ctrl_decide(plant_get_temp(&plant), fan);
            if (next != fan) {
                switches++;
            }
            fan = next;
            input.fan_percent = (fan == FAN_ON) ? 100U : 0U;
            plant_step(&plant, &input);
            TEST_ASSERT_TRUE_MESSAGE(plant.temp_x10 < upper, "上の行き過ぎは1秒分まで");
            TEST_ASSERT_TRUE_MESSAGE(plant.temp_x10 >= lower, "下の行き過ぎは1秒分まで");
        }
        TEST_ASSERT_TRUE_MESSAGE(switches >= 4, "ON/OFFを繰り返している");
    }
}

/* ONの間の割合を表で決めると、2000rpm以上では水温が91〜100℃に落ち着き、ON/OFFを繰り返さなくなる。
   落ち着くまでの最初の100秒は見ない */
static void test_map_control_settles(void) {
    static const uint8_t speeds[3] = { 0U, 50U, 100U };
    for (int s = 0; s < 3; s++) {
        for (int rpm = 2000; rpm <= 6000; rpm += 500) {
            Plant plant;
            PlantInput input = make_input((uint16_t)rpm);
            FanState fan = FAN_OFF;
            input.speed = speeds[s];

            plant_init(&plant, 90U);
            for (int i = 0; i < 300; i++) {
                uint8_t temp = plant_get_temp(&plant);
                fan = fan_ctrl_decide(temp, fan);
                if (i >= 100) {
                    TEST_ASSERT_TRUE_MESSAGE((temp >= 91U) && (temp <= 100U), "91〜100℃に収まる");
                    TEST_ASSERT_EQUAL_MESSAGE(FAN_ON, fan, "ファンは回ったまま");
                }
                input.fan_percent = (fan == FAN_ON) ? fan_ctrl_percent(temp, input.speed) : 0U;
                plant_step(&plant, &input);
            }
        }
    }
}

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_heat_by_rpm);
    RUN_TEST(test_small_change_is_kept);
    RUN_TEST(test_cool_by_fan);
    RUN_TEST(test_cool_by_wind);
    RUN_TEST(test_engine_off);
    RUN_TEST(test_limits);
    RUN_TEST(test_fan_can_hold_max_rpm);
    RUN_TEST(test_on_off_control_cycles);
    RUN_TEST(test_on_off_control_stays_in_range);
    RUN_TEST(test_map_control_settles);

    return UNITY_END();
}
