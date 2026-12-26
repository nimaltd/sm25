/**
 * @file        main.h
 * @brief       Host stub standing in for the CubeMX generated main.h and the HAL.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
 *
 * @copyright   (c) 2026 Nima Askari (NimaLTD)
 *              SPDX-License-Identifier: Apache-2.0
 *              See LICENSE.md in the project root for the full license text.
 *
 * @note        This file exists only so the library can be compiled and tested
 *              on a PC. It is not part of the shipped library, and it is never
 *              on the include path of a real STM32 build. test_sm25.c plays the
 *              UART and the module behind it.
 */

#ifndef MAIN_H
#define MAIN_H

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <stdint.h>

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

/* CMSIS spells volatile this way, and the HAL a default that another file replaces. */
#define __IO                    volatile
#define __weak                  __attribute__((weak))

/* As the HAL defines it with USE_FULL_ASSERT set, so the tests see a NULL
   argument stopped. The tests define assert_failed(). */
#define assert_param(expr)      ((expr) ? (void)0U : assert_failed((uint8_t *)__FILE__, __LINE__))

#define HAL_MAX_DELAY           0xFFFFFFFFU

/* The values the STM32G4 has. */
#define UART_WORDLENGTH_8B      0x00000000U
#define UART_WORDLENGTH_9B      0x00001000U
#define UART_PARITY_NONE        0x00000000U
#define UART_PARITY_EVEN        0x00000400U
#define HAL_UART_STATE_READY    0x00000020U
#define HAL_UART_STATE_BUSY_TX  0x00000021U
#define HAL_UART_STATE_BUSY_RX  0x00000022U

/* Only the newer families have a FIFO. The tests build with one and without. */
#ifndef STUB_NO_FIFO
#define UART_FIFOMODE_ENABLE    0x20000000U
#endif

#define __HAL_UART_CLEAR_OREFLAG(h)     uart_clear_overrun(h)

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief What HAL functions return.
 */
typedef enum
{
    HAL_OK      = 0, /**< Done.    */
    HAL_ERROR   = 1, /**< Refused. */
    HAL_BUSY    = 2, /**< Busy.    */
    HAL_TIMEOUT = 3, /**< Late.    */

} HAL_StatusTypeDef;

/*****************************************************************************************************/
/**
 * @brief The settings of a UART the library looks at.
 */
typedef struct
{
    uint32_t BaudRate;   /**< Bits a second.                    */
    uint32_t WordLength; /**< UART_WORDLENGTH_, with the parity. */
    uint32_t Parity;     /**< UART_PARITY_.                     */

} UART_InitTypeDef;

/*****************************************************************************************************/
/**
 * @brief The HAL's handle of a UART.
 */
typedef struct
{
    UART_InitTypeDef Init;        /**< Its settings.                              */
    uint8_t          *pRxBuffPtr; /**< Where the next byte goes.                  */
    __IO uint16_t    RxXferCount; /**< Bytes still to come.                       */
    __IO uint32_t    gState;      /**< HAL_UART_STATE_BUSY_TX while it sends.     */
    __IO uint32_t    RxState;     /**< HAL_UART_STATE_BUSY_RX while it receives.  */

} UART_HandleTypeDef;

/*
 * ****************************************************************************************************
 * Public function prototypes
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Where a failed assert_param lands. The tests define it.
 */
void assert_failed(uint8_t *file, uint32_t line);

/*****************************************************************************************************/
/**
 * @brief The current tick, from the clock of the tests.
 */
uint32_t HAL_GetTick(void);

/*****************************************************************************************************/
/**
 * @brief For the real osal only, when CI compiles sm25 against it. The tests never call it.
 */
void HAL_Delay(uint32_t Delay);

/*****************************************************************************************************/
/**
 * @brief For the real osal only, when CI compiles sm25 against it. The tests never call it.
 */
uint32_t __get_IPSR(void);

/*****************************************************************************************************/
/**
 * @brief PRIMASK, 1 while every interrupt is masked.
 */
uint32_t __get_PRIMASK(void);

/*****************************************************************************************************/
/**
 * @brief Set PRIMASK.
 */
void __set_PRIMASK(uint32_t priMask);

/*****************************************************************************************************/
/**
 * @brief Mask every interrupt.
 */
void __disable_irq(void);

/*****************************************************************************************************/
/**
 * @brief Send by interrupt. The bytes are read as they go out.
 */
HAL_StatusTypeDef HAL_UART_Transmit_IT(UART_HandleTypeDef *huart, const uint8_t *pData, uint16_t Size);

/*****************************************************************************************************/
/**
 * @brief Receive by interrupt.
 */
HAL_StatusTypeDef HAL_UART_Receive_IT(UART_HandleTypeDef *huart, uint8_t *pData, uint16_t Size);

/*****************************************************************************************************/
/**
 * @brief Stop sending and receiving.
 */
HAL_StatusTypeDef HAL_UART_Abort(UART_HandleTypeDef *huart);

/*****************************************************************************************************/
/**
 * @brief Turn the FIFO off.
 */
HAL_StatusTypeDef HAL_UARTEx_DisableFifoMode(UART_HandleTypeDef *huart);

/*****************************************************************************************************/
/**
 * @brief Forget that a byte was overwritten.
 */
void uart_clear_overrun(UART_HandleTypeDef *huart);

#endif /* MAIN_H */
