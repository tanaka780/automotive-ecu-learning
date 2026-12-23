#include <stdio.h>
#include <stdbool.h>  /* bool を使うために必要 */
#include <stdlib.h>   /* srand(), rand() */
#include <time.h>     /* time() */
#include "sensor.h"
#include "stats.h"
#include "alert.h"
#include "status.h"
#include "diag.h"
#include "logger.h"
#include "ignition.h"
#include "persist.h"
#include "cmd.h"
#include "config.h"
#include "fixture.h"
#include "faultmgr.h"
#include "scheduler.h"
#include "timer.h"       /* timer_get_elapsed_ms（ファン制御ECU役に今の時刻を渡す、Phase32） */
#include "can.h"
#include "can_diag.h"
#include "can_fault.h"
#include "meter.h"
#include "fan_ecu.h"
#include "uds.h"
#include "uds_tester.h"
#include "task_stall.h"
#include "plant.h"

/* サンプルの周期 [ms]。以前はsleep(1)で固定1秒待っていたが、Timerによる経過時間ベースの
   周期判定（Phase18）を経て、周期待ち・タスク呼び出しをSchedulerに委譲した（Phase19） */
#define SAMPLE_PERIOD_MS 1000U

/* サンプル数: ここを変えるだけでループ回数を変えられる */
#define SAMPLE_COUNT 20

/* 警告灯データ(CAN_MSG_FAULT_STATUS)の送受信周期 [ms]。実車で異常系ほど高頻度に送る慣例に合わせ、
   ゲージデータ(SAMPLE_PERIOD_MS)より短くする（Phase20、Day43決定） */
#define CAN_FAULT_PERIOD_MS 200U

/* 診断の要求を見に行く周期 [ms]。UDSで要求から応答までの目安とされる50ms（P2）以内に返せるよう、
   Schedulerがタスクの周期を見に行く間隔（10ms）と同じにする（Phase30） */
#define UDS_PERIOD_MS 10U

/* Schedulerに登録するサンプル周期タスク(run_sample_cycle)が参照する、main()のローカル変数への
   ポインタ一式。タスク関数はvoid *contextしか受け取れないため、必要なデータをここにまとめて渡す */
typedef struct {
    int               sample_index;    /* "[Sample XX]"表示・完了判定用。run_sample_cycle自身が更新する（Phase20） */
    Ignition          *ignition;
    bool              ignition_fixed;        /* fixture.txtのIGNITIONで固定する場合true（Phase25） */
    IgnitionState     ignition_fixed_state;  /* ignition_fixedがtrueのときに使う状態 */
    const FixtureIgnitionSteps *ignition_steps; /* fixture.txtのIGNITION@N行（途中で切り替える状態）。ignition_fixedのときだけ使う */
    bool              fixture_fixed;
    const FixtureSensorSteps *sensor_steps;  /* fixture.txtのSPEED@N・RPM@N・TEMP@N行（センサごとに途中で変える値）。fixture_fixedのときだけ使う */
    VehicleSensorData *sensor_data;
    const ConfigData  *config;
    SensorStatus      *sensor_status;
    DtcRecord         *dtc;
    FaultManager      *fault_mgr;
    VehicleStats      *stats;
    CanBus            *can_bus;
    const CanFaultConfig *can_fault;   /* CAN Fault Injection設定（Phase22）。送信をラップする際に使う */
    TaskStallConfig   *task_stall;     /* task_stall.txtで指定した期間だけ、このタスクを呼ばない（Phase34） */
    bool               temp_model;     /* fixture.txtのTEMP_MODEL=ONで、水温をモデルで決める場合true（Phase35） */
    Plant             *plant;          /* 水温のモデル。temp_modelのときだけ使う */
    const FanEcuState *fan_state;      /* モデルに渡すファンの出力を読むだけ。エンジン監視ECU役の判断には使わない */
} SampleCycleContext;

/* エンジンECU役の警告灯データ送信タスク(run_can_send_fault_status)が参照するポインタ一式（Phase20）。
   もとはメーターECU役の受信タスクと同じ形のcontextを共有していたが、送信側からメーターECU役の
   受信監視状態が見えないよう、送信用・受信用に分けた（Phase26） */
typedef struct {
    const Ignition *ignition;
    CanBus         *can_bus;
    FaultManager   *fault_mgr;       /* 状態は読むだけ。判断の古さを確かめたかの印だけを書く（Phase34） */
    const CanFaultConfig *can_fault; /* Phase22 */
} EngineCanSendContext;

/* ファン制御ECU役のファン状態送信タスク(run_fan_send_fan_status)が参照するポインタ一式（Phase26）。
   FanEcuContextはbusを読むだけ(const)なので、busへ書く送信用はEngineCanSendContextと同じく分ける */
typedef struct {
    FanEcuContext        *fan;
    CanBus               *can_bus;
    const CanFaultConfig *can_fault;   /* 送信をラップしてファン状態を止める（Phase26） */
} FanCanSendContext;

/* ファン制御ECU役の受信タスク2個(run_fan_receive_*)が参照するポインタ一式（Phase32）。
   FanEcuContextはfan_ecu/の型なので、試験台（sim/）のタスクの停止の設定は入れず、ここで組にする */
typedef struct {
    FanEcuContext   *fan;
    TaskStallConfig *task_stall;   /* task_stall.txtで指定した期間だけ、受信のタスクを呼ばない */
} FanReceiveContext;

/* 試験台：水温のモデルを、前回呼ばれてからの1秒分だけ進める（Phase35）。その1秒の間の状態を使うので、
   このサンプルで値を更新する前の、イグニッション・回転数・車速・ファンの出力を渡す。
   最初のサンプルより前は、まだ1秒たっていないので進めない。
   ctxをconstにすると、cppcheckのMISRAアドオンが、plantを渡すところをconstを外すキャスト（11.8）と
   誤って報告するため、constは付けない */
static void step_temp_model(SampleCycleContext *ctx) {
    if ((!ctx->temp_model) || (ctx->sample_index == 0)) {
        return;
    }
    PlantInput input = {
        .engine_on   = (ctx->ignition->current == IGNITION_ON),
        .rpm         = ctx->sensor_data->rpm,
        .speed       = ctx->sensor_data->speed,
        .fan_percent = (ctx->fan_state->output == FAN_ON) ? 100U : 0U,
    };
    plant_step(ctx->plant, &input);
}

/* 1サンプル分の処理（旧main.cのforループ本体）。Schedulerから周期(SAMPLE_PERIOD_MS)ごとに呼ばれる。
   CAN送受信タスク（200ms周期、Phase20）が同じSchedulerに混在する現在は、1回のscheduler_run_due呼び出し
   がこのタスクを実行するとは限らないため、sample_indexはmain()側ではなくここで自己インクリメントし、
   main()はsample_indexがSAMPLE_COUNTに達するまでscheduler_run_dueを呼び続ける形にする */
static void run_sample_cycle(void *context) {
    SampleCycleContext *ctx = (SampleCycleContext *)context;
    /* ECUの処理が止まっていても本当の水温は変わるので、止める判定より前で進める（Phase35） */
    step_temp_model(ctx);
    /* task_stall.txtで止める期間なら、サンプルの番号も進めずに戻り、エンジン監視ECU役の処理が止まった状態を
       再現する。警告灯データの送信は別のタスクなので、止まる前の状態を送り続ける（Phase34） */
    if (task_stall_should_skip(ctx->task_stall, TASK_STALL_ENGINE_SAMPLE)) {
        return;
    }
    ctx->sample_index++;

    char sample_line[16];   /* "[Sample 20]" が収まるサイズ */
    /* 表示幅は型・書式指定子で保証されており切り詰めは起こらないため、戻り値は(void)で明示的に無視する（MISRA 17.7） */
    (void)snprintf(sample_line, sizeof(sample_line), "[Sample %02d]", ctx->sample_index);
    log_print(sample_line);
    if (ctx->ignition_fixed) {
        /* IGNITION@N行があれば、このサンプルの状態に切り替える。当てはまる行が無ければIGNITION=の状態のまま */
        IgnitionState state = ctx->ignition_fixed_state;
        (void)fixture_ignition_at(ctx->ignition_steps, ctx->sample_index, &state);
        ignition_set(ctx->ignition, state);           /* fixture.txtで固定した状態で更新する (書く) */
    } else {
        ignition_update(ctx->ignition);               /* イグニッション状態を更新する (書く) */
    }
    ignition_print(ctx->ignition);                    /* イグニッション状態を表示する (読む) */
    ignition_check(ctx->ignition);                     /* 遷移した瞬間だけイベントを表示する (読む) */

    /* エンジンをかけ直した瞬間（OFF→ON）は、ECUが通電し直したので、判断の状態を起動したときと同じに戻す。
       故障の確定・連続回数・直前の値と、記録の前回の異常の有無を戻し、記録の回数・状態区分・フリーズフレームと
       統計は残す（記録は起動し直したときも保存ファイルから引き継ぐ。統計はPhase4で続けて数えると決めた）。
       ファン制御ECU役がかけ直したときに判断の状態を戻すのと同じ考え方。ログは出さない（切っている間に直ったわけではないため） */
    if ((ctx->ignition->previous == IGNITION_OFF) && (ctx->ignition->current == IGNITION_ON)) {
        faultmgr_init(ctx->fault_mgr);
        diag_reset_previous(ctx->dtc);
    }

    /* OFF中はECU自体が通電していない状態を再現し、センサ更新以降の処理を全てスキップする */
    if (ctx->ignition->current == IGNITION_ON) {
        if (!ctx->fixture_fixed) {
            sensor_update(ctx->sensor_data);              /* 固定値注入が無ければセンサ値を更新する (書く) */
        } else {
            if (ctx->temp_model) {
                ctx->sensor_data->temperature = plant_get_temp(ctx->plant);   /* センサが正常なら、本当の水温を読む */
            }
            /* SPEED@N・RPM@N・TEMP@N行があれば、このサンプルで使う値に差し替える。当てはまる行が無ければSPEED=等の値のまま */
            fixture_apply_sensor_steps(ctx->sensor_steps, ctx->sample_index, ctx->sensor_data);
        }
        sensor_print(ctx->sensor_data);                   /* センサ値を表示する (読む) */
        status_check(ctx->sensor_status, ctx->sensor_data, ctx->config); /* 状態レベルを判定する */
        status_print(ctx->sensor_status);                 /* 状態レベルを表示する (読む) */
        faultmgr_check(ctx->fault_mgr, ctx->sensor_status, ctx->sensor_data); /* 確定した異常(Degraded)・復帰(Recovery)を判定し、値域内だった直前の値を覚える */
        /* 異常に入った瞬間をDTCとして記録する。オーバーヒートの記録は、高温の通知と同じく判断に使える水温で決めるため、
           それを更新するfaultmgr_checkの後に呼ぶ（Phase28。diag_checkはログを出さないので、出力の並びは変わらない） */
        /* 高温の通知は、前回の判断を覚えて切る閾値を下げるので、1サンプルに1回だけ決め直す（Phase33）。
           警告灯データの送信（200ms周期）は、ここで決めた値を読むだけにする */
        faultmgr_check_overheat(ctx->fault_mgr, ctx->config);
        /* 警告灯データの送信のタスクが、判断が止まっていないかを確かめられるよう、判断した時刻を覚える（Phase34） */
        faultmgr_mark_decided(ctx->fault_mgr, timer_get_elapsed_ms());
        diag_check(ctx->dtc, ctx->sensor_status, ctx->sensor_data, faultmgr_is_overheat(ctx->fault_mgr));

        /* diag_check/status_checkは常にraw(sensor_data)を見て診断の正確性を保つ。
           Degraded中のセンサはeffective_data側だけフェイルセーフ値に差し替え（確定前の値域外は直前の値域内の値に差し替え、Phase27）、
           以降の警告・統計はeffective_dataを使って動作を継続する */
        VehicleSensorData effective_data;
        faultmgr_apply_safe_values(ctx->fault_mgr, ctx->sensor_data, &effective_data);
        alert_check(&effective_data, ctx->config);         /* 閾値超過の警告を表示する (読む) */
        stats_update(ctx->stats, &effective_data);         /* 統計データを更新する */

        /* ゲージデータ(CAN_MSG_ENGINE_STATUS)は、Degraded中のセンサをフェイルセーフ値に差し替えた
           effective_dataを送る。実車のダッシュボードもリンプホーム中は縮退後の値を表示するため。
           確定前の値域外の値も差し替え済みのため、値域外の値は送らない（Phase27）。
           can_fault.txtでDrop対象・期間が指定されていれば、意図的に送信しない（Phase22） */
        can_fault_send_engine_status(ctx->can_fault, ctx->can_bus, &effective_data);
    }
}

/* エンジンECU役：警告灯データ(CAN_MSG_FAULT_STATUS)をCAN_FAULT_PERIOD_MS周期で送信する。
   ゲージデータと違いfault_mgrの状態(1000ms周期で更新)をそのまま再送するだけの周期タスク（Phase20） */
static void run_can_send_fault_status(void *context) {
    EngineCanSendContext *ctx = (EngineCanSendContext *)context;
    /* 最後の判断から上限を超えていたら送らない（Phase34）。サンプルの処理が止まっても、止まる前の状態を
       送り続けないようにし、受け取る側には今の途絶の扱い（灯を2つとも点ける・ファンをON）で伝える */
    if ((ctx->ignition->current == IGNITION_ON)
        && faultmgr_decision_is_fresh(ctx->fault_mgr, timer_get_elapsed_ms())) {
        /* 送る中身（センサ別の確定異常フラグと高温の通知）はここで作り、can.cにはFaultManagerを渡さない。
           高温の通知は、サンプルの処理で決めた値（判断に使える水温による、Phase27・33）をそのまま送る */
        CanFaultStatus status = {
            .fault_speed = (ctx->fault_mgr->state[SENSOR_SPEED] == FAULT_DEGRADED),
            .fault_rpm   = (ctx->fault_mgr->state[SENSOR_RPM]   == FAULT_DEGRADED),
            .fault_temp  = (ctx->fault_mgr->state[SENSOR_TEMP]  == FAULT_DEGRADED),
            .overheat    = faultmgr_is_overheat(ctx->fault_mgr),
        };
        can_fault_send_fault_status(ctx->can_fault, ctx->can_bus, &status);
    }
}

/* メーターECU役（meter.c）の受信処理をSchedulerのタスクとして呼ぶための変換。void *contextを
   MeterContext *に戻す処理をmain.c（ECU間の配線）に置き、meter.cは型付きで受け取る（Phase26） */
static void run_can_receive_fault_status(void *context) {
    /* meter.cは時計を読まないので、警告灯の始動の確認に使う今の時刻はここで渡す（Phase33） */
    meter_receive_fault_status((MeterContext *)context, timer_get_elapsed_ms());
}

static void run_can_receive_engine_status(void *context) {
    meter_receive_engine_status((MeterContext *)context);
}

static void run_can_receive_fan_status(void *context) {
    meter_receive_fan_status((MeterContext *)context);
}

/* ファン制御ECU役（fan_ecu.c）の受信処理も、メーターECU役と同じ形で変換して呼ぶ（Phase26）。
   task_stall.txtで止める期間なら、fan_ecu.cを呼ばずに戻り、タスクが止まった状態を再現する（Phase32）。
   fan_ecu.cは時計を読まないので、今の時刻はここで渡す（Phase32） */
static void run_fan_receive_fault_status(void *context) {
    FanReceiveContext *ctx = (FanReceiveContext *)context;
    if (task_stall_should_skip(ctx->task_stall, TASK_STALL_FAN_RX_FAULT_STATUS)) {
        return;
    }
    fan_ecu_receive_fault_status(ctx->fan, timer_get_elapsed_ms());
}

static void run_fan_receive_engine_status(void *context) {
    FanReceiveContext *ctx = (FanReceiveContext *)context;
    if (task_stall_should_skip(ctx->task_stall, TASK_STALL_FAN_RX_ENGINE_STATUS)) {
        return;
    }
    fan_ecu_receive_engine_status(ctx->fan, timer_get_elapsed_ms());
}

/* ファン制御ECU役：ファン状態(CAN_MSG_FAN_STATUS)をSAMPLE_PERIOD_MS周期で送信する（Phase26）。
   何を送るかはfan_ecu.cが決め、busへの書き込みはエンジンECU役の送信と同じくここで行う。
   can_fault.txtでFAN_STATUSのDrop期間が指定されていれば、意図的に送信しない */
static void run_fan_send_fan_status(void *context) {
    FanCanSendContext *ctx = (FanCanSendContext *)context;
    bool fan_on = false;
    if (fan_ecu_get_fan_status(ctx->fan, timer_get_elapsed_ms(), &fan_on)) {
        can_fault_send_fan_status(ctx->can_fault, ctx->can_bus, fan_on);
    }
}

/* エンジン監視ECU役：診断の要求への応答（uds.c）をSchedulerのタスクとして呼ぶための変換（Phase30） */
static void run_uds_server(void *context) {
    uds_server_run((UdsContext *)context);
}

/* スキャンツール役（sim/uds_tester.c）をSchedulerのタスクとして呼ぶための変換（Phase30）。
   応答のタスクより後に登録するので、同じ回の中では、要求を送ってから応答が返るのは次の回（10ms後）になる */
static void run_uds_tester(void *context) {
    uds_tester_run((UdsTesterContext *)context);
}

/* Schedulerに登録するタスク1個分（関数・context・周期）。登録を表にしてループで回し、
   どれか1つでも登録できなければ起動しないようにするために使う（Phase30） */
typedef struct {
    SchedulerTaskFunc func;
    void             *context;
    uint32_t          period_ms;
} MainTaskEntry;

int main(void) {
    /* srand: time(NULL) を種にすることで実行ごとに異なる乱数列を生成する */
    srand((unsigned int)time(NULL));

    VehicleSensorData sensor_data;   /* センサ値（各サンプルごとに上書き更新） */
    sensor_init(&sensor_data);
    /* fixture.txtがあればセンサ値を固定値に差し替える。trueならループ内でsensor_updateを呼ばない */
    bool fixture_fixed = fixture_apply(&sensor_data, FIXTURE_FILENAME);
    /* fixture.txtにIGNITION行があればイグニッションも固定する。falseならループ内でignition_updateを使う（Phase25） */
    IgnitionState fixed_ignition = IGNITION_OFF;
    bool ignition_fixed = fixture_load_ignition(&fixed_ignition, FIXTURE_FILENAME);
    /* fixture.txtにSPEED@N・RPM@N・TEMP@N行があれば、N秒目以降のその値を変える。行が無ければcount=0で何も変えない */
    FixtureSensorSteps sensor_steps[SENSOR_COUNT];
    for (int i = 0; i < (int)SENSOR_COUNT; i++) {
        (void)fixture_load_sensor_steps(&sensor_steps[i], (SensorId)i, FIXTURE_FILENAME);
    }
    /* fixture.txtにIGNITION@N行があれば、N秒目以降のイグニッションを切り替える（IGNITION=で固定したときだけ使う） */
    FixtureIgnitionSteps ignition_steps;
    (void)fixture_load_ignition_steps(&ignition_steps, FIXTURE_FILENAME);

    /* fixture.txtにTEMP_MODEL=ONがあれば、TEMP=の値から始めて、水温をモデルで決める（MODE=FIXEDのときだけ、Phase35） */
    bool temp_model = fixture_fixed && fixture_load_temp_model(FIXTURE_FILENAME);
    Plant plant;
    plant_init(&plant, sensor_data.temperature);

    VehicleStats stats;              /* 統計データ（全サンプル分を集計） */
    stats_init(&stats);

    ConfigData config;                /* 閾値の設定値（alert_check/status_checkに渡す） */
    config_init(&config);
    bool config_ok = config_load(&config, CONFIG_FILENAME);
    /* 読み込み失敗時もconfig_initのデフォルト値のまま継続する（フェイルセーフ）。詳細はconfig.c内のログ参照 */
    logger_set_level(config.log_level);   /* config_load直後に呼ぶ: 以降のlog_print_leveled呼び出しに反映させる */
    config_print(&config);

    SensorStatus sensor_status;     /* 状態レベル（status_check が毎回上書き、初期化不要） */

    DtcRecord dtc;                  /* DTC記録（記録の種類ごとの異常の発生回数、前回の異常の有無を内部に保持） */
    diag_init(&dtc);
    bool dtc_ok = persist_load_dtc(&dtc, PERSIST_DTC_FILENAME);
    /* 保存ファイルが無い/壊れている場合もdiag_initの初期値のまま継続する（フェイルセーフ）。詳細はpersist.c内のログ参照 */

    /* 起動時自己診断（POST）：キャリブレーションデータ（config.txt）と診断メモリ（dtc_data.txt）が
       両方読み込めたかをまとめて記録する。失敗時もconfig_init/diag_initの初期値で動作を継続するため
       処理の流れは変えず、自己診断の結果をログに残すだけにとどめる */
    if (config_ok && dtc_ok) {
        log_print_leveled(LOG_INFO, "POST", "Self-check passed");
    } else {
        log_print_leveled(LOG_INFO, "POST", "Self-check did not pass, continuing with defaults");
    }

    Ignition ignition;               /* イグニッション状態（現在・前回を内部に保持） */
    ignition_init(&ignition);

    FaultManager fault_mgr;           /* センサ別のDebounce/Degraded/Recovery状態（永続化はしない） */
    faultmgr_init(&fault_mgr);

    /* CAN通信（Phase20）：実プロセス分離は行わず、busを介してエンジンECU役(送信)・メーターECU役(受信)
       をSchedulerタスクとして表現する（Day43決定） */
    CanBus can_bus;
    can_bus_init(&can_bus);
    CanMonitor can_monitor;           /* メーターECU役の受信監視状態（Timeout/Invalid Dataの確定・復帰） */
    can_monitor_init(&can_monitor);
    CanDtcRecord can_dtc;              /* CAN通信リンクのDTC相当の記録（発生回数・状態区分、Phase21） */
    can_diag_init(&can_dtc);
    MeterState meter_state;            /* メーターECU役の状態（エンジンのかけ直しを見つけるため、Phase28の完了後） */
    meter_init(&meter_state);
    /* ファン制御ECU役の受信監視状態とDTC相当の記録（Phase26）。途絶は検知したECUごとに持つため、
       メーターECU役のものとは分ける */
    CanMonitor fan_can_monitor;
    can_monitor_init(&fan_can_monitor);
    CanDtcRecord fan_can_dtc;
    can_diag_init(&fan_can_dtc);
    /* 通信の途絶の記録は、それを見つけたECUごとのファイルから読み込む（Phase29）。無い・壊れている場合は0件のまま続ける。
       起動時自己診断（POST）はエンジン監視ECUの自己診断なので、この結果では変えない */
    (void)persist_load_can_dtc(&can_dtc, PERSIST_METER_DTC_FILENAME, "meter");
    (void)persist_load_can_dtc(&fan_can_dtc, PERSIST_FAN_DTC_FILENAME, "fan");
    FanEcuState fan_state;             /* ファン制御ECU役の判断の状態（水温・要求・出力） */
    fan_ecu_init(&fan_state);

    /* CAN Fault Injection（Phase22）：can_fault.txtがあれば、指定したメッセージ・期間だけ
       意図的に送信をスキップする（Timeoutの実行時再現）。ファイルが無い/MODE=NORMALならinactiveのまま */
    CanFaultConfig can_fault_cfg;
    can_fault_init(&can_fault_cfg);
    (void)can_fault_load(&can_fault_cfg, CAN_FAULT_FILENAME);

    /* タスクの停止（Phase32）：task_stall.txtがあれば、指定したファン制御ECU役の受信のタスク
       （Phase34からは、エンジン監視ECU役のサンプルの処理も）を、指定した期間だけ呼ばない。ファイルが無ければ止めず、何も表示しない */
    TaskStallConfig task_stall_cfg;
    task_stall_init(&task_stall_cfg);
    (void)task_stall_load(&task_stall_cfg, TASK_STALL_FILENAME);

    /* スキャンツール役（Phase30）：uds_request.txtがあれば、書いた要求を指定したサンプルの後に送る。
       ファイルが無ければ何も送らず、何も表示しない */
    UdsTesterScript uds_script;
    (void)uds_tester_load(&uds_script, UDS_TESTER_FILENAME);

    SampleCycleContext ctx = {
        .sample_index  = 0,
        .ignition      = &ignition,
        .ignition_fixed       = ignition_fixed,
        .ignition_fixed_state = fixed_ignition,
        .ignition_steps       = &ignition_steps,
        .fixture_fixed = fixture_fixed,
        .sensor_steps  = sensor_steps,
        .sensor_data   = &sensor_data,
        .config        = &config,
        .sensor_status = &sensor_status,
        .dtc           = &dtc,
        .fault_mgr     = &fault_mgr,
        .stats         = &stats,
        .can_bus       = &can_bus,
        .can_fault     = &can_fault_cfg,
        .task_stall    = &task_stall_cfg,
        .temp_model    = temp_model,
        .plant         = &plant,
        .fan_state     = &fan_state,
    };

    /* 警告灯データ送信タスク(エンジンECU役)用。fault_mgrの状態は読むだけで、判断の古さを確かめたかの印だけを書く（Phase34） */
    EngineCanSendContext can_send_fault_ctx = {
        .ignition    = &ignition,
        .can_bus     = &can_bus,
        .fault_mgr   = &fault_mgr,
        .can_fault   = &can_fault_cfg,
    };
    /* 受信タスク(メーターECU役)用。警告灯・ゲージ・ファン状態の受信タスクで共有する */
    MeterContext can_receive_ctx = {
        .ignition    = &ignition,
        .can_bus     = &can_bus,
        .can_monitor = &can_monitor,
        .can_dtc     = &can_dtc,
        .state       = &meter_state,
    };
    /* 受信タスク(ファン制御ECU役)用。警告灯・ゲージの両受信タスクで共有する（Phase26） */
    FanEcuContext fan_ctx = {
        .ignition    = &ignition,
        .can_bus     = &can_bus,
        .can_monitor = &fan_can_monitor,
        .can_dtc     = &fan_can_dtc,
        .state       = &fan_state,
    };
    /* 受信タスク(ファン制御ECU役)の変換関数用。タスクの停止の設定と組にする（Phase32） */
    FanReceiveContext fan_receive_ctx = {
        .fan        = &fan_ctx,
        .task_stall = &task_stall_cfg,
    };
    /* 送信タスク(ファン制御ECU役)用（Phase26） */
    FanCanSendContext fan_send_ctx = {
        .fan       = &fan_ctx,
        .can_bus   = &can_bus,
        .can_fault = &can_fault_cfg,
    };

    /* エンジン監視ECU役の診断の応答が使うデータ（Phase30）。記録はサンプル周期タスクと同じdtcを読み書きする */
    UdsContext uds_ctx = {
        .ignition        = &ignition,
        .can_bus         = &can_bus,
        .dtc             = &dtc,
        .last_request_ms = 0U,
    };

    /* スキャンツール役が使うデータ（Phase30）。サンプル番号は、試験台の時間の進み方として読むだけ */
    UdsTesterContext tester_ctx;
    uds_tester_init(&tester_ctx, &uds_script, &ctx.sample_index, &can_bus);

    Scheduler scheduler;              /* サンプル周期タスク・CAN送受信タスクを管理する */
    scheduler_init(&scheduler);
    /* 登録は10個（サンプル1・CAN送信1・メーターECU受信2・ファン制御ECU受信2・ファン制御ECU送信1・
       メーターECUのファン状態受信1・診断の応答1・スキャンツール役1）。Phase26で足したタスクは既存4タスクの後に登録し、既存の登録順は変えない。
       メーターECUのファン状態受信は、同じ周期のファン状態送信の後に登録する。診断の応答とスキャンツール役（Phase30）は
       最後に登録し、それまでの8個の登録順は変えない。
       上限(SCHEDULER_MAX_TASKS)を超えて登録できなかったタスクがあると、その処理が抜けたまま動いてしまうので、
       起動しない（Phase30。それまでは戻り値を捨てていたため、上限を超えても気づけなかった）。
       表をconstにすると、cppcheckのMISRAアドオンが、contextを渡すところをconstを外すキャスト（11.8）と
       誤って報告するため、constは付けない */
    MainTaskEntry task_entries[] = {
        { run_sample_cycle,              &ctx,                SAMPLE_PERIOD_MS },
        { run_can_send_fault_status,     &can_send_fault_ctx, CAN_FAULT_PERIOD_MS },
        { run_can_receive_fault_status,  &can_receive_ctx,    CAN_FAULT_PERIOD_MS },
        { run_can_receive_engine_status, &can_receive_ctx,    SAMPLE_PERIOD_MS },
        { run_fan_receive_fault_status,  &fan_receive_ctx,    CAN_FAULT_PERIOD_MS },
        { run_fan_receive_engine_status, &fan_receive_ctx,    SAMPLE_PERIOD_MS },
        { run_fan_send_fan_status,       &fan_send_ctx,       SAMPLE_PERIOD_MS },
        { run_can_receive_fan_status,    &can_receive_ctx,    SAMPLE_PERIOD_MS },
        { run_uds_server,                &uds_ctx,            UDS_PERIOD_MS },
        { run_uds_tester,                &tester_ctx,         UDS_PERIOD_MS },
    };
    for (size_t i = 0U; i < (sizeof(task_entries) / sizeof(task_entries[0])); i++) {
        if (!scheduler_add_task(&scheduler, task_entries[i].func, task_entries[i].context, task_entries[i].period_ms)) {
            log_print_leveled(LOG_ERROR, "SCHED", "Task registration failed (task table full), not starting");
            return 1;
        }
    }

    /* main.c は処理の順序制御のみ。各処理の詳細はモジュールに書く。
       CAN送受信タスク（200ms周期）がsample_cycle（1000ms周期）より高頻度で混在するため、
       1回のscheduler_run_dueがsample_cycleを実行するとは限らない。sample_indexが
       SAMPLE_COUNTに達する（run_sample_cycleがSAMPLE_COUNT回実行される）までポーリングし続ける */
    while (ctx.sample_index < SAMPLE_COUNT) {
        scheduler_run_due(&scheduler);   /* 周期が来ているタスク（サンプル・CAN送受信）を実行する */
    }

    stats_print(&stats);
    diag_print(&dtc);                                 /* DTC一覧を表示する */
    can_diag_print(&can_dtc, "CAN-DTC");              /* メーターECU役のCAN通信リンクのDTC相当の記録を表示する（Phase21） */
    can_diag_print(&fan_can_dtc, "FAN-DTC");          /* ファン制御ECU役の記録を表示する（Phase26） */

    /* 実車でスキャンツールが駐車中(イグニッションOFF)に接続される状況を再現し、OFF時のみコマンドを受け付ける */
    if (ignition.current == IGNITION_OFF) {
        log_print("Enter command (clear/Enter to skip):"); /* 診断ツールからのコマンド入力を受け付ける */
        char command_line[CMD_BUF_SIZE];
        if (cmd_read_line(command_line, sizeof(command_line))) {
            cmd_dispatch(command_line, &dtc, &can_dtc, &fan_can_dtc);
        }
    } else {
        cmd_notify_rejected();
    }

    if (!persist_save_dtc(&dtc, PERSIST_DTC_FILENAME)) {   /* 次回起動時のためにDTC記録を保存する */
        /* 保存失敗時も特別な処理は行わない。詳細はpersist.c内のログ参照 */
    }
    /* メーターECU役・ファン制御ECU役の通信の途絶の記録も、それぞれのファイルへ保存する（Phase29）。
       失敗時もエンジン監視ECUの記録と同じく特別な処理は行わない */
    (void)persist_save_can_dtc(&can_dtc, PERSIST_METER_DTC_FILENAME, "meter");
    (void)persist_save_can_dtc(&fan_can_dtc, PERSIST_FAN_DTC_FILENAME, "fan");

    return 0;
}
