#include "unity.h"
#include "meter_lamp.h"

void setUp(void) {}
void tearDown(void) {}

/* テストで使う警告灯データ。異常なし・各ビットだけ1 */
static const CanFaultStatus NO_FAULT   = { .fault_speed = false, .fault_rpm = false, .fault_temp = false, .overheat = false };
static const CanFaultStatus SPEED_BIT  = { .fault_speed = true,  .fault_rpm = false, .fault_temp = false, .overheat = false };
static const CanFaultStatus RPM_BIT    = { .fault_speed = false, .fault_rpm = true,  .fault_temp = false, .overheat = false };
static const CanFaultStatus TEMP_BIT   = { .fault_speed = false, .fault_rpm = false, .fault_temp = true,  .overheat = false };
static const CanFaultStatus HOT_BIT    = { .fault_speed = false, .fault_rpm = false, .fault_temp = false, .overheat = true };

/* 始動の確認を終えた状態（1000msに最初の判断をし、確認の時間が過ぎた時刻）を作る */
#define T0        1000U
#define AFTER_CHK (T0 + METER_LAMP_CHECK_MS)

static void start_and_finish_check(MeterLampState *st) {
    meter_lamp_init(st);
    (void)meter_lamp_update(st, &NO_FAULT, false, T0);
    (void)meter_lamp_update(st, &NO_FAULT, false, AFTER_CHK);
}

/* init直後は、2つとも消えている */
static void test_init_all_off(void) {
    MeterLampState st;
    meter_lamp_init(&st);
    TEST_ASSERT_FALSE_MESSAGE(st.lamps.engine, "init直後はエンジン警告灯が消えている");
    TEST_ASSERT_FALSE_MESSAGE(st.lamps.temp, "init直後は水温警告灯が消えている");
}

/* エンジンをかけてから3秒間は、異常が無くても2つとも点き、3秒たったら受け取った通知に従う */
static void test_check_lights_all_for_3_seconds(void) {
    MeterLampState st;
    meter_lamp_init(&st);
    TEST_ASSERT_TRUE_MESSAGE(meter_lamp_update(&st, &NO_FAULT, false, T0), "最初の判断で灯が変わる（消→点）");
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.engine && st.lamps.temp, "確認の間は2つとも点く");
    TEST_ASSERT_FALSE_MESSAGE(meter_lamp_update(&st, &NO_FAULT, false, AFTER_CHK - 1U), "3秒の1ms前は変わらない");
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.engine && st.lamps.temp, "3秒の1ms前も2つとも点いたまま");
    TEST_ASSERT_TRUE_MESSAGE(meter_lamp_update(&st, &NO_FAULT, false, AFTER_CHK), "3秒たったら灯が変わる");
    TEST_ASSERT_FALSE_MESSAGE(st.lamps.engine || st.lamps.temp, "異常が無ければ2つとも消える");
}

/* 確認の間に起きた異常は、確認が終わった後も点いたまま（もう一方は消える） */
static void test_fault_during_check_stays_lit(void) {
    MeterLampState st;
    meter_lamp_init(&st);
    (void)meter_lamp_update(&st, &NO_FAULT, false, T0);
    (void)meter_lamp_update(&st, &SPEED_BIT, false, T0 + 1000U);
    TEST_ASSERT_TRUE_MESSAGE(meter_lamp_update(&st, &SPEED_BIT, false, AFTER_CHK), "確認が終わると、水温警告灯だけが消える");
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.engine, "確認の間に起きた確定異常で、エンジン警告灯は点いたまま");
    TEST_ASSERT_FALSE_MESSAGE(st.lamps.temp, "水温警告灯は消える");
}

/* エンジン警告灯は、車速・回転数・水温のどの確定異常でも点き、無くなれば消える。水温警告灯は点かない */
static void test_engine_lamp_follows_fault_bits(void) {
    const CanFaultStatus *bits[] = { &SPEED_BIT, &RPM_BIT, &TEMP_BIT };
    for (size_t i = 0U; i < (sizeof(bits) / sizeof(bits[0])); i++) {
        MeterLampState st;
        start_and_finish_check(&st);
        TEST_ASSERT_TRUE_MESSAGE(meter_lamp_update(&st, bits[i], false, AFTER_CHK + 200U), "確定異常で灯が変わる");
        TEST_ASSERT_TRUE_MESSAGE(st.lamps.engine, "確定異常でエンジン警告灯が点く");
        TEST_ASSERT_FALSE_MESSAGE(st.lamps.temp, "確定異常だけでは水温警告灯は点かない（水温センサの故障も含む）");
        TEST_ASSERT_TRUE_MESSAGE(meter_lamp_update(&st, &NO_FAULT, false, AFTER_CHK + 400U), "確定異常が無くなると変わる");
        TEST_ASSERT_FALSE_MESSAGE(st.lamps.engine, "確定異常が無くなるとエンジン警告灯が消える");
    }
}

/* 水温警告灯は、高温の通知だけで点き、解除されれば消える。エンジン警告灯は点かない */
static void test_temp_lamp_follows_overheat(void) {
    MeterLampState st;
    start_and_finish_check(&st);
    TEST_ASSERT_TRUE_MESSAGE(meter_lamp_update(&st, &HOT_BIT, false, AFTER_CHK + 200U), "高温の通知で灯が変わる");
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.temp, "高温の通知で水温警告灯が点く");
    TEST_ASSERT_FALSE_MESSAGE(st.lamps.engine, "高温の通知だけではエンジン警告灯は点かない");
    TEST_ASSERT_TRUE_MESSAGE(meter_lamp_update(&st, &NO_FAULT, false, AFTER_CHK + 400U), "解除で灯が変わる");
    TEST_ASSERT_FALSE_MESSAGE(st.lamps.temp, "高温の通知が解除されると水温警告灯が消える");
}

/* 2つの灯は独立に点き、同時に点いてもよい。片方が消えても、もう片方は残る */
static void test_lamps_are_independent(void) {
    const CanFaultStatus both = { .fault_speed = false, .fault_rpm = false, .fault_temp = true, .overheat = true };
    MeterLampState st;
    start_and_finish_check(&st);
    (void)meter_lamp_update(&st, &both, false, AFTER_CHK + 200U);
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.engine && st.lamps.temp, "水温センサの故障と高温の通知があれば、2つとも点く");
    (void)meter_lamp_update(&st, &HOT_BIT, false, AFTER_CHK + 400U);
    TEST_ASSERT_FALSE_MESSAGE(st.lamps.engine, "確定異常が無くなれば、エンジン警告灯だけが消える");
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.temp, "水温警告灯は点いたまま");
}

/* 警告灯データの途絶が確定している間は、通知が無くても2つとも点き、回復したら通知に従う */
static void test_link_lost_lights_both(void) {
    MeterLampState st;
    start_and_finish_check(&st);
    TEST_ASSERT_TRUE_MESSAGE(meter_lamp_update(&st, &NO_FAULT, true, AFTER_CHK + 200U), "途絶の確定で灯が変わる");
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.engine && st.lamps.temp, "途絶の間は2つとも点く");
    TEST_ASSERT_TRUE_MESSAGE(meter_lamp_update(&st, &HOT_BIT, false, AFTER_CHK + 400U), "回復で灯が変わる");
    TEST_ASSERT_FALSE_MESSAGE(st.lamps.engine, "回復したら、通知に従ってエンジン警告灯は消える");
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.temp, "回復したら、通知に従って水温警告灯は点いたまま");
}

/* 灯が変わらない呼び出しはfalseを返す（表示の行を出さないため） */
static void test_no_change_returns_false(void) {
    MeterLampState st;
    start_and_finish_check(&st);
    TEST_ASSERT_FALSE_MESSAGE(meter_lamp_update(&st, &NO_FAULT, false, AFTER_CHK + 200U), "消えたまま");
    (void)meter_lamp_update(&st, &HOT_BIT, false, AFTER_CHK + 400U);
    TEST_ASSERT_FALSE_MESSAGE(meter_lamp_update(&st, &HOT_BIT, false, AFTER_CHK + 600U), "点いたまま");
}

/* initし直す（エンジンをかけ直す）と、灯が消え、始動の確認を新しい時刻からやり直す */
static void test_init_restarts_check(void) {
    MeterLampState st;
    start_and_finish_check(&st);
    meter_lamp_init(&st);
    const uint32_t t1 = AFTER_CHK + 5000U;
    (void)meter_lamp_update(&st, &NO_FAULT, false, t1);
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.engine && st.lamps.temp, "かけ直した後も、確認で2つとも点く");
    (void)meter_lamp_update(&st, &NO_FAULT, false, t1 + METER_LAMP_CHECK_MS - 1U);
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.engine && st.lamps.temp, "かけ直した時刻から3秒数える");
    (void)meter_lamp_update(&st, &NO_FAULT, false, t1 + METER_LAMP_CHECK_MS);
    TEST_ASSERT_FALSE_MESSAGE(st.lamps.engine || st.lamps.temp, "かけ直した時刻から3秒で消える");
}

/* 時刻が桁あふれ（uint32_tの最大値から0へ戻る）をまたいでも、確認の時間を正しく数える */
static void test_check_across_wraparound(void) {
    MeterLampState st;
    meter_lamp_init(&st);
    const uint32_t start = 0xFFFFFFFFU - 1000U;
    (void)meter_lamp_update(&st, &NO_FAULT, false, start);
    (void)meter_lamp_update(&st, &NO_FAULT, false, start + 2000U);   /* 桁あふれした後（999ms） */
    TEST_ASSERT_TRUE_MESSAGE(st.lamps.engine && st.lamps.temp, "桁あふれの後でも、2000ms目は確認の間");
    (void)meter_lamp_update(&st, &NO_FAULT, false, start + METER_LAMP_CHECK_MS);
    TEST_ASSERT_FALSE_MESSAGE(st.lamps.engine || st.lamps.temp, "桁あふれをまたいでも、3秒で終わる");
}

int main(void) {
    UNITY_BEGIN();

    RUN_TEST(test_init_all_off);
    RUN_TEST(test_check_lights_all_for_3_seconds);
    RUN_TEST(test_fault_during_check_stays_lit);
    RUN_TEST(test_engine_lamp_follows_fault_bits);
    RUN_TEST(test_temp_lamp_follows_overheat);
    RUN_TEST(test_lamps_are_independent);
    RUN_TEST(test_link_lost_lights_both);
    RUN_TEST(test_no_change_returns_false);
    RUN_TEST(test_init_restarts_check);
    RUN_TEST(test_check_across_wraparound);

    return UNITY_END();
}
