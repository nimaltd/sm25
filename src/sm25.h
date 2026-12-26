/**
 * @file        sm25.h
 * @brief       SM25 fingerprint module on a UART, on the STM32 HAL.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
 * @linkedin    https://www.linkedin.com/in/nimaltd
 * @youtube     https://www.youtube.com/@nimaltd
 * @instagram   https://instagram.com/github.nimaltd
 *
 * @copyright   (c) 2026 Nima Askari (NimaLTD)
 *              SPDX-License-Identifier: Apache-2.0
 *              See LICENSE.md in the project root for the full license text.
 */

#ifndef SM25_H
#define SM25_H

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <stdbool.h>
#include <stdint.h>

#include "main.h"
#include "osal.h"
#include "sm25_version.h"

#ifdef __cplusplus
extern "C"
{
#endif

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

/** The bytes of a packet, either way. */
#define SM25_PACKET_SIZE        24U

/** Room for the answers that wait for a late program: four of them. */
#define SM25_RX_SIZE            (4U * SM25_PACKET_SIZE)

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief What a call returns.
 */
typedef enum
{
    SM25_ERR_NONE      = 0,  /**< Done, or a job was started.                                 */
    SM25_ERR_INVALID   = 1,  /**< No init, a UART that does not fit, or an id out of range.   */
    SM25_ERR_BUSY      = 2,  /**< A job runs.                                                 */
    SM25_ERR_UART      = 3,  /**< The command did not go out, or the reception broke off.     */
    SM25_ERR_TIMEOUT   = 4,  /**< The module does not answer.                                 */
    SM25_ERR_ANSWER    = 5,  /**< An answer with a bit wrong.                                 */
    SM25_ERR_MUTEX     = 6,  /**< The RTOS could not create or take the mutex.                */
    SM25_ERR_MODULE    = 7,  /**< The module failed, or refused it for a reason of its own.   */
    SM25_ERR_NO_FINGER = 8,  /**< Nobody touched it in time.                                  */
    SM25_ERR_CANCELLED = 9,  /**< sm25_cancel() ended it.                                     */
    SM25_ERR_IMAGE     = 10, /**< The finger was not well on the glass, or too dirty or dry.  */
    SM25_ERR_NO_MATCH  = 11, /**< Not one of the fingers, or not the one of that id.          */
    SM25_ERR_EMPTY     = 12, /**< No finger under that id, or none at all.                    */
    SM25_ERR_USED      = 13, /**< The id has a finger already.                                */
    SM25_ERR_DUPLICATE = 14, /**< The finger is there already, under another id.              */
    SM25_ERR_MISMATCH  = 15, /**< The three touches do not make one finger.                   */
    SM25_ERR_FULL      = 16, /**< No id is free.                                              */

} sm25_err_t;

/*****************************************************************************************************/
/**
 * @brief What a person has to do next, while a finger is enrolled.
 */
typedef enum
{
    SM25_PROMPT_PUT   = 0, /**< Put the finger on the glass.                         */
    SM25_PROMPT_LIFT  = 1, /**< Take it off.                                         */
    SM25_PROMPT_AGAIN = 2, /**< That touch was no good. Take it off, and put it on.  */

} sm25_prompt_t;

/*****************************************************************************************************/
/**
 * @brief What the library keeps for itself. Not yours to read or to change.
 */
typedef struct
{
    UART_HandleTypeDef *huart;               /**< The UART. NULL until sm25_init() has worked.     */
    osal_mutex_t       mutex;                /**< Lets one waiting call have the module at a time. */
    uint16_t           *answer;              /**< Where the number goes, in the caller's memory.   */
    uint32_t           limit;                /**< The time for what the job waits for now.         */
    uint32_t           start;                /**< HAL_GetTick() when that began.                   */
    uint16_t           command;              /**< The command of the job.                          */
    __IO uint8_t       step;                 /**< What the job is doing.                           */
    __IO bool          waited;               /**< The job is one a call waits for.                 */
    __IO bool          cancel;               /**< sm25_cancel() was called.                        */
    bool               answered;             /**< The command has its last answer.                 */
    bool               stopped;              /**< The cancel has its answer.                       */
    sm25_err_t         outcome;              /**< How a job that is being stopped will end.        */
    sm25_err_t         result;               /**< How the last job ended.                          */
    uint8_t            tx[SM25_PACKET_SIZE]; /**< The command.                                     */
    uint8_t            rx[SM25_RX_SIZE];     /**< Answers not looked at yet.                       */

} sm25_priv_t;

/*****************************************************************************************************/
/**
 * @brief An SM25. Declare one for each and hand it to sm25_init().
 */
typedef struct
{
    sm25_priv_t priv; /**< The library's own. */

} sm25_t;

/*
 * ****************************************************************************************************
 * Public function prototypes
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set up the module on a UART, and wait until it is there.
 */
sm25_err_t sm25_init(sm25_t *handle, UART_HandleTypeDef *huart);

/*****************************************************************************************************/
/**
 * @brief Get ready again after the module had its reset or its power back.
 */
sm25_err_t sm25_wake(sm25_t *handle);

/*****************************************************************************************************/
/**
 * @brief Put the module to sleep. Only its reset or its power wakes it, and then sm25_wake().
 */
sm25_err_t sm25_standby(sm25_t *handle);

/*****************************************************************************************************/
/**
 * @brief Wait for a finger, and find out whose it is.
 */
sm25_err_t sm25_identify(sm25_t *handle, uint16_t *id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief Wait for a finger, and find out if it is the one of an id.
 */
sm25_err_t sm25_verify(sm25_t *handle, uint16_t id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief Take a new finger under an id, with three touches. sm25_prompt_cb() says what to do.
 */
sm25_err_t sm25_enroll(sm25_t *handle, uint16_t id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief sm25_identify() as a job. Returns at once, and sm25_process() moves it on.
 */
sm25_err_t sm25_identify_nb(sm25_t *handle, uint16_t *id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief sm25_verify() as a job. Returns at once, and sm25_process() moves it on.
 */
sm25_err_t sm25_verify_nb(sm25_t *handle, uint16_t id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief sm25_enroll() as a job. Returns at once, and sm25_process() moves it on.
 */
sm25_err_t sm25_enroll_nb(sm25_t *handle, uint16_t id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief Move the job on, and say how it goes: SM25_ERR_BUSY while it runs, then how it ended.
 */
sm25_err_t sm25_process(sm25_t *handle);

/*****************************************************************************************************/
/**
 * @brief End the wait for a finger, from any thread or interrupt.
 */
void sm25_cancel(sm25_t *handle);

/*****************************************************************************************************/
/**
 * @brief Forget the finger of an id.
 */
sm25_err_t sm25_delete(sm25_t *handle, uint16_t id);

/*****************************************************************************************************/
/**
 * @brief Forget every finger.
 */
sm25_err_t sm25_delete_all(sm25_t *handle);

/*****************************************************************************************************/
/**
 * @brief How many fingers the module knows.
 */
sm25_err_t sm25_get_count(sm25_t *handle, uint16_t *count);

/*****************************************************************************************************/
/**
 * @brief The first id with no finger, for sm25_enroll().
 */
sm25_err_t sm25_get_free_id(sm25_t *handle, uint16_t *id);

/*****************************************************************************************************/
/**
 * @brief Tell the person what to do. Does nothing until you write your own.
 */
void sm25_prompt_cb(sm25_t *handle, sm25_prompt_t prompt);

#ifdef __cplusplus
}
#endif

#endif /* SM25_H */
