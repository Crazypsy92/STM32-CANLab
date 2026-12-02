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
    MENU_END_ITEM(),
};

static MenuItem s_items_display[] = {
    MENU_TITLE_ITEM("Display"),
    MENU_INT_ITEM("Bright",  &s_contrast, 15, 255, 16, on_contrast_change),
    MENU_TOGGLE_ITEM("Invert", &s_disp_invert, on_invert_change),
    MENU_TOGGLE_ITEM("Flip",   &s_disp_flip,   on_flip_change),
    MENU_TOGGLE_ITEM("Wrap",   &s_wrap_scroll, on_wrap_change),
    MENU_ENUM_ITEM("Anim",   &s_anim_mode, k_anim_opts, 3, on_anim_change),
    MENU_END_ITEM(),
};

static MenuItem s_items_monitor[] = {
    MENU_TITLE_ITEM("Monitor"),
    MENU_VALUE_ITEM("UpTime", get_uptime,  "s", NULL),
    MENU_VALUE_ITEM("Steps",  get_steps,   "",  NULL),
    MENU_VALUE_ITEM("RawCnt", get_raw,     "",  NULL),
    MENU_VALUE_ITEM("I2CErr", get_i2c_err, "",  on_clear_i2c),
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
}

void AppMenuTest_Task(void)
{
    static uint32_t s_btn_tick  = 0;
    static uint32_t s_last_sec  = 0xFFFFFFFFUL;
    static int32_t  s_last_step = 0;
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

        /* 1. 编码器事件注入（编辑态由 free_menu 内部自动接管调值） */
        int32_t diff = EC11_GetDiff();
        if (diff > 0)      menu_event_inject_focus(MENU_EVENT_WHEEL_UP);
        else if (diff < 0) menu_event_inject_focus(MENU_EVENT_WHEEL_DOWN);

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

        /* 3. Monitor 页动态监控数据按需标脏 */
        if (menu_get_focus() == &s_menu_monitor)
        {
            uint32_t sec  = GetTick_ms() / 1000U;
            int32_t  step = EC11_GetSteps();
            if (sec != s_last_sec || step != s_last_step)
            {
                s_last_sec  = sec;
                s_last_step = step;
                menu_mark_dirty();
            }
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
