/**
 * @file app_menu_test.c
 * @brief 声明式多级菜单官方示例（EC11 硬件编码器 + 128x64 OLED）
 * @details 演示零胶水代码使用 free_menu 声明式控件：
 *          - SUBMENU / ACTION / TOGGLE / INT（内置编辑态）/ ENUM / VALUE / TEXT
 *          - 左对齐标签 + 右对齐数值，按屏幕宽度自动适配，内置脏标记与局部刷新
 * @version 7.0
 */

#include "app_menu_test.h"
#include "bsp_includes.h"
#include "can_tp.h"

#include <stdio.h>

/* ===================== 绑定到菜单的业务参数 ===================== */
static bool    s_led_on      = false;
static int32_t s_contrast    = 207;    /* SSD1306 默认对比度 0xCF */
static bool    s_disp_invert = false;
static bool    s_disp_flip   = false;
static bool    s_wrap_scroll = false;
static int32_t s_anim_mode   = 0;      /* 0:OFF, 1:FAST, 2:SMOOTH */
static uint32_t s_click_cnt  = 0;

static const char *const k_anim_opts[] = { "OFF", "FAST", "SLOW" };

/* ===================== 硬件回调（参数变化时自动触发） ===================== */
static void on_led_change(bool on)
{
    if (on) LL_GPIO_ResetOutputPin(led_GPIO_Port, led_Pin);
    else    LL_GPIO_SetOutputPin(led_GPIO_Port, led_Pin);
}

static void on_contrast_change(int32_t val)
{
    OLED_PortWriteCmd(0x81U);
    OLED_PortWriteCmd((uint8_t)val);
}

static void on_invert_change(bool on)
{
    OLED_PortWriteCmd(on ? 0xA7U : 0xA6U);
}

static void on_flip_change(bool on)
{
    OLED_PortWriteCmd(on ? 0xA0U : 0xA1U);
    OLED_PortWriteCmd(on ? 0xC0U : 0xC8U);
}

static void on_wrap_change(bool on)
{
    MenuDisplay *disp = (MenuDisplay *)menu_hal_get_display();
    if (disp != NULL) disp->cfg.wrap_scroll = on;
}

static void on_anim_change(int32_t mode)
{
    static const float speeds[] = { 1.0f, 0.40f, 0.20f };
    MenuDisplay *disp = (MenuDisplay *)menu_hal_get_display();
    if (disp != NULL && mode >= 0 && mode < 3)
        disp->cfg.anim_speed = speeds[mode];
}

static void on_reset_enc(void)    { EC11_Reset(); }
static void on_reset_clicks(void) { s_click_cnt = 0; }
static void on_clear_i2c(void)    { OLED_ClearError(&g_oled); }

static int32_t get_uptime(void) { return (int32_t)(GetTick_ms() / 1000U); }
static int32_t get_steps(void)  { return EC11_GetSteps(); }
static int32_t get_raw(void)    { return EC11_GetCount(); }
static int32_t get_clicks(void) { return (int32_t)s_click_cnt; }
static int32_t get_i2c_err(void){ return (int32_t)OLED_GetError(&g_oled); }

/* ---------- CAN 回环测试实时统计（从 g_can_test_stats 读取） ---------- */
static int32_t get_can_tx(void)   { return (int32_t)g_can_test_stats.tx_ok; }
static int32_t get_can_rx(void)  { return (int32_t)g_can_test_stats.rx_ok; }
static int32_t get_can_last_id(void)
{
    /* 最近一次接收帧 ID 的低 11 位（标准帧），OLED 一行显示 */
    return (int32_t)(g_can_test_stats.last_rx_id & 0x7FFU);
}
static int32_t get_can_init_status(void)
{
    /* 错误码：0=OK, 1=NO_MESSAGE, -1=PARAM, -2=TIMEOUT, -3=BUSY,
     *       -4=STATE, -5=TX, -6=ARB, -7=PROTOCOL */
    return g_can_test_stats.init_status;
}

/* ---------- 双节点乒乓回传新增监控项 ---------- */
static int32_t get_can_node(void)
{
    /* 0=NodeA 1=NodeB */
    return (int32_t)g_can_test_stats.node_role;
}
static int32_t get_can_link(void)
{
    /* 0=OK/LINK 1=LOST/WAIT；Bus-Off 用 BOFF/BoffMs 计数观测 */
    return (int32_t)g_can_test_stats.link_state;
}
static int32_t get_can_ack(void)    { return (int32_t)g_can_test_stats.ack_count; }
static int32_t get_can_timeout(void) { return (int32_t)g_can_test_stats.timeout_count; }
static int32_t get_can_seq(void)    { return (int32_t)g_can_test_stats.last_seq; }
static int32_t get_can_tec(void)     { return (int32_t)g_can_test_stats.tec; }
static int32_t get_can_rec(void)     { return (int32_t)g_can_test_stats.rec; }
static int32_t get_can_dlc(void)     { return (int32_t)g_can_test_stats.current_dlc; }
static int32_t get_can_dlc_match(void) { return (int32_t)g_can_test_stats.dlc_match; }
static int32_t get_can_payload_ng(void) { return (int32_t)g_can_test_stats.payload_mismatch; }

/* ---------- P0-R1 可靠性观测项（E2/E4/E5） ---------- */
/* 0.1 ms 精度显示：内部值单位 0.1ms，菜单单位标注 0.1ms */
static int32_t get_can_boff_ms(void) { return (int32_t)(g_can_test_stats.boff_recover_us / 100U); }
static int32_t get_can_fovr(void)    { return (int32_t)g_can_test_stats.fifo_overrun_count; }
static int32_t get_can_boff(void)    { return (int32_t)g_can_test_stats.boff_count; }
static int32_t get_can_ew(void)      { return (int32_t)g_can_test_stats.ew_count; }
static int32_t get_can_ep(void)      { return (int32_t)g_can_test_stats.ep_count; }
static int32_t get_can_lec(void)     { return (int32_t)g_can_test_stats.last_lec; }
static int32_t get_can_lost(void)    { return (int32_t)g_can_test_stats.link_lost_count; }
static int32_t get_can_recover(void) { return (int32_t)g_can_test_stats.link_recover_count; }
static int32_t get_can_rx_drop(void) { return (int32_t)g_can_test_stats.rx_dropped; }

/* ---------- P0-R2 非阻塞队列 / DWT 延迟 / 序号连续性 ---------- */
static int32_t get_can_tx_drop(void) { return (int32_t)g_can_test_stats.tx_dropped; }
static int32_t get_can_qpeak(void)   { return (int32_t)g_can_test_stats.tx_queue_peak; }
static int32_t get_can_rtt_us(void)  { return (int32_t)g_can_test_stats.rtt_us_last; }
static int32_t get_can_seq_gap(void) { return (int32_t)g_can_test_stats.seq_gap_count; }
static int32_t get_can_seq_dup(void) { return (int32_t)g_can_test_stats.seq_dup_or_ooo_count; }

/* ---------- E7 协议层（CRC-8 / 4-bit 滚动计数）与独立心跳 ---------- */
static int32_t get_can_crc_err(void)  { return (int32_t)g_can_test_stats.crc_err_count; }
static int32_t get_can_roll_err(void) { return (int32_t)g_can_test_stats.roll_err_count; }
static int32_t get_can_hb_to(void)    { return (int32_t)g_can_test_stats.hb_timeout; }

/* ---------- E8 CAN-TP 多帧传输（A 显示发送完成数，B 显示重组交付数） ---------- */
static int32_t get_tp_ok(void)
{
    return (int32_t)((g_can_test_stats.node_role == APP_NODE_ROLE_A)
                         ? g_can_tp_stats.tx_ok : g_can_tp_stats.rx_ok);
}
static int32_t get_tp_to(void)   { return (int32_t)g_can_tp_stats.timeout_count; }
static int32_t get_tp_crc(void)  { return (int32_t)g_can_tp_stats.crc_err_count; }

/* E7 故障注入开关：单 bit 错误注入 / 暂停本端心跳 */
static bool s_inject_bit = false;
static bool s_hb_pause   = false;

static void on_inject_change(bool on)
{
    App_CAN_Test_SetInjectFault(on ? 1U : 0U);
}

static void on_hb_pause_change(bool on)
{
    App_CAN_Test_SetHeartbeatPause(on ? 1U : 0U);
}

/* ---------- CAN 模式切换（ENUM 控件绑定） ---------- */
/* 索引与 bsp_can_mode_t 一一对应：
 *   0 = NORMAL, 1 = LOOPBACK, 2 = SILENT, 3 = SILENT_LOOPBACK */
static int32_t s_can_mode_sel = BSP_CAN_MODE_NORMAL;   /* 默认 NORMAL：双节点总线测试 */
static const char *const k_can_mode_opts[] = { "Normal", "Loop", "Silent", "SilentLb" };

static void on_can_mode_change(int32_t idx)
{
    if (idx < 0 || idx >= 4) return;
    App_CAN_Test_ChangeMode((bsp_can_mode_t)idx);
}

/* ---------- 测试场景切换（ENUM 控件绑定） ---------- */
/* 索引与 app_can_test_mode_t 一一对应：
 *   0 = PINGPONG, 1 = DLC_SCAN, 2 = EXT_FRAME, 3 = STRESS, 4 = CAN_TP */
static int32_t s_can_test_sel = APP_TEST_MODE_PINGPONG;
static const char *const k_can_test_opts[] = { "PingPong", "DlcScan", "ExtId", "Stress", "CanTp" };

static void on_can_test_change(int32_t idx)
{
    if (idx < 0 || idx > APP_TEST_MODE_CAN_TP) return;
    App_CAN_Test_ChangeTestMode((app_can_test_mode_t)idx);
}

/* ---------- “B 只 ACK 不回复”测试开关（E2） ---------- */
static bool s_b_no_reply = false;

static void on_b_no_reply_change(bool on)
{
    App_CAN_Test_SetReplySuppress(on ? 1U : 0U);
}

/* ---------- FIFO0 溢出复现：阻塞本节点 CAN 轮询 50ms（E4） ---------- */
#define APP_CAN_STALL_TEST_MS (50U)

static void on_can_rx_stall(void)
{
    App_CAN_Test_StallRx(APP_CAN_STALL_TEST_MS);
}

/* ---------- Tx Burst：A 节点背靠背入队 24 帧（P0-R2） ---------- */
static void on_can_tx_burst(void)
{
    App_CAN_Test_StartTxBurst();
}

/* ---------- E8 TP 一次性故障注入（仅 A 节点 + CAN_TP 模式） ---------- */
static void on_tp_drop_cf(void)
{
    App_CAN_Test_TriggerTpDropCF();
}

static void on_tp_corrupt(void)
{
    App_CAN_Test_TriggerTpCorrupt();
}

/* ===================== 声明式菜单结构（核心代码） ===================== */
static Menu s_menu_main;
static Menu s_menu_periph;
static Menu s_menu_display;
static Menu s_menu_monitor;
static Menu s_menu_about;

static MenuItem s_items_periph[] = {
    MENU_TITLE_ITEM("Peripherals"),
    MENU_TOGGLE_ITEM("LED",       &s_led_on, on_led_change),
    MENU_ACTION_ITEM("Reset ENC", on_reset_enc),
    MENU_VALUE_ITEM("Clicks",     get_clicks, "", on_reset_clicks),
    MENU_VALUE_ITEM("EncRaw",     get_raw,    "", NULL),
    MENU_END_ITEM(),
};

static MenuItem s_items_display[] = {
    MENU_TITLE_ITEM("Display"),
    MENU_INT_ITEM("Bright",  &s_contrast, 15, 255, 16, on_contrast_change),
    MENU_TOGGLE_ITEM("Invert", &s_disp_invert, on_invert_change),
    MENU_TOGGLE_ITEM("Flip",   &s_disp_flip,   on_flip_change),
    MENU_TOGGLE_ITEM("Wrap",   &s_wrap_scroll, on_wrap_change),
    MENU_ENUM_ITEM("Anim",   &s_anim_mode, k_anim_opts, 3, on_anim_change),
    MENU_VALUE_ITEM("I2C Er", get_i2c_err,   "", NULL),
    MENU_ACTION_ITEM("Clr I2C", on_clear_i2c),
    MENU_END_ITEM(),
};

static MenuItem s_items_monitor[] = {
    MENU_TITLE_ITEM("Monitor"),
    MENU_ENUM_ITEM("CAN Mode", &s_can_mode_sel, k_can_mode_opts, 4, on_can_mode_change),
    MENU_ENUM_ITEM("Test", &s_can_test_sel, k_can_test_opts, 5, on_can_test_change),
    /* E2 测试开关：B 仅由硬件 ACK、不回应用层应答 */
    MENU_TOGGLE_ITEM("B Mute", &s_b_no_reply, on_b_no_reply_change),
    /* E4 测试开关：临时屏蔽 RX0 中断 50ms，配合 A 的 Stress 模式灌满 FIFO0 */
    MENU_ACTION_ITEM("Rx Stall", on_can_rx_stall),
    /* P0-R2 测试开关：A 节点背靠背入队 24 帧，验证队列削峰/不乱序 */
    MENU_ACTION_ITEM("Tx Burst", on_can_tx_burst),
    /* E7 故障注入：单 bit 错误（对端 CrcErr 递增）/ 暂停本端心跳（对端 HbTO） */
    MENU_TOGGLE_ITEM("CrcInj", &s_inject_bit, on_inject_change),
    MENU_TOGGLE_ITEM("HbPause", &s_hb_pause, on_hb_pause_change),
    MENU_VALUE_ITEM("CrcErr",  get_can_crc_err,  "", NULL),
    MENU_VALUE_ITEM("RollErr", get_can_roll_err, "", NULL),
    MENU_VALUE_ITEM("HbTO",    get_can_hb_to,    "", NULL),
    MENU_VALUE_ITEM("UpTime", get_uptime,  "s", NULL),
    MENU_VALUE_ITEM("Steps",  get_steps,   "",  NULL),
    /* ---- 双节点乒乓回传监控 ---- */
    MENU_VALUE_ITEM("Node",  get_can_node,   "", NULL),   /* 0=A 1=B */
    MENU_VALUE_ITEM("Link",  get_can_link,   "", NULL),   /* 0=OK 1=LOST */
    MENU_VALUE_ITEM("CAN Tx", get_can_tx,    "", NULL),
    MENU_VALUE_ITEM("CAN Rx", get_can_rx,    "", NULL),
    MENU_VALUE_ITEM("ACK",   get_can_ack,    "", NULL),
    MENU_VALUE_ITEM("TO",    get_can_timeout, "", NULL),
    /* ---- P0-R2 DWT 微秒 RTT / 队列 / 序号连续性 ---- */
    MENU_VALUE_ITEM("RTTus", get_can_rtt_us,     "us", NULL),
    MENU_VALUE_ITEM("TxDrop", get_can_tx_drop, "", NULL),
    MENU_VALUE_ITEM("QPeak", get_can_qpeak,   "", NULL),
    MENU_VALUE_ITEM("SeqGap", get_can_seq_gap, "", NULL),
    MENU_VALUE_ITEM("SeqDup", get_can_seq_dup, "", NULL),
    /* ---- E4/E5 可靠性观测项（独立显示，不再只打包进 CAN Er） ---- */
    MENU_VALUE_ITEM("FOVR",  get_can_fovr,   "", NULL),
    MENU_VALUE_ITEM("RxDrop", get_can_rx_drop, "", NULL),
    MENU_VALUE_ITEM("BOFF",  get_can_boff,   "", NULL),
    MENU_VALUE_ITEM("Boff", get_can_boff_ms, "0.1ms", NULL),
    MENU_VALUE_ITEM("EW",    get_can_ew,     "", NULL),
    MENU_VALUE_ITEM("EP",    get_can_ep,     "", NULL),
    MENU_VALUE_ITEM("LEC",   get_can_lec,    "", NULL),
    MENU_VALUE_ITEM("LOST",  get_can_lost,   "", NULL),
    MENU_VALUE_ITEM("RECOV", get_can_recover, "", NULL),
    MENU_VALUE_ITEM("DLC",   get_can_dlc,    "", NULL),
    MENU_VALUE_ITEM("DLCOK", get_can_dlc_match, "", NULL),
    MENU_VALUE_ITEM("PloadNG", get_can_payload_ng, "", NULL),
    MENU_VALUE_ITEM("Seq",   get_can_seq,    "", NULL),
    MENU_VALUE_ITEM("TEC",   get_can_tec,    "", NULL),
    MENU_VALUE_ITEM("REC",   get_can_rec,    "", NULL),
    MENU_VALUE_ITEM("ID",    get_can_last_id, "", NULL),
    MENU_VALUE_ITEM("CAN EC", get_can_init_status, "", NULL),
    /* ---- E8 CAN-TP 多帧传输：一次性故障注入 + 关键计数 ---- */
    MENU_ACTION_ITEM("TpDrop", on_tp_drop_cf),
    MENU_ACTION_ITEM("TpCor", on_tp_corrupt),
    MENU_VALUE_ITEM("TpOK", get_tp_ok, "", NULL),
    MENU_VALUE_ITEM("TpTO", get_tp_to, "", NULL),
    MENU_VALUE_ITEM("TpCRC", get_tp_crc, "", NULL),
    MENU_END_ITEM(),
};

static MenuItem s_items_about[] = {
    MENU_TITLE_ITEM("About"),
    MENU_TEXT_ITEM("MCU",  "F103C8"),
    MENU_TEXT_ITEM("Enc",  "TIM3 x4"),
    MENU_TEXT_ITEM("Menu", "V4+"),
    MENU_TEXT_ITEM("OLED", "128x64"),
    MENU_END_ITEM(),
};

static MenuItem s_items_main[] = {
    MENU_TITLE_ITEM("Main Menu"),
    MENU_SUBMENU_ITEM("Peripherals", &s_menu_periph),
    MENU_SUBMENU_ITEM("Display",     &s_menu_display),
    MENU_SUBMENU_ITEM("Monitor",     &s_menu_monitor),
    MENU_SUBMENU_ITEM("About",       &s_menu_about),
    MENU_END_ITEM(),
};

/* ===================== EC11 按键（MultiButton） ===================== */
static Button ec11_btn;
static volatile uint8_t s_single_click = 0;
static volatile uint8_t s_long_press   = 0;

static uint8_t ec11_btn_level(uint8_t btn_id)
{
    (void)btn_id;
    return EC11_Read_KeyLevel();
}

static void ec11_btn_callback(Button *btn)
{
    ButtonEvent ev = button_get_event(btn);
    if (ev == BTN_SINGLE_CLICK)
    {
        s_single_click = 1;
        s_click_cnt++;
    }
    else if (ev == BTN_LONG_PRESS_START)
    {
        s_long_press = 1;
    }
}

/* ===================== Monitor 页动态刷新（脏标志 + 节流） ===================== */
/* 显式纳入 Tx / TEC / TO / RTTmax / FOVR / BOFF 等变化，
 * 并限制最短刷新间隔，避免高频 CAN 统计把 OLED 刷屏拖慢主循环。 */
#define APP_MONITOR_MIN_REFRESH_MS (100U)

typedef struct
{
    uint32_t sec;
    uint32_t tx;
    uint32_t rx;
    uint32_t ack;
    uint32_t to;
    uint32_t tec;
    uint32_t rec;
    uint32_t rtt_us;
    uint32_t fovr;
    uint32_t boff;
    uint32_t lost;
    uint32_t recover;
    uint32_t tx_drop;
    uint32_t qpeak;
    uint32_t seq_gap;
    uint32_t boff_us;
    uint32_t crc_err;
    uint32_t roll_err;
    uint32_t tp_ok;
    uint32_t tp_to;
    uint32_t tp_crc;
    int32_t  step;
    uint8_t  link;
    uint8_t  hb_to;
} can_monitor_snapshot_t;

static can_monitor_snapshot_t s_can_mon_snap;
static uint8_t  s_can_mon_snap_valid  = 0U;
static uint32_t s_can_mon_last_refresh = 0U;

/** @brief 采样 Monitor 页所有动态显示项 */
static void can_monitor_snapshot(can_monitor_snapshot_t *snap, uint32_t now)
{
    memset(snap, 0, sizeof(*snap));
    snap->sec      = now / 1000U;
    snap->tx       = g_can_test_stats.tx_ok;
    snap->rx       = g_can_test_stats.rx_ok;
    snap->ack      = g_can_test_stats.ack_count;
    snap->to       = g_can_test_stats.timeout_count;
    snap->tec      = g_can_test_stats.tec;
    snap->rec      = g_can_test_stats.rec;
    snap->rtt_us   = g_can_test_stats.rtt_us_last;
    snap->fovr     = g_can_test_stats.fifo_overrun_count;
    snap->boff     = g_can_test_stats.boff_count;
    snap->lost     = g_can_test_stats.link_lost_count;
    snap->recover  = g_can_test_stats.link_recover_count;
    snap->tx_drop  = g_can_test_stats.tx_dropped;
    snap->qpeak    = g_can_test_stats.tx_queue_peak;
    snap->seq_gap  = g_can_test_stats.seq_gap_count;
    snap->boff_us  = g_can_test_stats.boff_recover_us;
    snap->crc_err  = g_can_test_stats.crc_err_count;
    snap->roll_err = g_can_test_stats.roll_err_count;
    snap->tp_ok    = (uint32_t)get_tp_ok();
    snap->tp_to    = (uint32_t)get_tp_to();
    snap->tp_crc   = (uint32_t)get_tp_crc();
    snap->step     = EC11_GetSteps();
    snap->link     = g_can_test_stats.link_state;
    snap->hb_to    = g_can_test_stats.hb_timeout;
}

/* ===================== 应用初始化与主任务 ===================== */
void AppMenuTest_Init(void)
{
    EC11_Init();

    button_init(&ec11_btn, ec11_btn_level, 0, 0);
    button_attach(&ec11_btn, BTN_SINGLE_CLICK,     ec11_btn_callback);
    button_attach(&ec11_btn, BTN_LONG_PRESS_START, ec11_btn_callback);
    button_start(&ec11_btn);

    /* 1. 绑定显示设备（换屏仅需替换此处） */
    menu_hal_init_oled(&g_oled);
    menu_hal_clear();
    menu_hal_flush();

    /* 2. 初始化声明式菜单树并进入主菜单 */
    menu_init_widgets(&s_menu_periph,  s_items_periph);
    menu_init_widgets(&s_menu_display, s_items_display);
    menu_init_widgets(&s_menu_monitor, s_items_monitor);
    menu_init_widgets(&s_menu_about,   s_items_about);
    menu_init_widgets(&s_menu_main,    s_items_main);
    menu_set_focus(&s_menu_main);

    /* 3. 立即渲染一次主菜单：避免上电抖动事件把焦点退到 NULL（Desktop 页） */
    menu_mark_dirty();
    menu_render();

    /* 4. 清掉上电瞬间 EC11 / 按键的抖动缓存，防止首次进主循环时被误判为操作 */
    EC11_Reset();
    s_single_click = 0;
    s_long_press   = 0;
}

void AppMenuTest_Task(void)
{
    static uint32_t s_btn_tick  = 0;
    static bool     s_desk_init = false;

    if (GetTick_ms() - s_btn_tick >= 5U)
    {
        button_ticks();
        s_btn_tick = GetTick_ms();
    }

    Menu *m = menu_get_focus();
    if (m != NULL)
    {
        s_desk_init = false;

        /* 1. 编码器事件注入（编辑态由 free_menu 内部自动接管调值）
         *    EC11_GetDiff() 可能一次返回多步（快速旋转时），必须按步数循环注入，
         *    否则会出现"转一格菜单跳两格"或"漏步"的跳跃感。 */
        int32_t diff = EC11_GetDiff();
        while (diff > 0)
        {
            menu_event_inject_focus(MENU_EVENT_WHEEL_UP);
            diff--;
        }
        while (diff < 0)
        {
            menu_event_inject_focus(MENU_EVENT_WHEEL_DOWN);
            diff++;
        }

        /* 2. 按键事件注入 */
        if (s_single_click)
        {
            s_single_click = 0;
            menu_event_inject_focus(MENU_EVENT_ENTER);
        }
        if (s_long_press)
        {
            s_long_press = 0;
            menu_event_inject_focus(MENU_EVENT_BACK);
        }

        /* 3. Monitor 页动态监控数据按需标脏：
         *    先比对快照（含 Tx/TEC/TO/RTTmax/FOVR/BOFF），再按节流周期重绘 */
        if (menu_get_focus() == &s_menu_monitor)
        {
            const uint32_t now = GetTick_ms();
            can_monitor_snapshot_t cur;

            can_monitor_snapshot(&cur, now);

            if (s_can_mon_snap_valid == 0U ||
                memcmp(&cur, &s_can_mon_snap, sizeof(cur)) != 0)
            {
                if (s_can_mon_snap_valid == 0U ||
                    (now - s_can_mon_last_refresh) >= APP_MONITOR_MIN_REFRESH_MS)
                {
                    s_can_mon_snap = cur;
                    s_can_mon_snap_valid = 1U;
                    s_can_mon_last_refresh = now;
                    menu_mark_dirty();
                }
            }
        }
        else
        {
            s_can_mon_snap_valid = 0U;   /* 重新进入 Monitor 时立即刷新一次 */
        }

        /* 4. 一站式按需渲染（配合底层脏页差分刷新，零延迟高帧率） */
        if (menu_is_dirty())
        {
            menu_render();
        }
    }
    else
    {
        /* 退出顶层菜单后的简洁桌面页 */
        if (!s_desk_init)
        {
            const MenuDisplay *disp = menu_hal_get_display();
            uint8_t fh = (disp != NULL) ? disp->cfg.font_height : 16U;
            menu_hal_clear();
            menu_hal_draw_string(0, 0,  "== Desktop ==");
            menu_hal_draw_string(0, fh, "Click -> Menu");
            menu_hal_flush();
            s_desk_init = true;
        }
        if (s_single_click || s_long_press)
        {
            s_single_click = 0;
            s_long_press   = 0;
            menu_set_focus(&s_menu_main);
        }
    }
}
