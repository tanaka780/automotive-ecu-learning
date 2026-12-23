#include "unity.h"
#include "fan_ctrl.h"

void setUp(void) {}
void tearDown(void) {}

/* 閾値の値そのものは書かず、FAN_ON_TEMP/FAN_OFF_TEMPとその±1で境界を確かめる
   （閾値を調整してもテストを書き直さずに済むようにする） */

/* OFFの状態からは、ON閾値に届くまでOFFのまま（閾値の間の下端・上端とも） */
static void test_off_stays_off_below_on_threshold(void) {
    TEST_ASSERT_EQUAL_MESSAGE(FAN_OFF, fan_ctrl_decide(FAN_OFF_TEMP + 1U, FAN_OFF), "閾値の間の下端ではOFFのまま");
    TEST_ASSERT_EQUAL_MESSAGE(FAN_OFF, fan_ctrl_decide(FAN_ON_TEMP - 1U, FAN_OFF), "ON閾値の1つ下ではOFFのまま");
}

/* OFFの状態から、ON閾値ちょうどでONになる */
static void test_off_turns_on_at_on_threshold(void) {
    TEST_ASSERT_EQUAL_MESSAGE(FAN_ON, fan_ctrl_decide(FAN_ON_TEMP, FAN_OFF), "ON閾値ちょうどでONになる");
}

/* ONの状態からは、OFF閾値に届くまでONのまま（閾値の間の下端・上端とも） */
static void test_on_stays_on_above_off_threshold(void) {
    TEST_ASSERT_EQUAL_MESSAGE(FAN_ON, fan_ctrl_decide(FAN_ON_TEMP - 1U, FAN_ON), "閾値の間の上端ではONのまま");
    TEST_ASSERT_EQUAL_MESSAGE(FAN_ON, fan_ctrl_decide(FAN_OFF_TEMP + 1U, FAN_ON), "OFF閾値の1つ上ではONのまま");
}

/* ONの状態から、OFF閾値ちょうどでOFFになる */
static void test_on_turns_off_at_off_threshold(void) {
    TEST_ASSERT_EQUAL_MESSAGE(FAN_OFF, fan_ctrl_decide(FAN_OFF_TEMP, FAN_ON), "OFF閾値ちょうどでOFFになる");
}

/* 閾値の外側では、前回の要求に関係なく決まる（uint8_tの両端も含む） */
static void test_outside_thresholds_ignore_current(void) {
    TEST_ASSERT_EQUAL_MESSAGE(FAN_OFF, fan_ctrl_decide(FAN_OFF_TEMP, FAN_OFF), "OFF閾値ちょうどでOFFのまま");
    TEST_ASSERT_EQUAL_MESSAGE(FAN_ON, fan_ctrl_decide(FAN_ON_TEMP, FAN_ON), "ON閾値ちょうどでONのまま");
    TEST_ASSERT_EQUAL_MESSAGE(FAN_OFF, fan_ctrl_decide(0U, FAN_ON), "0ではOFF");
    TEST_ASSERT_EQUAL_MESSAGE(FAN_ON, fan_ctrl_decide(255U, FAN_OFF), "255ではON");
}

/* 水温が上がって下がる一巡で、OFF→ON→ON→ON→OFFになる（閾値付近でON/OFFを繰り返さない） */
static void test_full_cycle(void) {
    FanState state = FAN_OFF;

    state = fan_ctrl_decide(FAN_OFF_TEMP - 5U, state);
    TEST_ASSERT_EQUAL_MESSAGE(FAN_OFF, state, "低い水温ではOFF");
    state = fan_ctrl_decide(FAN_ON_TEMP, state);
    TEST_ASSERT_EQUAL_MESSAGE(FAN_ON, state, "ON閾値でON");
    state = fan_ctrl_decide(FAN_ON_TEMP - 2U, state);
    TEST_ASSERT_EQUAL_MESSAGE(FAN_ON, state, "閾値の間に下がってもON");
    state = fan_ctrl_decide(FAN_OFF_TEMP + 1U, state);
    TEST_ASSERT_EQUAL_MESSAGE(FAN_ON, state, "OFF閾値の1つ上でもON");
    state = fan_ctrl_decide(FAN_OFF_TEMP, state);
    TEST_ASSERT_EQUAL_MESSAGE(FAN_OFF, state, "OFF閾値でOFF");
}

/* ここから割合の表（fan_ctrl_percent、Phase35）。期待値は表の値と、手で計算した値を書く */

/* 表の9点では、表の値そのものになる */
static void test_percent_on_points(void) {
    static const uint8_t temps[3]  = { 90U, 95U, 100U };
    static const uint8_t speeds[3] = { 0U, 40U, 80U };
    static const uint8_t expected[3][3] = { { 20U, 15U, 10U }, { 60U, 50U, 40U }, { 100U, 100U, 100U } };
    for (int t = 0; t < 3; t++) {
        for (int s = 0; s < 3; s++) {
            TEST_ASSERT_EQUAL_UINT8_MESSAGE(expected[t][s], fan_ctrl_percent(temps[t], speeds[s]), "表の点の値");
        }
    }
}

/* 表の間は補間し、小数は切り捨てる */
static void test_percent_between_points(void) {
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(36U, fan_ctrl_percent(92U, 0U), "水温の間: (20*3+60*2)/5");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(55U, fan_ctrl_percent(95U, 20U), "車速の間: (60*20+50*20)/40");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(12U, fan_ctrl_percent(90U, 60U), "車速の間: 12.5は12に切り捨てる");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(32U, fan_ctrl_percent(92U, 20U), "両方の間: (17*3+55*2)/5=32.2");
}

/* 表の外は端の値にする（uint8_tの両端も含む） */
static void test_percent_outside_points(void) {
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(20U, fan_ctrl_percent(89U, 0U), "水温が表より下");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(20U, fan_ctrl_percent(0U, 0U), "水温が0");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(100U, fan_ctrl_percent(101U, 0U), "水温が表より上");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(100U, fan_ctrl_percent(255U, 255U), "水温も車速も255");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(40U, fan_ctrl_percent(95U, 81U), "車速が表より上");
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(40U, fan_ctrl_percent(95U, 255U), "車速が255");
}

/* どの入力でも100%を超えず、水温が上がって割合が下がることも、車速が上がって割合が上がることもない */
static void test_percent_never_reverses(void) {
    for (int t = 0; t <= 255; t++) {
        for (int s = 0; s <= 255; s++) {
            uint8_t now = fan_ctrl_percent((uint8_t)t, (uint8_t)s);
            TEST_ASSERT_TRUE_MESSAGE(now <= 100U, "100%を超えない");
            if (t > 0) {
                TEST_ASSERT_TRUE_MESSAGE(now >= fan_ctrl_percent((uint8_t)(t - 1), (uint8_t)s), "水温が上がれば下がらない");
            }
            if (s > 0) {
                TEST_ASSERT_TRUE_MESSAGE(now <= fan_ctrl_percent((uint8_t)t, (uint8_t)(s - 1)), "車速が上がれば上がらない");
            }
        }
    }
}

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_off_stays_off_below_on_threshold);
    RUN_TEST(test_off_turns_on_at_on_threshold);
    RUN_TEST(test_on_stays_on_above_off_threshold);
    RUN_TEST(test_on_turns_off_at_off_threshold);
    RUN_TEST(test_outside_thresholds_ignore_current);
    RUN_TEST(test_full_cycle);
    RUN_TEST(test_percent_on_points);
    RUN_TEST(test_percent_between_points);
    RUN_TEST(test_percent_outside_points);
    RUN_TEST(test_percent_never_reverses);

    return UNITY_END();
}
