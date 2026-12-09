/**
 * @file app_can_test.c
 * @brief CAN 双节点乒乓回传测试应用实现
 * @details 同一份代码烧录到两块板子：
 *          - PB7 接 GND = 节点 A（主动发起方）
 *          - PB7 悬空   = 节点 B（应答回传方）
 *          测试场景通过菜单 ENUM 动态切换：
 *          - PINGPONG  : 标准帧 0x101/0x102, 固定 8 字节, 200ms
 *          - DLC_SCAN  : A 节点 DLC 在 0..8 循环, B 节点逐字节回显比对
 *          - EXT_FRAME : 换用 29-bit ID, 验证扩展格式滤波器
 *          - STRESS    : 10ms 周期满载荷, 观察 RTT/TEC/REC 上升
 */
#include "app_can_test.h"
#include "bsp_can.h"
#include "delay.h"
#include <string.h>

/* ---- 引脚：PB7 节点身份识别（内部上拉输入） ---- */
#define NODE_ID_PORT          GPIOB
#define NODE_ID_PIN           LL_GPIO_PIN_7
#define NODE_ID_CLK_ENABLE()  LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_GPIOB)

/* ---- LED：PC13 每完成一次有效收发翻转 ---- */
#define NODE_LED_PORT         GPIOC
#define NODE_LED_PIN          LL_GPIO_PIN_13

volatile app_can_test_stats_t g_can_test_stats;

/* ---- 内部状态 ---- */
static uint16_t s_sequence = 0U;          /**< 发送序列号，每发一帧自增 */
static uint16_t s_last_sent_seq = 0U;     /**< 上次发出的 Seq（用于应答比对） */
static uint16_t s_last_sent_val = 0U;      /**< 上次发出的 Val */
static uint32_t s_last_tx_tick = 0U;      /**< 节点 A 上次发送时间戳 */
static uint32_t s_tx_timestamp = 0U;       /**< 节点 A 发送时刻（用于 RTT 计算） */
static uint8_t  s_ack_pending = 0U;       /**< 节点 A 是否在等待应答 */
static uint32_t s_last_rx_tick = 0U;      /**< 节点 B 上次收到请求时间戳 */
static uint8_t  s_current_dlc = CAN_MAX_DLC; /**< 当前 DLC（DLC 扫描模式自增） */
static uint32_t s_dlc_step_tick = 0U;     /**< DLC 扫描模式上次切档时间戳 */

/**
 * @brief 初始化 PB7 为内部上拉输入，读取电平确定节点角色。
 * @return APP_NODE_ROLE_A（PB7=低）或 APP_NODE_ROLE_B（PB7=高）
 */
static app_node_role_t detect_node_role(void)
{
    LL_GPIO_InitTypeDef cfg = {0};

    NODE_ID_CLK_ENABLE();

    cfg.Pin = NODE_ID_PIN;
    cfg.Mode = LL_GPIO_MODE_INPUT;
    cfg.Pull = LL_GPIO_PULL_UP;           /* 内部上拉：悬空时读出 1 */
    LL_GPIO_Init(NODE_ID_PORT, &cfg);

    /* 稍微延时等上拉稳定后再读 */
    Delay_ms(2);

    if (LL_GPIO_IsInputPinSet(NODE_ID_PORT, NODE_ID_PIN) == 0U)
    {
        return APP_NODE_ROLE_A;           /**< PB7 接 GND → 节点 A */
    }
    return APP_NODE_ROLE_B;               /**< PB7 悬空 → 节点 B */
}

/**
 * @brief 初始化 PC13 LED 为推挽输出。
 */
static void init_led(void)
{
    LL_GPIO_InitTypeDef cfg = {0};

    LL_APB2_GRP1_EnableClock(LL_APB2_GRP1_PERIPH_GPIOC);

    cfg.Pin = NODE_LED_PIN;
    cfg.Mode = LL_GPIO_MODE_OUTPUT;
    cfg.Speed = LL_GPIO_SPEED_FREQ_LOW;
    cfg.OutputType = LL_GPIO_OUTPUT_PUSHPULL;
    LL_GPIO_Init(NODE_LED_PORT, &cfg);

    LL_GPIO_SetOutputPin(NODE_LED_PORT, NODE_LED_PIN);   /* 默认熄灭（低电平点亮） */
}

/**
 * @brief 翻转板载 LED（每完成一次有效收发调用一次）。
 */
static void led_toggle(void)
{
    LL_GPIO_TogglePin(NODE_LED_PORT, NODE_LED_PIN);
}

/**
 * @brief 按当前测试模式 + 节点角色选择使用的 CAN ID。
 */
static uint32_t select_tx_id(void)
{
    if (g_can_test_stats.test_mode == APP_TEST_MODE_EXT_FRAME)
    {
        return (g_can_test_stats.node_role == APP_NODE_ROLE_A)
                   ? APP_CAN_EXT_ID_A_TX
                   : APP_CAN_EXT_ID_B_TX;
    }
    return (g_can_test_stats.node_role == APP_NODE_ROLE_A)
               ? APP_CAN_ID_A_TX
               : APP_CAN_ID_B_TX;
}

/**
 * @brief 按当前测试模式 + 节点角色选择接收方的 CAN ID（用于滤波器）。
 */
static uint32_t select_rx_id(void)
{
    if (g_can_test_stats.test_mode == APP_TEST_MODE_EXT_FRAME)
    {
        return (g_can_test_stats.node_role == APP_NODE_ROLE_A)
                   ? APP_CAN_EXT_ID_B_TX
                   : APP_CAN_EXT_ID_A_TX;
    }
    return (g_can_test_stats.node_role == APP_NODE_ROLE_A)
               ? APP_CAN_ID_B_TX
               : APP_CAN_ID_A_TX;
}

/**
 * @brief 按节点角色 + 测试模式配置硬件滤波器。
 * @note 扩展帧模式要求 IDE 格式匹配，标准帧模式要求 IDE=0。
 */
static void configure_filter(void)
{
    can_filter_t filter;
    uint32_t rx_id = select_rx_id();

    memset(&filter, 0, sizeof(filter));

    if (g_can_test_stats.test_mode == APP_TEST_MODE_EXT_FRAME)
    {
        /* 扩展帧：RX ID 29 位全比较 + IDE 位必须为 1 */
        filter.id_type = CAN_ID_EXTENDED;
        filter.id = rx_id & CAN_EXT_ID_MASK;
        filter.id_mask = CAN_EXT_ID_MASK;
    }
    else
    {
        /* 标准帧：RX ID 11 位全比较 + IDE 位必须为 0 */
        filter.id_type = CAN_ID_STANDARD;
        filter.id = rx_id & CAN_STD_ID_MASK;
        filter.id_mask = CAN_STD_ID_MASK;
    }

    (void)BSP_CAN_SetFilter(&filter);
}

/**
 * @brief 组装一帧标准 CAN 数据帧。
 * @param id       CAN ID（标准 11 位或扩展 29 位，由 id_type 决定）
 * @param id_type  CAN_ID_STANDARD / CAN_ID_EXTENDED
 * @param seq      序列号
 * @param val      测试值
 * @param rec      自身 REC（填入 data[4]）
 * @param dlc      数据长度（0..8）
 * @return 组装好的 can_frame_t
 */
static can_frame_t build_frame(uint32_t id,
                               can_id_type_t id_type,
                               uint16_t seq,
                               uint16_t val,
                               uint8_t rec,
                               uint8_t dlc)
{
    can_frame_t frame;

    memset(&frame, 0, sizeof(frame));
    frame.id = id;
    frame.id_type = id_type;
    frame.frame_type = CAN_FRAME_DATA;
    frame.dlc = dlc;

    /* 载荷填充：前 4 字节为 Seq/Val/REC，后面按模式补固定测试码。
     * DLC < 4 时只填有效字节；DLC=0 时不填任何载荷。 */
    if (dlc > 0U) frame.data[0] = (uint8_t)(seq & 0xFFU);
    if (dlc > 1U) frame.data[1] = (uint8_t)((seq >> 8) & 0xFFU);
    if (dlc > 2U) frame.data[2] = (uint8_t)(val & 0xFFU);
    if (dlc > 3U) frame.data[3] = (uint8_t)((val >> 8) & 0xFFU);
    if (dlc > 4U) frame.data[4] = rec;
    if (dlc > 5U) frame.data[5] = APP_CAN_PATTERN_5;
    if (dlc > 6U) frame.data[6] = APP_CAN_PATTERN_6;
    if (dlc > 7U) frame.data[7] = APP_CAN_PATTERN_7;

    return frame;
}

/**
 * @brief 从接收到的帧中解析 Seq 和 Val（小端序），仅在前 4 字节有效时读取。
 */
static void parse_seq_val(const can_frame_t *frame, uint16_t *seq, uint16_t *val)
{
    *seq = 0U;
    *val = 0U;
    if (frame->dlc >= 2U)
    {
        *seq = (uint16_t)((uint16_t)frame->data[0] |
                          ((uint16_t)frame->data[1] << 8));
    }
    if (frame->dlc >= 4U)
    {
        *val = (uint16_t)((uint16_t)frame->data[2] |
                          ((uint16_t)frame->data[3] << 8));
    }
}

/**
 * @brief 比对应答帧与请求帧的载荷是否逐字节一致（DLC 扫描模式核心）。
 * @note data[4] 是对端上报的 REC，本身就是双向不同的字段，比对时跳过。
 * @return 1=完全一致，0=存在差异
 */
static uint8_t compare_payload(const can_frame_t *expect, const can_frame_t *actual)
{
    uint8_t i;

    if (expect->dlc != actual->dlc)
    {
        return 0U;
    }
    for (i = 0U; i < expect->dlc; ++i)
    {
        if (i == 4U)
        {
            continue;   /* data[4]=REC 是对端状态，跳过 */
        }
        if (expect->data[i] != actual->data[i])
        {
            return 0U;
        }
    }
    return 1U;
}

/**
 * @brief 按测试模式返回当前发送周期 (ms)。
 */
static uint32_t current_tx_period(void)
{
    switch (g_can_test_stats.test_mode)
    {
        case APP_TEST_MODE_DLC_SCAN:  return APP_CAN_TX_PERIOD_DLC_MS;
        case APP_TEST_MODE_STRESS:    return APP_CAN_TX_PERIOD_STRESS_MS;
        default:                      return APP_CAN_TX_PERIOD_MS;
    }
}

/**
 * @brief 按测试模式返回当前使用的 ID 格式。
 */
static can_id_type_t current_id_type(void)
{
    return (g_can_test_stats.test_mode == APP_TEST_MODE_EXT_FRAME)
               ? CAN_ID_EXTENDED
               : CAN_ID_STANDARD;
}

/**
 * @brief 刷新 CAN 硬件错误状态到统计结构体。
 */
static void update_error_status(void)
{
    can_error_status_t error_status;

    if (BSP_CAN_GetErrorStatus(&error_status) == CAN_STATUS_OK)
    {
        g_can_test_stats.tec = error_status.tec;
        g_can_test_stats.rec = error_status.rec;
        g_can_test_stats.error_warning = error_status.error_warning;
        g_can_test_stats.error_passive = error_status.error_passive;
        g_can_test_stats.bus_off = error_status.bus_off;
        g_can_test_stats.fifo0_overrun = error_status.fifo0_overrun;

        /* Bus-Off 优先标记 */
        if (error_status.bus_off)
        {
            g_can_test_stats.link_state = APP_LINK_BOFF;
        }
    }
}

/**
 * @brief 节点 A 任务：按模式发送 + 应答处理 + 超时判定。
 */
static void node_a_task(void)
{
    const uint32_t now = GetTick_ms();
    can_frame_t received;

    /* 1. DLC 扫描模式：每 APP_CAN_DLC_STEP_MS 切换一次目标 DLC（0..8 循环） */
    if (g_can_test_stats.test_mode == APP_TEST_MODE_DLC_SCAN)
    {
        if ((now - s_dlc_step_tick) >= APP_CAN_DLC_STEP_MS)
        {
            s_dlc_step_tick = now;
            s_current_dlc = (uint8_t)((s_current_dlc + 1U) % (CAN_MAX_DLC + 1U));
            g_can_test_stats.current_dlc = s_current_dlc;
        }
    }
    else
    {
        /* 其它模式：固定满载荷 8 字节 */
        s_current_dlc = CAN_MAX_DLC;
        g_can_test_stats.current_dlc = CAN_MAX_DLC;
    }

    /* 2. 按当前周期发送一帧请求 */
    if ((now - s_last_tx_tick) >= current_tx_period())
    {
        can_frame_t outgoing;
        uint8_t current_rec = (uint8_t)(g_can_test_stats.rec & 0xFFU);

        s_last_tx_tick = now;
        s_tx_timestamp = now;
        s_ack_pending = 1U;
        s_last_sent_seq = s_sequence;
        s_last_sent_val = (uint16_t)(s_sequence * 0x1F8BU);  /* 模拟传感器数据 */

        outgoing = build_frame(select_tx_id(), current_id_type(),
                              s_last_sent_seq, s_last_sent_val,
                              current_rec, s_current_dlc);

        g_can_test_stats.last_tx_id = outgoing.id;
        g_can_test_stats.last_tx_dlc = outgoing.dlc;

        if (BSP_CAN_Transmit(&outgoing, 20U) == CAN_STATUS_OK)
        {
            g_can_test_stats.tx_ok++;
            s_sequence++;
        }
        else
        {
            g_can_test_stats.tx_error++;
            s_ack_pending = 0U;   /* 发送失败，不等应答 */
        }
    }

    /* 3. 非阻塞接收应答帧 */
    while (BSP_CAN_Receive(&received, 0U) == CAN_STATUS_OK)
    {
        uint16_t rx_seq, rx_val;

        g_can_test_stats.rx_ok++;
        g_can_test_stats.last_rx_id = received.id;
        g_can_test_stats.last_rx_dlc = received.dlc;

        parse_seq_val(&received, &rx_seq, &rx_val);
        g_can_test_stats.last_seq = rx_seq;
        g_can_test_stats.last_val = rx_val;
        if (received.dlc >= 5U)
        {
            g_can_test_stats.peer_rec = received.data[4];
        }

        if (s_ack_pending != 0U)
        {
            /* 组装期望的载荷（用于 DLC 扫描逐字节比对） */
            can_frame_t expected = build_frame(select_tx_id(), current_id_type(),
                                               s_last_sent_seq, s_last_sent_val,
                                               (uint8_t)(g_can_test_stats.rec & 0xFFU),
                                               s_current_dlc);

            if (rx_seq == s_last_sent_seq && rx_val == s_last_sent_val &&
                compare_payload(&expected, &received))
            {
                /* 应答匹配：计算 RTT，更新极值 */
                uint16_t rtt = (uint16_t)(now - s_tx_timestamp);
                g_can_test_stats.ack_count++;
                g_can_test_stats.rx_match++;
                g_can_test_stats.rtt_ms = rtt;
                if (rtt > g_can_test_stats.rtt_max_ms)
                {
                    g_can_test_stats.rtt_max_ms = rtt;
                }
                g_can_test_stats.link_state = APP_LINK_OK;
                if (g_can_test_stats.test_mode == APP_TEST_MODE_DLC_SCAN)
                {
                    g_can_test_stats.dlc_match++;
                }
                led_toggle();
            }
            else
            {
                /* 序列号/值/载荷不匹配 */
                g_can_test_stats.rx_mismatch++;
                if (g_can_test_stats.test_mode == APP_TEST_MODE_DLC_SCAN)
                {
                    g_can_test_stats.payload_mismatch++;
                }
            }
            s_ack_pending = 0U;
        }
    }

    /* 4. 超时判定：超过 500ms 未收到应答 */
    if (s_ack_pending != 0U && (now - s_tx_timestamp) >= APP_CAN_TIMEOUT_MS)
    {
        g_can_test_stats.timeout_count++;
        if (g_can_test_stats.link_state != APP_LINK_BOFF)
        {
            g_can_test_stats.link_state = APP_LINK_LOST;
        }
        s_ack_pending = 0U;
    }
}

/**
 * @brief 节点 B 任务：非阻塞接收请求帧 + 立刻回传应答。
 */
static void node_b_task(void)
{
    const uint32_t now = GetTick_ms();
    can_frame_t received;

    /* 1. 非阻塞接收请求帧 */
    while (BSP_CAN_Receive(&received, 0U) == CAN_STATUS_OK)
    {
        can_frame_t reply;
        can_error_status_t err;
        uint8_t own_rec = 0U;

        g_can_test_stats.rx_ok++;
        g_can_test_stats.rx_valid++;
        g_can_test_stats.last_rx_id = received.id;
        g_can_test_stats.last_rx_dlc = received.dlc;
        g_can_test_stats.current_dlc = received.dlc;

        /* 读取自身 REC，填入回传帧 data[4]（仅当 DLC>=5 时有效） */
        if (BSP_CAN_GetErrorStatus(&err) == CAN_STATUS_OK)
        {
            own_rec = (uint8_t)(err.rec & 0xFFU);
        }

        /* 2. 原样回显：保留请求帧的 ID 类型、ID、DLC 和载荷，
         *    仅替换 ID 为 B 节点应答 ID，并把 data[4] 换成自身 REC。
         *    这样 A 节点可以做完整的逐字节比对。 */
        {
            can_id_type_t id_type = received.id_type;
            uint32_t reply_id = (id_type == CAN_ID_EXTENDED)
                                    ? APP_CAN_EXT_ID_B_TX
                                    : APP_CAN_ID_B_TX;

            reply = received;               /* 复制原帧（含 data[] 与 DLC） */
            reply.id = reply_id;
            reply.id_type = id_type;
            reply.frame_type = CAN_FRAME_DATA;
            if (reply.dlc >= 5U)
            {
                reply.data[4] = own_rec;   /* 用自身 REC 覆盖，A 节点比对时忽略该字节 */
            }
        }

        g_can_test_stats.last_tx_id = reply.id;
        g_can_test_stats.last_tx_dlc = reply.dlc;

        if (BSP_CAN_Transmit(&reply, 20U) == CAN_STATUS_OK)
        {
            g_can_test_stats.tx_ok++;
            g_can_test_stats.link_state = APP_LINK_OK;   /* 收到请求并成功回传 */
            s_last_rx_tick = now;
            led_toggle();
        }
        else
        {
            g_can_test_stats.tx_error++;
        }
    }

    /* 3. 超时判定：超过 500ms 未收到请求 → [WAIT] */
    if (s_last_rx_tick != 0U && (now - s_last_rx_tick) >= APP_CAN_TIMEOUT_MS)
    {
        if (g_can_test_stats.link_state != APP_LINK_BOFF)
        {
            g_can_test_stats.link_state = APP_LINK_LOST;   /* 节点 B 显示 [WAIT] */
        }
    }
}

/** @brief 初始化内部状态（不涉及 CAN 控制器） */
static void reset_app_state(app_can_test_mode_t mode)
{
    s_sequence = 0U;
    s_last_sent_seq = 0U;
    s_last_sent_val = 0U;
    s_ack_pending = 0U;
    s_last_tx_tick = GetTick_ms() - current_tx_period();  /* 立即触发首次发送 */
    s_last_rx_tick = 0U;
    s_current_dlc = CAN_MAX_DLC;
    s_dlc_step_tick = GetTick_ms();

    /* 清零应用层统计，但保留 CAN 控制器硬件错误计数（TEC/REC） */
    g_can_test_stats.test_mode = mode;
    g_can_test_stats.current_dlc = CAN_MAX_DLC;
    g_can_test_stats.dlc_match = 0U;
    g_can_test_stats.payload_mismatch = 0U;
    g_can_test_stats.rtt_max_ms = 0U;
    g_can_test_stats.ack_count = 0U;
    g_can_test_stats.timeout_count = 0U;
    g_can_test_stats.rx_match = 0U;
    g_can_test_stats.rx_mismatch = 0U;
    g_can_test_stats.tx_ok = 0U;
    g_can_test_stats.tx_error = 0U;
    g_can_test_stats.rx_ok = 0U;
    g_can_test_stats.rx_valid = 0U;
    g_can_test_stats.link_state = APP_LINK_LOST;
}

/** @brief 初始化 CAN 双节点回传测试 */
void App_CAN_Test_Init(void)
{
    can_status_t result;

    /* 清零统计结构体（volatile 需强制转换去掉限定符） */
    memset((void *)&g_can_test_stats, 0, sizeof(g_can_test_stats));

    /* 1. 硬件初始化：LED + 节点识别脚 */
    init_led();
    g_can_test_stats.node_role = detect_node_role();

    /* 2. 状态机进入初始化 */
    g_can_test_stats.state = APP_CAN_TEST_STATE_INITIALIZING;

    /* 3. 初始化 CAN（NORMAL 模式，真实总线通信） */
    reset_app_state(APP_TEST_MODE_PINGPONG);

    result = BSP_CAN_InitWithMode(BSP_CAN_MODE_NORMAL);
    g_can_test_stats.init_status = (int32_t)result;

    if (result == CAN_STATUS_OK)
    {
        /* 4. 按节点角色配置硬件滤波器 */
        configure_filter();
        g_can_test_stats.state = APP_CAN_TEST_STATE_RUNNING;
    }
    else
    {
        g_can_test_stats.state = APP_CAN_TEST_STATE_ERROR;
    }
}

/** @brief 运行时切换 CAN 工作模式（菜单 ENUM 回调用） */
void App_CAN_Test_ChangeMode(bsp_can_mode_t mode)
{
    can_status_t result;

    memset((void *)&g_can_test_stats, 0, sizeof(g_can_test_stats));
    g_can_test_stats.state = APP_CAN_TEST_STATE_INITIALIZING;
    g_can_test_stats.node_role = detect_node_role();   /* 保持角色不变 */

    reset_app_state(APP_TEST_MODE_PINGPONG);

    result = BSP_CAN_InitWithMode(mode);
    g_can_test_stats.init_status = (int32_t)result;

    if (result == CAN_STATUS_OK)
    {
        configure_filter();
        g_can_test_stats.state = APP_CAN_TEST_STATE_RUNNING;
    }
    else
    {
        g_can_test_stats.state = APP_CAN_TEST_STATE_ERROR;
    }
}

/** @brief 运行时切换测试场景（菜单 ENUM 回调用） */
void App_CAN_Test_ChangeTestMode(app_can_test_mode_t mode)
{
    if (mode > APP_TEST_MODE_STRESS)
    {
        return;
    }

    if (g_can_test_stats.state != APP_CAN_TEST_STATE_RUNNING)
    {
        return;   /* CAN 控制器未就绪，不能切 */
    }

    reset_app_state(mode);
    configure_filter();   /* 扩展帧模式需要重配滤波器 */
}

/** @brief 主循环轮询入口 */
void App_CAN_Test_Task(void)
{
    if (g_can_test_stats.state != APP_CAN_TEST_STATE_RUNNING)
    {
        return;
    }

    /* 1. 按角色执行对应任务 */
    if (g_can_test_stats.node_role == APP_NODE_ROLE_A)
    {
        node_a_task();
    }
    else
    {
        node_b_task();
    }

    /* 2. 刷新硬件错误状态（TEC/REC/Bus-Off） */
    update_error_status();
}
