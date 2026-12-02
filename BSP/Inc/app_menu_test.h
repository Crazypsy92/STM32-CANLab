/**
 * @file app_menu_test.h
 * @brief EC11 + OLED 菜单测试应用接口
 * @details 基于 adam-menu V4 的菜单演示：主菜单 → 子菜单（开关/计数/选择/FPS/信息）。
 * @author  西伯利亚小菜狗
 * @version 1.0
 */

#ifndef __APP_MENU_TEST_H__
#define __APP_MENU_TEST_H__

#include "main.h"

/**
 * @brief 菜单应用初始化：OLED、按键、编码器、菜单
 */
void AppMenuTest_Init(void);

/**
 * @brief 菜单应用主任务（在 main 循环中调用）
 * @note  非阻塞：处理按键/编码器事件、绘制菜单
 */
void AppMenuTest_Task(void);

#endif /* __APP_MENU_TEST_H__ */
