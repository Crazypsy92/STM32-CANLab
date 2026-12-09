/**
 * @file app_can_test.h
 * @brief CAN 双节点乒乓回传测试应用接口（OLED 菜单适配版）
 * @details 基于同一份代码，通过 PB7 电平自动区分节点 A/B：
 *          - 节点 A（PB7=GND）：每 200ms 发送 ID=0x101，等待对端回传 ID=0x102
 *          - 节点 B（PB7=悬空/上拉）：收到 ID=0x101 后立刻回传 ID=0x102
 *          硬件滤波器按节点角色分别只允许对应 ID 通过，减少总线噪声干扰。
 *          所有统计写入 g_can_test_stats，供 OLED Monitor 菜单实时查看。
 */
#ifndef __APP_CAN_TEST_H__
#define __APP_CAN_TEST_H__

#include "can_frame.h"
#include "bsp_can.h"
#include <stdint.h>

/** @brief CAN 测试应用状态机 */
typedef uint8_t app_can_test_state_t;
enum
{
    APP_CAN_TEST_STATE_RESET = 0U,     /**< 尚未初始化 */
    APP_CAN_TEST_STATE_INITIALIZING,   /**< 正在初始化 CAN */
    APP_CAN_TEST_STATE_RUNNING,        /**< 测试任务正常运行 */
    APP_CAN_TEST_STATE_ERROR           /**< 初始化失败 */
};

/** @brief 节点角色枚举 */
typedef uint8_t app_node_role_t;
enum
{
    APP_NODE_ROLE_A = 0U,   /**< 主动发起方：发送 ID=0x101，接收应答 ID=0x102 */
    APP_NODE_ROLE_B = 1U    /**< 应答回传方：接收 ID=0x101，回传 ID=0x102 */
};

/** @brief 链路状态枚举 */
typedef uint8_t app_link_state_t;
enum
{
    APP_LINK_OK    = 0U,   /**< 节点 A: [OK] 收到应答；节点 B: [LINK] 收到请求 */
    APP_LINK_LOST  = 1U,   /**< 节点 A: [LOST] 超时无应答；节点 B: [WAIT] 超时无请求 */
    APP_LINK_BOFF  = 2U    /**< Bus-Off，硬件错误计数超限 */
};

/** @brief 测试场景枚举（菜单 ENUM 绑定） */
typedef uint8_t app_can_test_mode_t;
enum
{
    APP_TEST_MODE_PINGPONG = 0U,  /**< 基础乒乓：标准帧，固定 8 字节，200ms */
    APP_TEST_MODE_DLC_SCAN  = 1U,  /**< DLC 扫描：A 节点 DLC 在 0..8 循环，B 节点逐字节回显比对 */
    APP_TEST_MODE_EXT_FRAME = 2U,  /**< 扩展帧：换用 29-bit ID，验证扩展格式滤波器 */
    APP_TEST_MODE_STRESS    = 3U   /**< 总线压力：10ms 周期满载荷，观察 RTT/TEC/REC 上升 */
};

/** @brief 双节点回传测试使用的标准帧 ID */
#define APP_CAN_ID_A_TX   (0x101U)   /**< 节点 A 发送帧 ID（标准帧模式） */
#define APP_CAN_ID_B_TX   (0x102U)   /**< 节点 B 发送帧 ID（标准帧模式） */

/** @brief 扩展帧测试使用的 29-bit ID（CAN ID 掩码自动截断到 29 位） */
#define APP_CAN_EXT_ID_A_TX  (0x18DA0F11UL)   /**< 节点 A 发送帧 ID（扩展帧模式） */
#define APP_CAN_EXT_ID_B_TX  (0x18DA0F12UL)   /**< 节点 B 发送帧 ID（扩展帧模式） */

/** @brief 双节点回传测试参数 */
#define APP_CAN_TX_PERIOD_MS     (200U)   /**< 节点 A 发送周期（乒乓模式） */
#define APP_CAN_TX_PERIOD_DLC_MS (300U)   /**< DLC 扫描模式每档发送周期 */
#define APP_CAN_TX_PERIOD_STRESS_MS (10U) /**< 总线压力模式发送周期 */
#define APP_CAN_DLC_STEP_MS      (800U)   /**< DLC 扫描模式每档切换间隔 */
#define APP_CAN_TIMEOUT_MS       (500U)   /**< 超时判定阈值 */
#define APP_CAN_PATTERN_5        (0x55U)  /**< 位填充测试码 [5] */
#define APP_CAN_PATTERN_6        (0xAAU)  /**< 位填充测试码 [6] */
#define APP_CAN_PATTERN_7        (0xF0U)   /**< 位填充测试码 [7] */

/**
 * @brief CAN 双节点乒乓回传测试统计信息。
 * @note 全局统计对象声明为 volatile，菜单/调试器可直接观察。
 */
typedef struct
{
    /* ---- 通用状态（保留原有字段，向后兼容） ---- */
    app_can_test_state_t state;     /**< 当前测试应用状态 */
    int32_t  init_status;           /**< BSP_CAN_Init() 返回状态 */
    uint32_t tx_ok;                 /**< 发送成功次数 */
    uint32_t tx_error;              /**< 发送失败次数 */
    uint32_t rx_ok;                 /**< 成功接收次数 */
    uint32_t rx_match;              /**< 收发内容匹配次数（=ACK 数，仅 A 节点） */
    uint32_t rx_mismatch;           /**< 收发内容不匹配次数 */
    uint32_t last_tx_id;            /**< 最近一次发送帧 ID */
    uint32_t last_rx_id;            /**< 最近一次接收帧 ID */
    uint8_t  last_tx_dlc;           /**< 最近一次发送帧 DLC */
    uint8_t  last_rx_dlc;           /**< 最近一次接收帧 DLC */
    uint16_t tec;                   /**< 发送错误计数器 */
    uint16_t rec;                   /**< 接收错误计数器 */
    uint8_t  error_warning;         /**< Error Warning 状态 */
    uint8_t  error_passive;         /**< Error Passive 状态 */
    uint8_t  bus_off;               /**< Bus-Off 状态 */
    uint8_t  fifo0_overrun;         /**< FIFO0 溢出标志 */

    /* ---- 双节点乒乓回传新增字段 ---- */
    app_node_role_t node_role;      /**< 本节点角色：A 或 B */
    app_link_state_t link_state;    /**< 链路状态：OK / LOST / BOFF */
    uint32_t ack_count;             /**< A 节点：收到正确应答的次数 */
    uint32_t timeout_count;         /**< 超时断连次数累计 */
    uint16_t rtt_ms;                /**< 最近一次往返耗时 (ms) */
    uint16_t rtt_max_ms;            /**< 本次测试周期内的最大 RTT（压力测试重点观察项） */
    uint16_t last_seq;              /**< 最近收发的序列号 */
    uint16_t last_val;              /**< 最近收发的校验值 */
    uint8_t  peer_rec;              /**< 对端最近上报的 REC（节点 B 回传自身 REC） */
    uint32_t rx_valid;              /**< B 节点：收到的有效请求帧数 */
    uint32_t rx_dropped;           /**< 被硬件滤波器丢弃的帧数（调试用，通常为 0） */

    /* ---- 多测试场景扩展字段 ---- */
    app_can_test_mode_t test_mode;  /**< 当前测试模式（PINGPONG/DLC/EXT/STRESS） */
    uint8_t  current_dlc;            /**< 当前正在扫描的 DLC（DLC 扫描模式） */
    uint32_t dlc_match;             /**< DLC 扫描：逐字节比对通过的帧数 */
    uint32_t payload_mismatch;      /**< 逐字节比对失败次数（载荷不一致） */
} app_can_test_stats_t;

/** @brief CAN 测试统计信息全局对象，菜单/调试器观察入口 */
extern volatile app_can_test_stats_t g_can_test_stats;

/**
 * @brief 初始化 CAN 双节点回传测试。
 * @details 读取 PB7 电平确定节点角色 → 初始化 CAN(NORMAL 模式) →
 *          按角色配置硬件滤波器 → 清零统计。
 */
void App_CAN_Test_Init(void);

/**
 * @brief 运行时切换 CAN 工作模式（菜单 ENUM 回调用）
 * @param mode 目标模式：BSP_CAN_MODE_NORMAL / LOOPBACK / SILENT / SILENT_LOOPBACK
 * @note 内部会先 DeInit 再用新模式 Init，并清零统计与发送序列
 */
void App_CAN_Test_ChangeMode(bsp_can_mode_t mode);

/**
 * @brief 运行时切换测试场景（菜单 ENUM 回调用）
 * @param mode 目标测试场景：APP_TEST_MODE_PINGPONG / DLC_SCAN / EXT_FRAME / STRESS
 * @note 不清零 CAN 控制器，只重置应用层状态、重配滤波器（扩展帧模式）和统计
 */
void App_CAN_Test_ChangeTestMode(app_can_test_mode_t mode);

/**
 * @brief 执行一次 CAN 双节点回传测试轮询（主循环周期调用）。
 * @details 节点 A：每 200ms 发送一帧，检查应答，计算 RTT，判定超时。
 *          节点 B：非阻塞接收请求帧，立刻回传应答帧。
 */
void App_CAN_Test_Task(void);

#endif /* __APP_CAN_TEST_H__ */
