/**
 * @file        sm25.c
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

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include "sm25.h"

#include <stddef.h>
#include <string.h>

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

/* The commands. */
#define SM25_CMD_VERIFY         0x0101U
#define SM25_CMD_IDENTIFY       0x0102U
#define SM25_CMD_ENROLL         0x0103U
#define SM25_CMD_DELETE         0x0105U
#define SM25_CMD_DELETE_ALL     0x0106U
#define SM25_CMD_FREE_ID        0x0107U
#define SM25_CMD_SET_TIMEOUT    0x010EU
#define SM25_CMD_GET_TIMEOUT    0x010FU
#define SM25_CMD_STANDBY        0x0117U
#define SM25_CMD_COUNT          0x0128U
#define SM25_CMD_CANCEL         0x0130U
#define SM25_CMD_TEST           0x0150U

/* A packet, low byte first: the header, the command, the length of what follows,
   that, and the sum of all bytes before it. An answer starts with its result. */
#define SM25_AT_COMMAND         2U
#define SM25_AT_LENGTH          4U
#define SM25_AT_VALUE           6U
#define SM25_AT_RESULT          6U
#define SM25_AT_DATA            8U
#define SM25_AT_SUM             22U

/* An answer to a touch command from here up is not its end yet, but what the
   person does next. All but this one ask for a finger. */
#define SM25_DATA_PROMPT        0xFFF0U
#define SM25_DATA_LIFT          0xFFF4U

/* Two of the module's error codes that need more than a name. */
#define SM25_CODE_IMAGE         0x21U
#define SM25_CODE_CANCELLED     0x41U

/* 24 bytes need 2 ms at 115200 baud and 25 at 9600. Longer means that the UART's
   interrupt does not come. */
#define SM25_SEND_MS            100U

/* The module's own time for a command. A search through 500 fingers takes up to
   1.5 s, and the SM25 holds 3000. */
#define SM25_ANSWER_MS          5000U

/* Is it there: how long for one try, and for all of them. After its reset the module
   needs up to 400 ms. */
#define SM25_TRY_MS             200U
#define SM25_START_MS           1000U

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief What a job is doing.
 */
typedef enum
{
    SM25_STEP_IDLE    = 0, /**< Nothing: no job.                                     */
    SM25_STEP_CLAIMED = 1, /**< Nothing: a call has the module and fills its job in. */
    SM25_STEP_RUN     = 2, /**< The command is out, and its answers come in.         */
    SM25_STEP_STOP    = 3, /**< The cancel is out, and both have to answer.          */

} sm25_step_t;

/*
 * ****************************************************************************************************
 * Private function prototypes
 * ****************************************************************************************************
*/

static sm25_err_t sm25_connect(sm25_t *handle);
static sm25_err_t sm25_run(sm25_t *handle, uint16_t command, uint16_t value, uint16_t *answer,
                           uint32_t timeout_ms);
static sm25_err_t sm25_ask(sm25_t *handle, uint16_t command, uint16_t value, uint16_t *answer,
                           uint32_t timeout_ms);
static sm25_err_t sm25_start(sm25_t *handle, uint16_t command, uint16_t value, uint16_t *answer,
                             uint32_t timeout_ms, bool waited);
static bool       sm25_claim(sm25_t *handle, bool waited);
static sm25_err_t sm25_send(sm25_t *handle, uint16_t command, uint16_t value);
static sm25_err_t sm25_advance(sm25_t *handle, bool waited);
static sm25_err_t sm25_move(sm25_t *handle);
static sm25_err_t sm25_take(sm25_t *handle, uint8_t *packet);
static sm25_err_t sm25_judge(sm25_t *handle, const uint8_t *packet);
static void       sm25_prompt(sm25_t *handle, uint16_t data);
static sm25_err_t sm25_stop(sm25_t *handle, sm25_err_t reason);
static void       sm25_end(sm25_t *handle, sm25_err_t result);
static sm25_err_t sm25_error(uint16_t code);
static bool       sm25_needs_touch(uint16_t command);
static uint16_t   sm25_sum(const uint8_t *packet);
static void       sm25_put(uint8_t *bytes, uint16_t value);
static uint16_t   sm25_get(const uint8_t *bytes);

/*
 * ****************************************************************************************************
 * Public function implementations
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set up the module on a UART, and wait until it is there. Not from an interrupt.
 *
 * @param[out] handle  Handle to set up.
 * @param[in]  huart   A UART for this alone, set up by CubeMX: 115200 baud as the module ships, 8
 *                     bits, no parity, with its global interrupt on.
 * @return SM25_ERR_NONE, SM25_ERR_INVALID for a UART that does not fit, SM25_ERR_TIMEOUT when no
 *         module answers for a second, or what else went wrong. After an error it may be called again.
 */
sm25_err_t sm25_init(sm25_t *handle, UART_HandleTypeDef *huart)
{
    sm25_err_t err = SM25_ERR_INVALID;

    assert_param(handle != NULL);
    assert_param(huart != NULL);

    /* No UART marks the handle as not set up, and every call refuses it. */
    handle->priv.huart  = NULL;
    handle->priv.step   = (uint8_t)SM25_STEP_IDLE;
    handle->priv.result = SM25_ERR_INVALID;

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        /* No baud rate: CubeMX's init comes later. */
        if ((huart->Init.BaudRate == 0U) || (huart->Init.WordLength != UART_WORDLENGTH_8B) ||
            (huart->Init.Parity != UART_PARITY_NONE))
        {
            break;
        }

#ifdef UART_FIFOMODE_ENABLE
        /* With the FIFO on, the HAL looks at the bytes only when enough of them are
           there, and the end of an answer would stay in it. */
        (void)HAL_UARTEx_DisableFifoMode(huart);
#endif

        handle->priv.huart = huart;
        err                = sm25_connect(handle);

        /* The mutex last, so after an error there is none that a second try would leak. */
        if ((err == SM25_ERR_NONE) && (osal_mutex_create(&handle->priv.mutex) != OSAL_ERR_NONE))
        {
            err = SM25_ERR_MUTEX;
        }

        if (err != SM25_ERR_NONE)
        {
            handle->priv.huart = NULL;
        }
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Get ready again after the module had its reset or its power back. Not from an interrupt.
 *
 * @param[in,out] handle  Handle from sm25_init().
 * @return SM25_ERR_NONE, SM25_ERR_TIMEOUT when it does not answer for a second, or what else went
 *         wrong.
 */
sm25_err_t sm25_wake(sm25_t *handle)
{
    sm25_err_t err = SM25_ERR_INVALID;

    assert_param(handle != NULL);

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if (handle->priv.huart == NULL)
        {
            break;
        }

        if (osal_mutex_lock(&handle->priv.mutex, HAL_MAX_DELAY) != OSAL_ERR_NONE)
        {
            err = SM25_ERR_MUTEX;
            break;
        }

        err = sm25_connect(handle);
        osal_mutex_unlock(&handle->priv.mutex);
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Put the module to sleep. Only its reset or its power wakes it, and then sm25_wake().
 *
 * @param[in,out] handle  Handle from sm25_init().
 * @return SM25_ERR_NONE, or the SM25_ERR_ value that says what went wrong.
 */
sm25_err_t sm25_standby(sm25_t *handle)
{
    assert_param(handle != NULL);

    return sm25_run(handle, SM25_CMD_STANDBY, 0U, NULL, SM25_ANSWER_MS);
}

/*****************************************************************************************************/
/**
 * @brief Wait for a finger, and find out whose it is. Not from an interrupt.
 *
 * @param[in,out] handle      Handle from sm25_init().
 * @param[out]    id          The id it was enrolled under. Untouched after an error.
 * @param[in]     timeout_ms  How long to wait for a finger. HAL_MAX_DELAY waits for ever.
 * @return SM25_ERR_NONE, SM25_ERR_NO_MATCH for a stranger, SM25_ERR_NO_FINGER when nobody came, or
 *         what else went wrong.
 */
sm25_err_t sm25_identify(sm25_t *handle, uint16_t *id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);
    assert_param(id != NULL);

    return sm25_run(handle, SM25_CMD_IDENTIFY, 0U, id, timeout_ms);
}

/*****************************************************************************************************/
/**
 * @brief Wait for a finger, and find out if it is the one of an id. Not from an interrupt.
 *
 * @param[in,out] handle      Handle from sm25_init().
 * @param[in]     id          The id.
 * @param[in]     timeout_ms  How long to wait for a finger. HAL_MAX_DELAY waits for ever.
 * @return SM25_ERR_NONE when it is, SM25_ERR_NO_MATCH for another, SM25_ERR_EMPTY for an id with no
 *         finger, SM25_ERR_NO_FINGER when nobody came, or what else went wrong.
 */
sm25_err_t sm25_verify(sm25_t *handle, uint16_t id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);

    return sm25_run(handle, SM25_CMD_VERIFY, id, NULL, timeout_ms);
}

/*****************************************************************************************************/
/**
 * @brief Take a new finger under an id, with three touches. Not from an interrupt.
 *
 * @param[in,out] handle      Handle from sm25_init().
 * @param[in]     id          An id with no finger, from 1 up. sm25_get_free_id() gives one.
 * @param[in]     timeout_ms  How long to wait for each touch. HAL_MAX_DELAY waits for ever.
 * @return SM25_ERR_NONE once the module has it, or the SM25_ERR_ value that says what went wrong.
 */
sm25_err_t sm25_enroll(sm25_t *handle, uint16_t id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);

    return sm25_run(handle, SM25_CMD_ENROLL, id, NULL, timeout_ms);
}

/*****************************************************************************************************/
/**
 * @brief sm25_identify() as a job. Returns at once, and sm25_process() moves it on.
 *
 * id must stay where it is until sm25_process() returns something other than SM25_ERR_BUSY.
 *
 * @param[in,out] handle      Handle from sm25_init().
 * @param[out]    id          The id it was enrolled under. Untouched after an error.
 * @param[in]     timeout_ms  How long to wait for a finger. HAL_MAX_DELAY waits for ever.
 * @return SM25_ERR_NONE once started, SM25_ERR_BUSY when another job runs, or what went wrong.
 */
sm25_err_t sm25_identify_nb(sm25_t *handle, uint16_t *id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);
    assert_param(id != NULL);

    return sm25_start(handle, SM25_CMD_IDENTIFY, 0U, id, timeout_ms, false);
}

/*****************************************************************************************************/
/**
 * @brief sm25_verify() as a job. Returns at once, and sm25_process() moves it on.
 *
 * @param[in,out] handle      Handle from sm25_init().
 * @param[in]     id          The id.
 * @param[in]     timeout_ms  How long to wait for a finger. HAL_MAX_DELAY waits for ever.
 * @return SM25_ERR_NONE once started, SM25_ERR_BUSY when another job runs, or what went wrong.
 */
sm25_err_t sm25_verify_nb(sm25_t *handle, uint16_t id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);

    return sm25_start(handle, SM25_CMD_VERIFY, id, NULL, timeout_ms, false);
}

/*****************************************************************************************************/
/**
 * @brief sm25_enroll() as a job. Returns at once, and sm25_process() moves it on.
 *
 * @param[in,out] handle      Handle from sm25_init().
 * @param[in]     id          An id with no finger, from 1 up. sm25_get_free_id() gives one.
 * @param[in]     timeout_ms  How long to wait for each touch. HAL_MAX_DELAY waits for ever.
 * @return SM25_ERR_NONE once started, SM25_ERR_BUSY when another job runs, or what went wrong.
 */
sm25_err_t sm25_enroll_nb(sm25_t *handle, uint16_t id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);

    return sm25_start(handle, SM25_CMD_ENROLL, id, NULL, timeout_ms, false);
}

/*****************************************************************************************************/
/**
 * @brief Move the job on, and say how it goes. Call it from the thread that started the job.
 *
 * @param[in,out] handle  Handle from sm25_init().
 * @return SM25_ERR_BUSY while the job runs, then how it ended: SM25_ERR_NONE when it worked. Asked
 *         again, it says the same until the next job.
 */
sm25_err_t sm25_process(sm25_t *handle)
{
    assert_param(handle != NULL);

    return sm25_advance(handle, false);
}

/*****************************************************************************************************/
/**
 * @brief End the wait for a finger, from any thread or interrupt.
 *
 * Returns at once. The job itself ends a little later, with SM25_ERR_CANCELLED, or with what it
 * found when the module was faster. Without a wait for a finger it does nothing.
 *
 * @param[in,out] handle  Handle from sm25_init().
 */
void sm25_cancel(sm25_t *handle)
{
    assert_param(handle != NULL);

    /* The next job clears it, so with none it is forgotten. */
    handle->priv.cancel = true;
}

/*****************************************************************************************************/
/**
 * @brief Forget the finger of an id. Not from an interrupt.
 *
 * @param[in,out] handle  Handle from sm25_init().
 * @param[in]     id      The id.
 * @return SM25_ERR_NONE, SM25_ERR_EMPTY when it had none, or what else went wrong.
 */
sm25_err_t sm25_delete(sm25_t *handle, uint16_t id)
{
    assert_param(handle != NULL);

    return sm25_run(handle, SM25_CMD_DELETE, id, NULL, SM25_ANSWER_MS);
}

/*****************************************************************************************************/
/**
 * @brief Forget every finger. Not from an interrupt.
 *
 * @param[in,out] handle  Handle from sm25_init().
 * @return SM25_ERR_NONE, SM25_ERR_EMPTY when there was none, or what else went wrong.
 */
sm25_err_t sm25_delete_all(sm25_t *handle)
{
    assert_param(handle != NULL);

    return sm25_run(handle, SM25_CMD_DELETE_ALL, 0U, NULL, SM25_ANSWER_MS);
}

/*****************************************************************************************************/
/**
 * @brief How many fingers the module knows. Not from an interrupt.
 *
 * @param[in,out] handle  Handle from sm25_init().
 * @param[out]    count   The number. Untouched after an error.
 * @return SM25_ERR_NONE, or the SM25_ERR_ value that says what went wrong.
 */
sm25_err_t sm25_get_count(sm25_t *handle, uint16_t *count)
{
    assert_param(handle != NULL);
    assert_param(count != NULL);

    return sm25_run(handle, SM25_CMD_COUNT, 0U, count, SM25_ANSWER_MS);
}

/*****************************************************************************************************/
/**
 * @brief The first id with no finger, for sm25_enroll(). Not from an interrupt.
 *
 * @param[in,out] handle  Handle from sm25_init().
 * @param[out]    id      The id. Untouched after an error.
 * @return SM25_ERR_NONE, SM25_ERR_FULL when none is free, or what else went wrong.
 */
sm25_err_t sm25_get_free_id(sm25_t *handle, uint16_t *id)
{
    assert_param(handle != NULL);
    assert_param(id != NULL);

    return sm25_run(handle, SM25_CMD_FREE_ID, 0U, id, SM25_ANSWER_MS);
}

/*****************************************************************************************************/
/**
 * @brief Tell the person what to do. Does nothing until you write your own.
 *
 * Comes from inside sm25_enroll(), or from sm25_process() after sm25_enroll_nb(). Of this library
 * it may call sm25_cancel() alone.
 *
 * @param[in] handle  The module.
 * @param[in] prompt  What to do.
 */
__weak void sm25_prompt_cb(sm25_t *handle, sm25_prompt_t prompt)
{
    (void)handle;
    (void)prompt;
}

/*
 * ****************************************************************************************************
 * Private function implementations
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Wait until the module is there, and leave the time for a touch to this library.
 *
 * @param[in,out] handle  Handle with its UART, which nobody else uses now.
 * @return SM25_ERR_NONE, or what went wrong in the last try.
 */
static sm25_err_t sm25_connect(sm25_t *handle)
{
    sm25_err_t err;
    uint16_t   seconds = 0U;
    uint32_t   start   = HAL_GetTick();

    do
    {
        /* When only the STM32 had a reset, the module may still wait for a finger,
           and it takes no other command meanwhile. */
        (void)sm25_ask(handle, SM25_CMD_CANCEL, 0U, NULL, SM25_TRY_MS);
        err = sm25_ask(handle, SM25_CMD_TEST, 0U, NULL, SM25_TRY_MS);
    }
    while ((err != SM25_ERR_NONE) && (err != SM25_ERR_BUSY) &&
           ((HAL_GetTick() - start) < SM25_START_MS));

    /* 0 seconds is for ever. The module's own time ends at 60, and counts in seconds.
       Written only when it differs, as it may be in the module's flash. */
    if (err == SM25_ERR_NONE)
    {
        err = sm25_ask(handle, SM25_CMD_GET_TIMEOUT, 0U, &seconds, SM25_ANSWER_MS);
    }

    if (seconds != 0U)
    {
        err = sm25_ask(handle, SM25_CMD_SET_TIMEOUT, 0U, NULL, SM25_ANSWER_MS);
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Do a command and wait for it, one thread after the other.
 *
 * @param[in,out] handle      Handle from sm25_init().
 * @param[in]     command     The command.
 * @param[in]     value       What goes with it, or 0.
 * @param[out]    answer      Where the number in the answer goes, or NULL.
 * @param[in]     timeout_ms  The time for a touch, or for the answer of a command without one.
 * @return How it ended.
 */
static sm25_err_t sm25_run(sm25_t *handle, uint16_t command, uint16_t value, uint16_t *answer,
                           uint32_t timeout_ms)
{
    sm25_err_t err = SM25_ERR_INVALID;

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if (handle->priv.huart == NULL)
        {
            break;
        }

        if (osal_mutex_lock(&handle->priv.mutex, HAL_MAX_DELAY) != OSAL_ERR_NONE)
        {
            err = SM25_ERR_MUTEX;
            break;
        }

        err = sm25_ask(handle, command, value, answer, timeout_ms);
        osal_mutex_unlock(&handle->priv.mutex);
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Do a command and wait for it. Other threads run meanwhile.
 *
 * @param[in,out] handle      Handle with its UART.
 * @param[in]     command     The command.
 * @param[in]     value       What goes with it, or 0.
 * @param[out]    answer      Where the number in the answer goes, or NULL.
 * @param[in]     timeout_ms  The time for a touch, or for the answer of a command without one.
 * @return How it ended.
 */
static sm25_err_t sm25_ask(sm25_t *handle, uint16_t command, uint16_t value, uint16_t *answer,
                           uint32_t timeout_ms)
{
    sm25_err_t err = sm25_start(handle, command, value, answer, timeout_ms, true);

    /* A command refused started nothing, so there is nothing to wait for. */
    if (err == SM25_ERR_NONE)
    {
        do
        {
            osal_pause();
            err = sm25_advance(handle, true);
        }
        while (err == SM25_ERR_BUSY);
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Start a command as a job.
 *
 * @param[in,out] handle      Handle from sm25_init().
 * @param[in]     command     The command.
 * @param[in]     value       What goes with it, or 0.
 * @param[out]    answer      Where the number in the answer goes, or NULL.
 * @param[in]     timeout_ms  The time for a touch, or for the answer of a command without one.
 * @param[in]     waited      true from a call that waits for it.
 * @return SM25_ERR_NONE once started, or what went wrong.
 */
static sm25_err_t sm25_start(sm25_t *handle, uint16_t command, uint16_t value, uint16_t *answer,
                             uint32_t timeout_ms, bool waited)
{
    sm25_err_t err = SM25_ERR_INVALID;

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if (handle->priv.huart == NULL)
        {
            break;
        }

        if (!sm25_claim(handle, waited))
        {
            err = SM25_ERR_BUSY;
            break;
        }

        /* No break from here on: the module is taken, and sm25_end() gives it back. */
        handle->priv.command  = command;
        handle->priv.answer   = answer;
        handle->priv.limit    = timeout_ms;
        handle->priv.answered = false;
        handle->priv.stopped  = false;

        err = sm25_send(handle, command, value);

        if (err == SM25_ERR_NONE)
        {
            handle->priv.step = (uint8_t)SM25_STEP_RUN;
        }
        else
        {
            sm25_end(handle, err);
        }
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Take the module for a new job, unless one has it.
 *
 * @param[in,out] handle  Handle from sm25_init().
 * @param[in]     waited  true from a call that waits for its job.
 * @return true when the module is this caller's.
 */
static bool sm25_claim(sm25_t *handle, bool waited)
{
    bool     claimed = false;
    uint32_t primask = __get_PRIMASK();

    /* Two threads may ask at once, and only one may get it. */
    __disable_irq();

    if (handle->priv.step == (uint8_t)SM25_STEP_IDLE)
    {
        handle->priv.step   = (uint8_t)SM25_STEP_CLAIMED;
        handle->priv.waited = waited;
        handle->priv.cancel = false;
        claimed             = true;
    }

    __set_PRIMASK(primask);

    return claimed;
}

/*****************************************************************************************************/
/**
 * @brief Send a command, with the receiver on before the answer can come.
 *
 * @param[in,out] handle   Handle with nothing on its way out.
 * @param[in]     command  The command.
 * @param[in]     value    What goes with it, or 0.
 * @return SM25_ERR_NONE, or SM25_ERR_UART when the UART does not take it.
 */
static sm25_err_t sm25_send(sm25_t *handle, uint16_t command, uint16_t value)
{
    UART_HandleTypeDef *huart = handle->priv.huart;
    HAL_StatusTypeDef  status = HAL_OK;
    uint16_t           len    = 0U;

    /* These four come with a value, and the others with nothing. */
    if ((command == SM25_CMD_VERIFY) || (command == SM25_CMD_ENROLL) || (command == SM25_CMD_DELETE) ||
        (command == SM25_CMD_SET_TIMEOUT))
    {
        len = sizeof(value);
    }

    (void)memset(handle->priv.tx, 0, sizeof(handle->priv.tx));
    handle->priv.tx[0] = 0x55U;
    handle->priv.tx[1] = 0xAAU;
    sm25_put(&handle->priv.tx[SM25_AT_COMMAND], command);
    sm25_put(&handle->priv.tx[SM25_AT_LENGTH], len);
    sm25_put(&handle->priv.tx[SM25_AT_VALUE], value);
    sm25_put(&handle->priv.tx[SM25_AT_SUM], sm25_sum(handle->priv.tx));

    handle->priv.start = HAL_GetTick();

    /* Off before every job, and after the HAL gave up on a byte. A cancel finds it on,
       and an answer may be on its way in. */
    if (huart->RxState != HAL_UART_STATE_BUSY_RX)
    {
        /* The module may have said something when it got its power, with nobody there to
           take it, and the HAL would give up at once. */
        __HAL_UART_CLEAR_OREFLAG(huart);
        status = HAL_UART_Receive_IT(huart, handle->priv.rx, sizeof(handle->priv.rx));
    }

    if (status == HAL_OK)
    {
        status = HAL_UART_Transmit_IT(huart, handle->priv.tx, sizeof(handle->priv.tx));
    }

    return (status == HAL_OK) ? SM25_ERR_NONE : SM25_ERR_UART;
}

/*****************************************************************************************************/
/**
 * @brief Move the job on, if it is there and one of the caller's kind.
 *
 * @param[in,out] handle  Handle from sm25_init().
 * @param[in]     waited  true from a call that waits for its own job.
 * @return SM25_ERR_BUSY while a job runs, then how it ended.
 */
static sm25_err_t sm25_advance(sm25_t *handle, bool waited)
{
    sm25_err_t err  = SM25_ERR_BUSY;
    uint8_t    step = handle->priv.step;

    if (step == (uint8_t)SM25_STEP_IDLE)
    {
        err = handle->priv.result;
    }
    else if ((step != (uint8_t)SM25_STEP_CLAIMED) && (handle->priv.waited == waited))
    {
        err = sm25_move(handle);

        if (err != SM25_ERR_BUSY)
        {
            sm25_end(handle, err);
        }
    }
    else
    {
        /* Another thread waits for this one in a call of its own, and moves it on
           itself. */
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief See what has come of the job.
 *
 * @param[in,out] handle  Handle with a job.
 * @return SM25_ERR_BUSY when the job goes on, or how it ended.
 */
static sm25_err_t sm25_move(sm25_t *handle)
{
    sm25_err_t err     = SM25_ERR_BUSY;
    uint32_t   elapsed = HAL_GetTick() - handle->priv.start;
    bool       touch   = sm25_needs_touch(handle->priv.command);
    sm25_err_t got;
    uint8_t    packet[SM25_PACKET_SIZE];

    if (handle->priv.huart->gState != HAL_UART_STATE_READY)
    {
        /* Still on its way out. Until then there is no answer, and no room for a cancel. */
        if (elapsed > SM25_SEND_MS)
        {
            err = SM25_ERR_UART;
        }
    }
    else
    {
        got = sm25_take(handle, packet);

        if (got == SM25_ERR_NONE)
        {
            err = sm25_judge(handle, packet);
        }
        else if (got != SM25_ERR_BUSY)
        {
            err = sm25_stop(handle, got);
        }
        else if (touch && handle->priv.cancel && (handle->priv.step == (uint8_t)SM25_STEP_RUN))
        {
            err = sm25_stop(handle, SM25_ERR_CANCELLED);
        }
        else if (elapsed > handle->priv.limit)
        {
            err = sm25_stop(handle, touch ? SM25_ERR_NO_FINGER : SM25_ERR_TIMEOUT);
        }
        else
        {
            /* More is to come. */
        }
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Take the next answer out of the receive buffer.
 *
 * @param[in,out] handle  Handle that receives.
 * @param[out]    packet  Where its SM25_PACKET_SIZE bytes go.
 * @return SM25_ERR_NONE with an answer, SM25_ERR_BUSY while there is none, SM25_ERR_ANSWER for one
 *         with a bit wrong, or SM25_ERR_UART when the reception broke off.
 */
static sm25_err_t sm25_take(sm25_t *handle, uint8_t *packet)
{
    sm25_err_t         err    = SM25_ERR_BUSY;
    UART_HandleTypeDef *huart = handle->priv.huart;
    uint16_t           used   = 0U;
    uint16_t           have;
    uint32_t           primask;

    if ((sizeof(handle->priv.rx) - huart->RxXferCount) >= SM25_PACKET_SIZE)
    {
        primask = __get_PRIMASK();

        /* The next answer may already be on its way in, right behind this one. */
        __disable_irq();
        have = (uint16_t)(sizeof(handle->priv.rx) - huart->RxXferCount);

        while (((used + 1U) < have) &&
               ((handle->priv.rx[used] != 0xAAU) || (handle->priv.rx[used + 1U] != 0x55U)))
        {
            used++;
        }

        if (have >= (used + SM25_PACKET_SIZE))
        {
            (void)memcpy(packet, &handle->priv.rx[used], SM25_PACKET_SIZE);
            used += SM25_PACKET_SIZE;
            err   = SM25_ERR_NONE;
        }

        /* What is left goes to the front, and the HAL goes on behind it. To stop and
           start it again could cost the byte that comes in meanwhile. */
        have -= used;
        (void)memmove(handle->priv.rx, &handle->priv.rx[used], have);
        huart->pRxBuffPtr   = &handle->priv.rx[have];
        huart->RxXferCount += used;
        __set_PRIMASK(primask);

        if ((err == SM25_ERR_NONE) && (sm25_get(&packet[SM25_AT_SUM]) != sm25_sum(packet)))
        {
            err = SM25_ERR_ANSWER;
        }
    }
    else if (huart->RxState != HAL_UART_STATE_BUSY_RX)
    {
        /* The HAL gives up when a byte came before the last one was taken. */
        err = SM25_ERR_UART;
    }
    else
    {
        /* Not a whole one yet. */
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Judge an answer.
 *
 * @param[in,out] handle  Handle with a job.
 * @param[in]     packet  The answer, with a good sum.
 * @return SM25_ERR_BUSY when the job goes on, or how it ended.
 */
static sm25_err_t sm25_judge(sm25_t *handle, const uint8_t *packet)
{
    sm25_err_t err      = SM25_ERR_BUSY;
    bool       stopping = (handle->priv.step == (uint8_t)SM25_STEP_STOP);
    uint16_t   command  = sm25_get(&packet[SM25_AT_COMMAND]);
    bool       failed   = (sm25_get(&packet[SM25_AT_RESULT]) != 0U);
    uint16_t   data     = sm25_get(&packet[SM25_AT_DATA]);

    if (stopping && (command == SM25_CMD_CANCEL))
    {
        /* The command's own last answer comes before this one. If not, it is close. */
        handle->priv.stopped = true;
        handle->priv.start   = HAL_GetTick();
        handle->priv.limit   = SM25_TRY_MS;
    }
    else if (command != handle->priv.command)
    {
        /* Late, from a command that nobody waits for any more. */
    }
    else if (sm25_needs_touch(command) &&
             (failed ? ((command == SM25_CMD_ENROLL) && (data == SM25_CODE_IMAGE))
                     : (data > SM25_DATA_PROMPT)))
    {
        /* Not the end. After a bad image an enrolment goes on by itself. */
        if (!stopping)
        {
            sm25_prompt(handle, data);
        }
    }
    else
    {
        handle->priv.answered = true;
        err                   = failed ? sm25_error(data) : SM25_ERR_NONE;

        if ((err == SM25_ERR_NONE) && (handle->priv.answer != NULL))
        {
            *handle->priv.answer = data;
        }

        if (stopping)
        {
            /* It may have come to its end just before the cancel, and that counts. */
            if (err != SM25_ERR_CANCELLED)
            {
                handle->priv.outcome = err;
            }

            err = SM25_ERR_BUSY;
        }
        else if (err == SM25_ERR_MISMATCH)
        {
            /* The manual says that the module now asks for three new touches. */
            err = sm25_stop(handle, err);
        }
        else
        {
            /* This is the end. */
        }
    }

    if (handle->priv.answered && handle->priv.stopped)
    {
        err = handle->priv.outcome;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Give the job the time for its next touch, and tell the person of it.
 *
 * @param[in,out] handle  Handle with a job that needs a touch.
 * @param[in]     data    What the module said: SM25_DATA_LIFT, SM25_CODE_IMAGE or another one.
 */
static void sm25_prompt(sm25_t *handle, uint16_t data)
{
    sm25_prompt_t prompt = SM25_PROMPT_PUT;

    handle->priv.start = HAL_GetTick();

    if (data == SM25_DATA_LIFT)
    {
        prompt = SM25_PROMPT_LIFT;
    }
    else if (data == SM25_CODE_IMAGE)
    {
        prompt = SM25_PROMPT_AGAIN;
    }
    else
    {
        /* Another touch. */
    }

    if (handle->priv.command == SM25_CMD_ENROLL)
    {
        sm25_prompt_cb(handle, prompt);
    }
    else
    {
        /* It has the finger, and the search does not wait for anybody. */
        handle->priv.limit = SM25_ANSWER_MS;
    }
}

/*****************************************************************************************************/
/**
 * @brief End a job before its last answer. The module has to be told when it waits for a finger.
 *
 * @param[in,out] handle  Handle with a job.
 * @param[in]     reason  How the job is to end.
 * @return SM25_ERR_BUSY while the module has to answer, or how the job ended.
 */
static sm25_err_t sm25_stop(sm25_t *handle, sm25_err_t reason)
{
    sm25_err_t err = reason;

    if (handle->priv.step == (uint8_t)SM25_STEP_STOP)
    {
        /* Told already. Silent, it is not there any more. */
        err = (handle->priv.answered || handle->priv.stopped || (reason == SM25_ERR_ANSWER))
                  ? handle->priv.outcome : SM25_ERR_TIMEOUT;
    }
    else if (sm25_needs_touch(handle->priv.command))
    {
        handle->priv.outcome = reason;
        handle->priv.limit   = SM25_ANSWER_MS;
        err                  = sm25_send(handle, SM25_CMD_CANCEL, 0U);

        if (err == SM25_ERR_NONE)
        {
            handle->priv.step = (uint8_t)SM25_STEP_STOP;
            err               = SM25_ERR_BUSY;
        }
    }
    else
    {
        /* Any other command ends by itself. */
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief End a job, and give the module back.
 *
 * @param[in,out] handle  Handle from sm25_init().
 * @param[in]     result  How it ended.
 */
static void sm25_end(sm25_t *handle, sm25_err_t result)
{
    /* The receiver still waits for more answers. */
    (void)HAL_UART_Abort(handle->priv.huart);

    /* The step last: with it, another thread may begin. */
    handle->priv.result = result;
    handle->priv.step   = (uint8_t)SM25_STEP_IDLE;
}

/*****************************************************************************************************/
/**
 * @brief Name one of the module's error codes.
 *
 * @param[in] code  The code.
 * @return Its SM25_ERR_ value.
 */
static sm25_err_t sm25_error(uint16_t code)
{
    sm25_err_t err;

    switch (code)
    {
        case 0x11U: /* Verify: not the finger of that id. */
        case 0x12U: /* Identify: none of them.            */
            err = SM25_ERR_NO_MATCH;
            break;

        case 0x13U: /* Nothing under that id. */
        case 0x15U: /* Nothing at all.        */
            err = SM25_ERR_EMPTY;
            break;

        case 0x14U:
            err = SM25_ERR_USED;
            break;

        case 0x16U:
            err = SM25_ERR_FULL;
            break;

        case 0x19U:
            err = SM25_ERR_DUPLICATE;
            break;

        case SM25_CODE_IMAGE:
            err = SM25_ERR_IMAGE;
            break;

        case 0x23U: /* The module's own time for a touch, if something set it again. */
            err = SM25_ERR_NO_FINGER;
            break;

        case 0x30U:
            err = SM25_ERR_MISMATCH;
            break;

        case SM25_CODE_CANCELLED:
            err = SM25_ERR_CANCELLED;
            break;

        case 0x60U:
            err = SM25_ERR_INVALID;
            break;

        default:
            err = SM25_ERR_MODULE;
            break;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Whether a command waits for a finger.
 *
 * @param[in] command  The command.
 * @return true for identify, verify and enroll.
 */
static bool sm25_needs_touch(uint16_t command)
{
    return (command == SM25_CMD_IDENTIFY) || (command == SM25_CMD_VERIFY) ||
           (command == SM25_CMD_ENROLL);
}

/*****************************************************************************************************/
/**
 * @brief The sum at the end of a packet.
 *
 * @param[in] packet  The packet.
 * @return The sum of all bytes before it.
 */
static uint16_t sm25_sum(const uint8_t *packet)
{
    uint16_t sum = 0U;
    uint8_t  i;

    for (i = 0U; i < SM25_AT_SUM; i++)
    {
        sum += packet[i];
    }

    return sum;
}

/*****************************************************************************************************/
/**
 * @brief Write a 16 bit value into a packet, low byte first.
 *
 * @param[out] bytes  Where the two bytes go.
 * @param[in]  value  The value.
 */
static void sm25_put(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8U);
}

/*****************************************************************************************************/
/**
 * @brief Read a 16 bit value from a packet, low byte first.
 *
 * @param[in] bytes  The two bytes.
 * @return The value.
 */
static uint16_t sm25_get(const uint8_t *bytes)
{
    return (uint16_t)(bytes[0] | (bytes[1] << 8U));
}
