/*
Copyright 2023 NuPhy, Persama (@Persama) & jincao1

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "config.h"
#include "gpio.h"
#include "hal_lld.h"
#include "hal_usb.h"
#include "mcu_pwr.h"
#include "rgb_matrix.h"
#include "usb_main.h"

#include "mcu_stm32f0xx.h"
#include "../config.h"
#include "../wireless.h"
#include "../wireless/rf_driver.h"

#ifdef WS2812_SIDE_REFRESH
#    include "../drivers/ws2812-side-driver.h"
#endif
#include "../keyboard.h"

__attribute__((weak)) void nuphy_led_driver_wait_idle(void) {}
__attribute__((weak)) bool nuphy_led_driver_busy(void) {
    return false;
}
__attribute__((weak)) void nuphy_led_driver_invalidate(void) {}

#if defined(DRIVER_SIDE_DI_PIN)
#    define NUPHY_PREPARE_SIDE_DRIVER_FOR_SLEEP()    \
        do {                                         \
            gpio_set_pin_output(DRIVER_SIDE_DI_PIN); \
            gpio_write_pin_low(DRIVER_SIDE_DI_PIN);  \
        } while (0)
#else
#    define NUPHY_PREPARE_SIDE_DRIVER_FOR_SLEEP() \
        do {                                      \
        } while (0)
#endif

#if defined(RGB_DRIVER_SDB1) && defined(RGB_DRIVER_SDB2)
#    define NUPHY_RGB_POWER_OFF()                \
        do {                                     \
            gpio_set_pin_output(DC_BOOST_PIN);   \
            gpio_write_pin_low(DC_BOOST_PIN);    \
            gpio_set_pin_input(RGB_DRIVER_SDB1); \
            gpio_set_pin_input(RGB_DRIVER_SDB2); \
        } while (0)
#    define NUPHY_RGB_POWER_ON()                  \
        do {                                      \
            gpio_set_pin_output(DC_BOOST_PIN);    \
            gpio_write_pin_high(DC_BOOST_PIN);    \
            gpio_set_pin_output(RGB_DRIVER_SDB1); \
            gpio_write_pin_high(RGB_DRIVER_SDB1); \
            gpio_set_pin_output(RGB_DRIVER_SDB2); \
            gpio_write_pin_high(RGB_DRIVER_SDB2); \
        } while (0)
#elif defined(DRIVER_MATRIX_CS_PIN)
#    define NUPHY_RGB_POWER_OFF()                     \
        do {                                          \
            gpio_set_pin_output(DC_BOOST_PIN);        \
            gpio_write_pin_low(DC_BOOST_PIN);         \
            gpio_set_pin_input(DRIVER_MATRIX_CS_PIN); \
        } while (0)
#    define NUPHY_RGB_POWER_ON()                       \
        do {                                           \
            gpio_set_pin_output(DC_BOOST_PIN);         \
            gpio_write_pin_high(DC_BOOST_PIN);         \
            gpio_set_pin_output(DRIVER_MATRIX_CS_PIN); \
            gpio_write_pin_low(DRIVER_MATRIX_CS_PIN);  \
        } while (0)
#else
#    define NUPHY_RGB_POWER_OFF() \
        do {                      \
        } while (0)
#    define NUPHY_RGB_POWER_ON() \
        do {                     \
        } while (0)
#endif

#if defined(DRIVER_SIDE_CS_PIN)
#    define NUPHY_SIDE_POWER_OFF()                  \
        do {                                        \
            gpio_set_pin_input(DRIVER_SIDE_CS_PIN); \
        } while (0)
#    define NUPHY_SIDE_POWER_ON()                    \
        do {                                         \
            gpio_set_pin_output(DRIVER_SIDE_CS_PIN); \
            gpio_write_pin_low(DRIVER_SIDE_CS_PIN);  \
        } while (0)
#else
#    define NUPHY_SIDE_POWER_OFF() \
        do {                       \
        } while (0)
#    define NUPHY_SIDE_POWER_ON() \
        do {                      \
        } while (0)
#endif

__attribute__((weak)) void nuphy_matrix_wake_init(void) {
    extern void matrix_init_custom(void);

    matrix_init_custom();
}

static const pin_t row_pins[MATRIX_ROWS] = MATRIX_ROW_PINS;
static const pin_t col_pins[MATRIX_COLS] = MATRIX_COL_PINS;

static bool tim6_enabled = false;
static bool sleeping     = false;

static bool rgb_led_on  = 0;
// Power-on was requested while the LED driver was sending a frame.
static bool rgb_led_on_pending = 0;
static bool side_led_on = 0;
static bool rgb_led_powered_off  = 0;
static bool side_led_powered_off = 0;

void rgb_matrix_update_pwm_buffers(void);
void pwr_side_led_off(void);
void pwr_side_led_on(void);

void m_deinit_usb_072(void) {
    GPIO_InitTypeDef GPIO_InitStructure = {0};

    RCC_APB1PeriphResetCmd(RCC_APB1RSTR_USBRST, ENABLE);
    RCC_APB1PeriphResetCmd(RCC_APB1RSTR_USBRST, DISABLE);
    wait_ms(10);

    RCC_APB1PeriphClockCmd(RCC_APB1ENR_USBEN, DISABLE);

    GPIO_InitStructure.GPIO_Pin  = GPIO_Pin_11 | GPIO_Pin_12;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IN;
    GPIO_InitStructure.GPIO_PuPd = GPIO_PuPd_NOPULL;
    GPIO_Init((GPIO_TypeDef *)GPIOA, &GPIO_InitStructure);
}

void SYSCFG_EXTILineConfig(uint8_t EXTI_PortSourceGPIOx, uint8_t EXTI_PinSourcex) {
    uint32_t tmp = 0x00;

    tmp = ((uint32_t)0x0F) << (0x04 * (EXTI_PinSourcex & (uint8_t)0x03));
    SYSCFG->EXTICR[EXTI_PinSourcex >> 0x02] &= ~tmp;
    SYSCFG->EXTICR[EXTI_PinSourcex >> 0x02] |= (((uint32_t)EXTI_PortSourceGPIOx) << (0x04 * (EXTI_PinSourcex & (uint8_t)0x03)));
}

#define EXTI_PortSourceGPIOA ((uint8_t)0x00)
#define EXTI_PortSourceGPIOB ((uint8_t)0x01)
#define EXTI_PortSourceGPIOC ((uint8_t)0x02)
#define EXTI_PortSourceGPIOD ((uint8_t)0x03)

void enter_deep_sleep(void) {
    nuphy_wireless_status_t status;
    nuphy_wireless_get_status(&status);
    nuphy_rf_request_sleep(status.rf_state == NUPHY_WIRELESS_STATE_CONNECTED);

    if (tim6_enabled) TIM_Cmd(TIM6, DISABLE);

    for (int i = 0; i < ARRAY_SIZE(col_pins); i++) {
        gpio_set_pin_output(col_pins[i]);
        gpio_write_pin_high(col_pins[i]);
    }

    for (int i = 0; i < ARRAY_SIZE(row_pins); i++) {
        gpio_set_pin_input_low(row_pins[i]);
    }

    led_pwr_sleep_handle();

    gpio_set_pin_output(DEVICE_MODE_PIN);
    gpio_write_pin_low(DEVICE_MODE_PIN);

    gpio_set_pin_output(OS_MODE_PIN);
    gpio_write_pin_low(OS_MODE_PIN);

    NUPHY_PREPARE_SIDE_DRIVER_FOR_SLEEP();

    gpio_set_pin_output(NRF_TEST_PIN);
    gpio_write_pin_high(NRF_TEST_PIN);

    gpio_set_pin_input(NRF_WAKEUP_PIN);
    gpio_write_pin_low(NRF_WAKEUP_PIN);

    clear_report_buffer_and_queue();

    SYSCFG_EXTILineConfig(EXTI_PORT_R0, EXTI_PIN_R0);
    SYSCFG_EXTILineConfig(EXTI_PORT_R1, EXTI_PIN_R1);
    SYSCFG_EXTILineConfig(EXTI_PORT_R2, EXTI_PIN_R2);
    SYSCFG_EXTILineConfig(EXTI_PORT_R3, EXTI_PIN_R3);
    SYSCFG_EXTILineConfig(EXTI_PORT_R4, EXTI_PIN_R4);
    SYSCFG_EXTILineConfig(EXTI_PORT_R5, EXTI_PIN_R5);

    const uint32_t wake_lines = (1u << EXTI_PIN_R0) | (1u << EXTI_PIN_R1) | (1u << EXTI_PIN_R2) | (1u << EXTI_PIN_R3) | (1u << EXTI_PIN_R4) | (1u << EXTI_PIN_R5);

    // Discard stale GPIO edges after setup. Hold IRQ handlers until WFI returns
    // so they cannot consume a new key edge before STOP entry.
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();
    EXTI_ClearFlag(0xFFFFu);
    NVIC_ClearPendingIRQ(EXTI0_1_IRQn);
    NVIC_ClearPendingIRQ(EXTI2_3_IRQn);
    NVIC_ClearPendingIRQ(EXTI4_15_IRQn);

    EXTI_InitTypeDef m_exti = {
        .EXTI_Line    = wake_lines,
        .EXTI_LineCmd = ENABLE,
        .EXTI_Mode    = EXTI_Mode_Interrupt,
        .EXTI_Trigger = EXTI_Trigger_Rising, // A pressed key connects a high column to a pulled-down row.
    };
    EXTI_Init(&m_exti);

    NVIC_InitTypeDef NVIC_InitStructure;
    NVIC_InitStructure.NVIC_IRQChannel         = EXTI4_15_IRQn;
    NVIC_InitStructure.NVIC_IRQChannelPriority = 0;
    NVIC_InitStructure.NVIC_IRQChannelCmd      = ENABLE;
    NVIC_Init(&NVIC_InitStructure);
    NVIC_InitStructure.NVIC_IRQChannel = EXTI0_1_IRQn;
    NVIC_Init(&NVIC_InitStructure);
    NVIC_InitStructure.NVIC_IRQChannel = EXTI2_3_IRQn;
    NVIC_Init(&NVIC_InitStructure);

    // A key pressed before the lines were armed made its edge already; it
    // would not wake the board. Stay awake if any row is high.
    bool key_held = false;
    for (uint8_t i = 0; i < ARRAY_SIZE(row_pins); i++) {
        key_held |= gpio_read_pin(row_pins[i]);
    }
    if (!key_held) {
        PWR_EnterSTOPMode(PWR_Regulator_LowPower, PWR_STOPEntry_WFI);
    }
    EXTI->IMR &= ~wake_lines;
    EXTI->RTSR &= ~wake_lines;
    __set_PRIMASK(primask);
}

void exit_deep_sleep(void) {
    nuphy_wireless_status_t status;
    nuphy_matrix_wake_init();

#if (WORK_MODE == THREE_MODE)
    gpio_set_pin_input_high(DEVICE_MODE_PIN);
#endif
    gpio_set_pin_input_high(OS_MODE_PIN);

#if (WORK_MODE == THREE_MODE)
    gpio_set_pin_output(NRF_WAKEUP_PIN);
    gpio_write_pin_high(NRF_WAKEUP_PIN);
#endif

    stm32_clock_init();

    if (tim6_enabled) TIM_Cmd(TIM6, ENABLE);

#if (WORK_MODE == THREE_MODE)
    nuphy_rf_prepare_wakeup();
#endif
    // Restore the LEDs only after the system clock is back at its normal rate.
    led_pwr_wake_handle();

    nuphy_wireless_get_status(&status);
    if (status.link_mode == LINK_USB) {
        if (USB_DRIVER.state == USB_SUSPENDED) {
            usb_lld_wakeup_host(&USB_DRIVER);
        }
    }
}

void enter_light_sleep(void) {
#if (WORK_MODE == THREE_MODE)
    nuphy_wireless_status_t status;
    nuphy_rf_sync_status();
    nuphy_wireless_get_status(&status);
    nuphy_rf_request_sleep(status.rf_state == NUPHY_WIRELESS_STATE_CONNECTED);
    clear_report_buffer_and_queue();
#endif
    led_pwr_sleep_handle();
    sleeping = true;
}

void exit_light_sleep(void) {
    nuphy_wireless_status_t status;
    sleeping = false;

#if (WORK_MODE == THREE_MODE)
    nuphy_rf_prepare_wakeup();
#endif
    led_pwr_wake_handle();
    nuphy_wireless_get_status(&status);
    if (status.link_mode == LINK_USB) {
        if (USB_DRIVER.state == USB_SUSPENDED) {
            usb_lld_wakeup_host(&USB_DRIVER);
        }
    }
}

void led_pwr_sleep_handle(void) {
    // A driver that sends frames from its own thread must be idle before the
    // LED rail is cut and the MCU stops its clocks.
    nuphy_led_driver_wait_idle();

    rgb_led_powered_off  = false;
    side_led_powered_off = false;

    if (rgb_led_on || rgb_led_on_pending) {
        rgb_led_powered_off = true;
        pwr_rgb_led_off();
    }
    if (side_led_on) {
        side_led_powered_off = true;
        pwr_side_led_off();
    }
}

void side_rgb_refresh(void);

void led_pwr_wake_handle(void) {
    if (rgb_led_powered_off) {
        // Re-init the driver and start streaming an all-black frame while the
        // LED rail is still off, so the LEDs never latch stale or glitched data
        // (seen as a full-board flash) when power comes back.
        rgb_matrix_driver.init();
        rgb_matrix_set_color_all(0, 0, 0);
        rgb_matrix_update_pwm_buffers();
        // A threaded driver may still be sending that frame; the rail then
        // comes up from led_pwr_task() once it is out, without holding up the
        // matrix scan.
        pwr_rgb_led_on();
    }
    if (side_led_powered_off) {
        pwr_side_led_on();
        side_rgb_refresh();
    }
}

void pwr_rgb_led_off(void) {
    rgb_led_on_pending = false;
    if (!rgb_led_on) return;

    NUPHY_RGB_POWER_OFF();
    rgb_led_on = 0;
}

void pwr_rgb_led_on(void) {
    if (sleeping || rgb_led_on) return;

    // A transfer that straddles the power edge can leave a chip without part
    // of its frame, which it then keeps.
    if (nuphy_led_driver_busy()) {
        rgb_led_on_pending = true;
        return;
    }
    rgb_led_on_pending = false;

    NUPHY_RGB_POWER_ON();
    rgb_led_on = 1;

#ifdef WS2812_SIDE_REFRESH
    // The matrix boost rail also supplies the physical side chain.
    side_ws2812_invalidate();
#endif
    // A flush while the rail was off does not restore the hardware PWM.
    nuphy_led_driver_invalidate();
}

void led_pwr_task(void) {
    if (rgb_led_on_pending) pwr_rgb_led_on();
}

bool led_pwr_on_pending(void) {
    return rgb_led_on_pending;
}

void pwr_side_led_off(void) {
    if (!side_led_on) return;

    NUPHY_SIDE_POWER_OFF();
    side_led_on = 0;
}

void pwr_side_led_on(void) {
    if (sleeping || side_led_on) return;

    NUPHY_SIDE_POWER_ON();
    side_led_on = 1;
#ifdef WS2812_SIDE_REFRESH
    side_ws2812_invalidate();
#endif
}

bool is_rgb_led_on(void) {
    return rgb_led_on;
}

bool is_side_led_on(void) {
    return side_led_on;
}

void EXTI_ClearFlag(uint32_t EXTI_Line) {
    EXTI->PR = EXTI_Line;
}

#define STM32_EXTI_0_1_HANDLER Vector54
OSAL_IRQ_HANDLER(STM32_EXTI_0_1_HANDLER) {
    EXTI->PR = 0xffff;
}

#define STM32_EXTI_2_3_HANDLER Vector58
OSAL_IRQ_HANDLER(STM32_EXTI_2_3_HANDLER) {
    EXTI->PR = 0xffff;
}

#define STM32_EXTI_4_15_HANDLER Vector5C
OSAL_IRQ_HANDLER(STM32_EXTI_4_15_HANDLER) {
    EXTI->PR = 0xffff;
}

void EXTI_DeInit(void) {
    EXTI->IMR  = 0x0F940000;
    EXTI->EMR  = 0x00000000;
    EXTI->RTSR = 0x00000000;
    EXTI->FTSR = 0x00000000;
    EXTI->PR   = 0x006BFFFF;
}

void EXTI_Init(EXTI_InitTypeDef *EXTI_InitStruct) {
    uint32_t tmp = 0;

    tmp = (uint32_t)EXTI_BASE;

    if (EXTI_InitStruct->EXTI_LineCmd != DISABLE) {
        EXTI->IMR &= ~EXTI_InitStruct->EXTI_Line;
        EXTI->EMR &= ~EXTI_InitStruct->EXTI_Line;

        tmp += EXTI_InitStruct->EXTI_Mode;
        *(__IO uint32_t *)tmp |= EXTI_InitStruct->EXTI_Line;

        EXTI->RTSR &= ~EXTI_InitStruct->EXTI_Line;
        EXTI->FTSR &= ~EXTI_InitStruct->EXTI_Line;

        if (EXTI_InitStruct->EXTI_Trigger == EXTI_Trigger_Rising_Falling) {
            EXTI->RTSR |= EXTI_InitStruct->EXTI_Line;
            EXTI->FTSR |= EXTI_InitStruct->EXTI_Line;
        } else {
            tmp = (uint32_t)EXTI_BASE;
            tmp += EXTI_InitStruct->EXTI_Trigger;

            *(__IO uint32_t *)tmp |= EXTI_InitStruct->EXTI_Line;
        }
    } else {
        tmp += EXTI_InitStruct->EXTI_Mode;
        *(__IO uint32_t *)tmp &= ~EXTI_InitStruct->EXTI_Line;
    }
}

void EXTI_StructInit(EXTI_InitTypeDef *EXTI_InitStruct) {
    EXTI_InitStruct->EXTI_Line    = 0;
    EXTI_InitStruct->EXTI_Mode    = EXTI_Mode_Interrupt;
    EXTI_InitStruct->EXTI_Trigger = EXTI_Trigger_Falling;
    EXTI_InitStruct->EXTI_LineCmd = DISABLE;
}

#if (0)
void mcu_timer6_init(void) {
    NVIC_InitTypeDef        NVIC_InitStructure;
    TIM_TimeBaseInitTypeDef TIM_TimeBaseStructure;

    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM6, ENABLE);

    NVIC_InitStructure.NVIC_IRQChannel         = TIM6_IRQn;
    NVIC_InitStructure.NVIC_IRQChannelPriority = 0;
    NVIC_InitStructure.NVIC_IRQChannelCmd      = ENABLE;
    NVIC_Init(&NVIC_InitStructure);

    TIM_TimeBaseStructure.TIM_Period        = 1000 - 1;
    TIM_TimeBaseStructure.TIM_Prescaler     = 48 - 1;
    TIM_TimeBaseStructure.TIM_ClockDivision = 0;
    TIM_TimeBaseStructure.TIM_CounterMode   = TIM_CounterMode_Up;
    TIM_TimeBaseInit(TIM6, &TIM_TimeBaseStructure);

    TIM_ITConfig(TIM6, TIM_IT_Update, ENABLE);
    TIM_Cmd(TIM6, ENABLE);

    tim6_enabled = true;
}

volatile uint8_t idle_sleep_cnt = 0;
OSAL_IRQ_HANDLER(STM32_TIM6_HANDLER) {
    if (TIM_GetFlagStatus(TIM6, TIM_FLAG_Update) != ST_RESET) {
        TIM_ClearFlag(TIM6, TIM_FLAG_Update);
        idle_sleep_cnt++;
    }
}

void idle_enter_sleep(void) {
    TIM6->CNT      = 0;
    idle_sleep_cnt = 0;
    while (idle_sleep_cnt < 1) {
        PWR_EnterSleepMode(PWR_SLEEPEntry_WFI);
    }
}
#endif
