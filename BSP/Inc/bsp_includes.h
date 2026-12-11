/**
 * @file bsp_includes.h
 * @brief BSP 总头文件（原 MyApplication.h）
 * @details 裸机版统一头文件入口：包含系统基础头文件、标准库头文件及全部 BSP 模块头文件。
 *          已移除 FreeRTOS 相关头文件，工程不再依赖任何 RTOS。
 * @author 西伯利亚小菜狗
 * @version 2.0 (bare-metal)
 */
#ifndef __BSP_INCLUDES_H__
#define __BSP_INCLUDES_H__

/* Includes ------------------------------------------------------------------*/
#include "main.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>

/* BSP 模块 */
#include "delay.h"          /* 统一时间基准 Timebase */
#include "multi_button.h"   /* MultiButton 状态机（裸机） */
#include "key_port.h"       /* 按键硬件适配层 */
#include "i2c_interface.h"  /* 软件 / 硬件 IIC 接口 */
#include "oled_port.h"      /* OLED 移植层（引脚/地址配置 + 底层收发） */
#include "oled.h"           /* OLED 设备驱动 */
#include "ec11_port.h"      /* EC11 硬件编码器适配（TIM3） */
#include "free_menu.h"      /* 菜单核心库 */
#include "menu_hal.h"       /* 菜单 OLED 绘制抽象层 */
#include "app_menu_test.h"  /* 菜单测试应用层 */
#include "can_frame.h"      /* CAN 通用帧类型（无平台依赖） */
#include "sys_guard.h"      /* IWDG 看门狗 / 复位原因 / 时钟降级标志 */
#include "bsp_can.h"        /* STM32F103 板级 CAN1 接口（PB8/PB9 部分重映射） */
#include "app_can_test.h"   /* CAN 回环测试应用层（g_can_test_stats） */

#ifndef DEBUG
#define DEBUG 0
#endif
#if DEBUG
#define DEBUG_PRINTF(fmt, ...) printf(fmt, ##__VA_ARGS__)
#else
#define DEBUG_PRINTF(fmt, ...) do {} while (0)
#endif

#ifndef App_Printf
#define App_Printf(...) printf(__VA_ARGS__)
#endif

#endif /* __BSP_INCLUDES_H__ */
