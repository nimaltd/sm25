/**
 * @file        test_sm25.c
 * @brief       Host unit tests for sm25, over a UART, a module and a person the tests make up.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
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

#include <setjmp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sm25.h"
#include "unity.h"

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

#define PACKET              24U
#define IDS                 3000U
#define MS                  1000ULL     /* The clock counts microseconds. */
#define NOBODY              0U          /* No finger on the glass.        */
#define FOREVER             UINT64_MAX

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/* What the module is at. */
typedef enum
{
    OFF,            /* No power, or in its start. */
    READY,
    WAIT_FINGER,
    WAIT_LIFT,
    ASLEEP,

} mode_t_;

/* What may go wrong with answer number `fault_at`, counted from the last clear. */
typedef enum
{
    FINE,
    BAD_BIT,        /* A bit of byte `where` is wrong.                              */
    LOST_BYTE,      /* Byte `where` never comes.                                    */
    LOST_ANSWER,    /* None of it comes.                                            */
    OVERRUN,        /* An interrupt kept the UART's from byte `where`.              */
    STRAY,          /* `where` bytes come right before it that are not part of it. */

} fault_t;

/*
 * ****************************************************************************************************
 * Global variables
 * ****************************************************************************************************
*/

static sm25_t             fp;
static UART_HandleTypeDef uart;

/* The clock, in microseconds, and the tick it began with. */
static uint64_t now;
static uint32_t tick_base;
static uint32_t primask;
static uint32_t masked_us;          /* What the code between masking and unmasking takes. */
static bool     irq_off;            /* CubeMX has the UART's interrupt off.               */
static void     (*at_tick)(void);   /* What happens at the next look at the tick.         */

/* The sender. */
static const uint8_t *tx_data;
static uint16_t      tx_done;
static uint64_t      tx_start;
static HAL_StatusTypeDef tx_answer;
static HAL_StatusTypeDef rx_answer;

/* The receiver. */
static uint8_t  dr;
static bool     dr_full;
static bool     overrun;
static bool     fifo;

/* The module. */
static mode_t_  mode;
static uint64_t wakes;              /* When it is there after its power came.  */
static uint8_t  heard[PACKET];
static uint8_t  heard_size;
static uint16_t cmd;                /* The touch command it is at.             */
static uint16_t cmd_id;
static uint8_t  sweep;
static uint64_t mode_since;
static uint8_t  first_finger;
static bool     mixed;              /* The touches were not of one finger.     */
static uint8_t  templates[IDS + 1U];/* Which finger is under an id, 0 for none. */
static uint16_t seconds;            /* Its own time for a touch.               */
static uint32_t seconds_written;
static bool     restarts;           /* After a failed merge it asks for three new touches. */
static bool     cancel_first;       /* It answers the cancel before the command it ends.   */
static uint32_t last_word;          /* And how much later the one it ends says so.         */
static uint32_t think;              /* How long a command takes it, in microseconds.       */
static uint16_t refusal;            /* The code it answers everything with, 0 for none.    */

/* Its answers on their way. */
static uint8_t  queue[16][PACKET];
static uint64_t due[16];
static uint32_t queued;
static uint32_t stale;              /* So many of them are from another time. */
static uint32_t sent_out;           /* Answers begun since the last clear.     */
static uint8_t  out_at;             /* The next byte of the first of them.     */
static uint64_t out_next;           /* When it is over.                        */
static uint32_t strays;
static fault_t  fault;
static uint32_t fault_at;
static uint32_t where;

/* What it heard. */
static uint16_t commands[64];
static uint32_t command_count;
static uint8_t  last_packet[PACKET];
static uint32_t bad_packets;
static uint32_t too_early;          /* Commands while it was still at the last one. */

/* The person. */
static uint8_t  glass;              /* The finger on it, or NOBODY.            */
static bool     dirty;              /* It gives a bad image.                   */
static uint32_t dirty_touches;      /* So many of the next touches are dirty.  */
static uint8_t  hand[8];            /* The finger of each touch to come.       */
static uint32_t touch;
static uint32_t reaction;           /* Microseconds from a prompt to the hand. */
static uint64_t put_at;             /* When the finger goes on or off.         */
static uint64_t lift_at;
static bool     obeys;
static sm25_prompt_t prompts[32];
static uint32_t prompt_count;
static uint32_t cancel_at_prompt;   /* Cancel from inside this one, from 1 up. */

/* The RTOS. */
static bool       has_rtos;
static uint32_t   mutexes;
static bool       mutex_held;
static osal_err_t create_answer;
static osal_err_t lock_answer;
static uint32_t   pauses;
static void       (*other_thread)(void);

static jmp_buf assert_jump;
static bool    assert_expected;
static uint32_t seed;

/*
 * ****************************************************************************************************
 * Private function prototypes
 * ****************************************************************************************************
*/

static void turn(void);

/*
 * ****************************************************************************************************
 * The CPU and the RTOS
 * ****************************************************************************************************
*/

void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file;
    (void)line;

    if (!assert_expected)
    {
        TEST_FAIL_MESSAGE("assert_param failed");
    }

    longjmp(assert_jump, 1);
}

static void spend(uint64_t us)
{
    uint64_t until = now + us;

    while (now < until)
    {
        /* With nothing on the line, larger steps do. */
        now += ((queued == 0U) && (tx_data == NULL) && ((until - now) > 20U)) ? 20U : 1U;
        turn();
    }
}

uint32_t HAL_GetTick(void)
{
    void (*meanwhile)(void) = at_tick;

    if (meanwhile != NULL)
    {
        at_tick = NULL;
        meanwhile();
    }

    spend(1U);

    return tick_base + (uint32_t)(now / MS);
}

uint32_t __get_PRIMASK(void)
{
    return primask;
}

void __set_PRIMASK(uint32_t priMask)
{
    TEST_ASSERT_EQUAL_UINT32(1U, primask);
    spend(masked_us);
    primask = priMask;
    spend(1U);
}

void __disable_irq(void)
{
    primask = 1U;
    spend(masked_us);
}

void osal_pause(void)
{
    TEST_ASSERT_EQUAL_UINT32(0U, primask);
    pauses++;

    /* To the next tick, or one turn of a loop. */
    spend(has_rtos ? (MS - (now % MS)) : 20U);

    if (other_thread != NULL)
    {
        other_thread();
    }
}

osal_err_t osal_mutex_create(osal_mutex_t *mutex)
{
    TEST_ASSERT_EQUAL_PTR(&fp.priv.mutex, mutex);
    mutexes += (create_answer == OSAL_ERR_NONE) ? 1U : 0U;

    return create_answer;
}

osal_err_t osal_mutex_lock(osal_mutex_t *mutex, uint32_t timeout_ms)
{
    TEST_ASSERT_EQUAL_PTR(&fp.priv.mutex, mutex);
    TEST_ASSERT_EQUAL_HEX32(HAL_MAX_DELAY, timeout_ms);
    TEST_ASSERT_EQUAL_UINT32(1U, mutexes);
    TEST_ASSERT_FALSE(mutex_held);
    mutex_held = (lock_answer == OSAL_ERR_NONE);

    return lock_answer;
}

void osal_mutex_unlock(osal_mutex_t *mutex)
{
    TEST_ASSERT_EQUAL_PTR(&fp.priv.mutex, mutex);
    TEST_ASSERT_TRUE(mutex_held);
    mutex_held = false;
}

/*
 * ****************************************************************************************************
 * The module
 * ****************************************************************************************************
*/

static uint32_t char_us(void)
{
    return ((10U * 1000000U) + uart.Init.BaudRate - 1U) / uart.Init.BaudRate;
}

static uint16_t word_at(const uint8_t *data)
{
    return (uint16_t)(data[0] | (data[1] << 8U));
}

static uint16_t sum_of(const uint8_t *data)
{
    uint32_t sum = 0U;

    for (uint32_t i = 0U; i < (PACKET - 2U); i++)
    {
        sum += data[i];
    }

    return (uint16_t)sum;
}

static void say(uint16_t command, bool failed, uint16_t data, uint32_t after)
{
    uint8_t *packet = queue[queued];

    TEST_ASSERT_TRUE(queued < 16U);
    memset(packet, 0, PACKET);
    packet[0]  = 0xAAU;
    packet[1]  = 0x55U;
    packet[2]  = (uint8_t)command;
    packet[3]  = (uint8_t)(command >> 8U);
    packet[4]  = 4U;
    packet[6]  = failed ? 1U : 0U;
    packet[8]  = (uint8_t)data;
    packet[9]  = (uint8_t)(data >> 8U);
    packet[22] = (uint8_t)sum_of(packet);
    packet[23] = (uint8_t)(sum_of(packet) >> 8U);
    due[queued] = now + after;
    queued++;
}

static void enter(mode_t_ next)
{
    mode       = next;
    mode_since = now;
}

static uint16_t find(uint8_t finger)
{
    uint16_t id = 0U;

    for (uint16_t i = IDS; i > 0U; i--)
    {
        id = (templates[i] == finger) ? i : id;
    }

    return id;
}

static uint16_t count(void)
{
    uint16_t total = 0U;

    for (uint16_t i = 1U; i <= IDS; i++)
    {
        total += (templates[i] != NOBODY) ? 1U : 0U;
    }

    return total;
}

/* The module has a whole packet. */
static void module_hears(void)
{
    uint16_t command = word_at(&heard[2]);
    uint16_t value   = word_at(&heard[6]);
    uint16_t len     = word_at(&heard[4]);
    bool     valued  = (command == 0x0101U) || (command == 0x0103U) || (command == 0x0105U) ||
                       (command == 0x010EU);
    uint16_t error   = refusal;

    memcpy(last_packet, heard, PACKET);
    commands[command_count % 64U] = command;
    command_count++;

    if ((word_at(heard) != 0xAA55U) || (sum_of(heard) != word_at(&heard[22])) ||
        (len != (valued ? 2U : 0U)))
    {
        bad_packets++;
    }

    if ((command != 0x0130U) && ((mode == WAIT_FINGER) || (mode == WAIT_LIFT) || (queued > stale)))
    {
        too_early++;
    }
    else if (command == 0x0130U)
    {
        bool running = (mode == WAIT_FINGER) || (mode == WAIT_LIFT);

        /* It is still at its search, and says what it found no more. */
        if ((queued > 0U) && (now < due[queued - 1U]) && (cmd != 0x0103U))
        {
            queued--;
            running = true;
        }

        if (cancel_first)
        {
            say(command, false, 0U, think);
        }
        if (running)
        {
            say(cmd, true, 0x41U, think + last_word);
            enter(READY);
        }
        if (!cancel_first)
        {
            say(command, false, 0U, think);
        }
    }
    else if ((error != 0U) && (command != 0x0150U))
    {
        say(command, true, error, think);
    }
    else
    {
        bool bad_id = (value == 0U) || (value > IDS);

        switch (command)
        {
            case 0x0101U:
            case 0x0103U:
                error = bad_id ? 0x60U : 0U;
                if (!bad_id && (command == 0x0101U) && (templates[value] == NOBODY))
                {
                    error = 0x13U;
                }
                if (!bad_id && (command == 0x0103U) && (templates[value] != NOBODY))
                {
                    error = 0x14U;
                }
                /* fall through */

            case 0x0102U:
                error = ((command == 0x0102U) && (count() == 0U)) ? 0x15U : error;
                if (error != 0U)
                {
                    say(command, true, error, think);
                }
                else
                {
                    cmd    = command;
                    cmd_id = value;
                    sweep  = 1U;
                    mixed  = false;
                    enter(WAIT_FINGER);
                    if (command == 0x0103U)
                    {
                        say(command, false, 0xFFF1U, think);
                    }
                }
                break;

            case 0x0105U:
                error = bad_id ? 0x60U : ((templates[value] == NOBODY) ? 0x13U : 0U);
                if (error == 0U)
                {
                    templates[value] = NOBODY;
                }
                say(command, error != 0U, (error != 0U) ? error : value, think);
                break;

            case 0x0106U:
                error = (count() == 0U) ? 0x15U : 0U;
                say(command, error != 0U, (error != 0U) ? error : count(), think);
                memset(templates, 0, sizeof(templates));
                break;

            case 0x0107U:
                error = (count() == IDS) ? 0x16U : 0U;
                value = 1U;
                while ((error == 0U) && (templates[value] != NOBODY))
                {
                    value++;
                }
                say(command, error != 0U, (error != 0U) ? error : value, think);
                break;

            case 0x010EU:
                seconds = value;
                seconds_written++;
                say(command, false, value, think);
                break;

            case 0x010FU:
                say(command, false, seconds, think);
                break;

            case 0x0117U:
                say(command, false, 0U, think);
                enter(ASLEEP);
                break;

            case 0x0128U:
                say(command, false, count(), think);
                break;

            case 0x0150U:
                say(command, false, 0U, think);
                break;

            default:
                bad_packets++;
                break;
        }
    }
}

/* The finger has been on for long enough. */
static void capture(void)
{
    if (dirty)
    {
        say(cmd, true, 0x21U, 0U);

        /* An enrolment goes on, and takes the next touch. */
        enter((cmd == 0x0103U) ? WAIT_LIFT : READY);
        sweep = (cmd == 0x0103U) ? (uint8_t)(sweep | 0x80U) : sweep;
    }
    else if (cmd != 0x0103U)
    {
        uint16_t id = (cmd == 0x0102U) ? find(glass) : ((templates[cmd_id] == glass) ? cmd_id : 0U);

        say(cmd, false, 0xFFF4U, 0U);
        say(cmd, id == 0U, (id != 0U) ? id : ((cmd == 0x0102U) ? 0x12U : 0x11U), think);
        enter(READY);
    }
    else
    {
        say(cmd, false, 0xFFF4U, 0U);
        first_finger = (sweep == 1U) ? glass : first_finger;
        mixed        = mixed || (glass != first_finger);

        if (sweep < 3U)
        {
            enter(WAIT_LIFT);
        }
        else if (mixed)
        {
            say(cmd, true, 0x30U, think);
            sweep = 1U;
            mixed = false;
            enter(restarts ? WAIT_LIFT : READY);
            sweep = restarts ? 0U : sweep;
        }
        else
        {
            uint16_t there = find(glass);

            if (there == 0U)
            {
                templates[cmd_id] = glass;
            }

            say(cmd, there != 0U, (there != 0U) ? 0x19U : cmd_id, think);
            enter(READY);
        }
    }
}

/* What the module does by itself. */
static void module_lives(void)
{
    if ((mode == OFF) && (now >= wakes))
    {
        enter(READY);
        heard_size = 0U;
    }
    else if (mode == WAIT_FINGER)
    {
        if ((glass != NOBODY) && ((now - mode_since) >= (100U * MS)))
        {
            capture();
        }
        else if ((seconds != 0U) && (glass == NOBODY) &&
                 ((now - mode_since) >= (seconds * 1000U * MS)))
        {
            say(cmd, true, 0x23U, 0U);
            enter(READY);
        }
        else
        {
            /* It looks for a finger. */
        }
    }
    else if ((mode == WAIT_LIFT) && (glass == NOBODY))
    {
        /* After a bad image it says nothing more, and waits for the same touch. */
        if ((sweep & 0x80U) != 0U)
        {
            sweep &= 0x7FU;
        }
        else
        {
            sweep++;
            say(cmd, false, (uint16_t)(0xFFF0U + sweep), 0U);
        }

        enter(WAIT_FINGER);
    }
    else
    {
        /* It waits for a command. */
    }
}

/* A byte is in, from the module. */
static void arrive(uint8_t byte)
{
    overrun = overrun || dr_full;
    dr      = dr_full ? dr : byte;
    dr_full = true;
}

/* The UART's interrupt. */
static void isr(void)
{
    if (dr_full && (uart.RxState == HAL_UART_STATE_BUSY_RX))
    {
        *uart.pRxBuffPtr = dr;
        uart.pRxBuffPtr++;
        uart.RxXferCount--;
        dr_full = false;

        /* The HAL's own way with these two: the reception is over. */
        if ((uart.RxXferCount == 0U) || overrun)
        {
            uart.RxState = HAL_UART_STATE_READY;
        }

        overrun = false;
    }

    if ((tx_data != NULL) && (tx_done == PACKET))
    {
        tx_data     = NULL;
        uart.gState = HAL_UART_STATE_READY;
    }
}

/* The module's answers, byte by byte. */
static void module_speaks(void)
{
    if ((queued > 0U) && (now >= due[0]) && (now >= out_next))
    {
        bool    here = (fault != FINE) && (sent_out == fault_at);
        uint8_t byte = queue[0][out_at];

        if (here && (fault == STRAY) && (strays < where))
        {
            /* What looks like a header is among them. */
            static const uint8_t junk[] = { 0x55U, 0xAAU, 0x00U, 0xAAU, 0xAAU, 0x01U };

            arrive(junk[strays % sizeof(junk)]);
            strays++;
            out_next = now + char_us();
        }
        else
        {
            if (here && (fault == BAD_BIT) && (out_at == where))
            {
                byte ^= 0x10U;
            }

            if (!(here && ((fault == LOST_ANSWER) || ((fault == LOST_BYTE) && (out_at == where)))))
            {
                arrive(byte);
            }

            if (here && (fault == OVERRUN) && (out_at == where))
            {
                overrun = true;
            }

            out_next = now + char_us();
            out_at++;

            if (out_at == PACKET)
            {
                out_at = 0U;
                strays = 0U;
                sent_out++;
                queued--;
                memmove(queue[0], queue[1], queued * sizeof(queue[0]));
                memmove(&due[0], &due[1], queued * sizeof(due[0]));
            }
        }
    }
}

/* One microsecond of everything. */
static void turn(void)
{
    if (now >= put_at)
    {
        glass = hand[(touch < 7U) ? touch : 7U];
        dirty = (dirty_touches > 0U);
        dirty_touches -= dirty ? 1U : 0U;
        touch++;
        put_at = FOREVER;
    }

    if (now >= lift_at)
    {
        glass = NOBODY;
        lift_at = FOREVER;
    }

    module_lives();
    module_speaks();

    /* Without its interrupt the UART gets no second byte. */
    if ((tx_data != NULL) && (tx_done < (irq_off ? 1U : PACKET)) &&
        (now >= (tx_start + ((tx_done + 1ULL) * char_us()))))
    {
        if ((mode != OFF) && (mode != ASLEEP))
        {
            heard[heard_size] = tx_data[tx_done];
            heard_size++;
        }

        tx_done++;

        if (heard_size == PACKET)
        {
            heard_size = 0U;
            module_hears();
        }
    }

    if ((primask == 0U) && !irq_off)
    {
        isr();
    }
}

/*
 * ****************************************************************************************************
 * The HAL
 * ****************************************************************************************************
*/

HAL_StatusTypeDef HAL_UART_Transmit_IT(UART_HandleTypeDef *huart, const uint8_t *pData, uint16_t Size)
{
    TEST_ASSERT_EQUAL_PTR(&uart, huart);
    TEST_ASSERT_EQUAL_UINT16(PACKET, Size);
    TEST_ASSERT_NULL(tx_data);

    /* The answer may come at once. */
    TEST_ASSERT_EQUAL_HEX32(HAL_UART_STATE_BUSY_RX, uart.RxState);

    if (tx_answer == HAL_OK)
    {
        tx_data     = pData;
        tx_done     = 0U;
        tx_start    = now;
        uart.gState = HAL_UART_STATE_BUSY_TX;
    }

    return tx_answer;
}

HAL_StatusTypeDef HAL_UART_Receive_IT(UART_HandleTypeDef *huart, uint8_t *pData, uint16_t Size)
{
    TEST_ASSERT_EQUAL_PTR(&uart, huart);
    TEST_ASSERT_EQUAL_PTR(fp.priv.rx, pData);
    TEST_ASSERT_EQUAL_UINT16(sizeof(fp.priv.rx), Size);
    TEST_ASSERT_EQUAL_HEX32(HAL_UART_STATE_READY, uart.RxState);
    TEST_ASSERT_FALSE(fifo);

    if (rx_answer == HAL_OK)
    {
        uart.pRxBuffPtr  = pData;
        uart.RxXferCount = Size;
        uart.RxState     = HAL_UART_STATE_BUSY_RX;
    }

    return rx_answer;
}

HAL_StatusTypeDef HAL_UART_Abort(UART_HandleTypeDef *huart)
{
    TEST_ASSERT_EQUAL_PTR(&uart, huart);
    tx_data          = NULL;
    uart.gState      = HAL_UART_STATE_READY;
    uart.RxState     = HAL_UART_STATE_READY;
    uart.RxXferCount = 0U;

    return HAL_OK;
}

HAL_StatusTypeDef HAL_UARTEx_DisableFifoMode(UART_HandleTypeDef *huart)
{
    TEST_ASSERT_EQUAL_PTR(&uart, huart);
    fifo = false;

    return HAL_OK;
}

void uart_clear_overrun(UART_HandleTypeDef *huart)
{
    TEST_ASSERT_EQUAL_PTR(&uart, huart);
    overrun = false;
}

/*
 * ****************************************************************************************************
 * Helpers
 * ****************************************************************************************************
*/

void sm25_prompt_cb(sm25_t *handle, sm25_prompt_t prompt)
{
    TEST_ASSERT_EQUAL_PTR(&fp, handle);
    TEST_ASSERT_EQUAL_UINT32(0U, primask);
    TEST_ASSERT_TRUE(prompt_count < 32U);
    prompts[prompt_count] = prompt;
    prompt_count++;

    if (prompt_count == cancel_at_prompt)
    {
        sm25_cancel(handle);
    }

    if (obeys)
    {
        lift_at = (prompt != SM25_PROMPT_PUT) ? (now + reaction) : lift_at;
        put_at  = (prompt == SM25_PROMPT_PUT) ? (now + reaction) : put_at;
        put_at  = (prompt == SM25_PROMPT_AGAIN) ? (now + (2ULL * reaction)) : put_at;
    }
}

static uint32_t any(uint32_t below)
{
    seed = (seed * 1103515245U) + 12345U;

    return (seed >> 8U) % below;
}

static void is(sm25_err_t expected, sm25_err_t err)
{
    TEST_ASSERT_EQUAL_UINT32(expected, err);
}

static void good(sm25_err_t err)
{
    is(SM25_ERR_NONE, err);
}

static void clear(void)
{
    command_count    = 0U;
    prompt_count     = 0U;
    cancel_at_prompt = 0U;
    sent_out         = 0U;
    fault            = FINE;
    touch            = 0U;
    pauses           = 0U;
}

static void begin(void)
{
    good(sm25_init(&fp, &uart));
    clear();
}

/* A finger that comes after a while, and stays for as long. */
static void comes(uint8_t finger, uint32_t after_ms, uint32_t stay_ms)
{
    memset(hand, finger, sizeof(hand));
    touch = 0U;
    put_at  = now + (after_ms * MS);
    lift_at = put_at + (stay_ms * MS);
}

/* The loop of a program with a job, that comes by every so many microseconds. */
static sm25_err_t follow(uint32_t every)
{
    sm25_err_t err;

    do
    {
        spend(every);
        err = sm25_process(&fp);
        TEST_ASSERT_TRUE(now < (4000ULL * 1000U * MS));
    }
    while (err == SM25_ERR_BUSY);

    is(err, sm25_process(&fp));

    return err;
}

static uint32_t ms_since(uint64_t start)
{
    return (uint32_t)((now - start) / MS);
}

static void expect_prompts(const char *letters)
{
    char     got[33] = { 0 };
    uint32_t i;

    for (i = 0U; i < prompt_count; i++)
    {
        got[i] = "PLA"[prompts[i]];
    }

    TEST_ASSERT_EQUAL_STRING(letters, got);
}

/* Whatever happened, the next ones work, and the module had no reason to complain. */
static void works(void)
{
    uint16_t id    = 0U;
    uint16_t total = 0U;

    clear();
    refusal = 0U;
    good(sm25_get_count(&fp, &total));
    TEST_ASSERT_EQUAL_UINT16(count(), total);

    memset(templates, 0, sizeof(templates));
    templates[77] = 9U;
    comes(9U, 30U, 500U);
    good(sm25_identify(&fp, &id, 2000U));
    TEST_ASSERT_EQUAL_UINT16(77U, id);
    TEST_ASSERT_EQUAL_UINT32(0U, bad_packets);
    TEST_ASSERT_EQUAL_UINT32(0U, too_early);
    TEST_ASSERT_FALSE(mutex_held);
}

void setUp(void)
{
    memset(&fp, 0xA5, sizeof(fp));
    memset(&uart, 0, sizeof(uart));
    uart.Init.BaudRate   = 115200U;
    uart.Init.WordLength = UART_WORDLENGTH_8B;
    uart.Init.Parity     = UART_PARITY_NONE;
    uart.gState          = HAL_UART_STATE_READY;
    uart.RxState         = HAL_UART_STATE_READY;
#ifdef STUB_NO_FIFO
    fifo                 = false;
#else
    fifo                 = true;
#endif

    now             = 0U;
    tick_base       = 1234U;
    primask         = 0U;
    masked_us       = 3U;
    irq_off         = false;
    tx_data         = NULL;
    tx_answer       = HAL_OK;
    rx_answer       = HAL_OK;
    at_tick         = NULL;
    dr_full         = false;
    overrun         = false;

    mode            = READY;
    wakes           = 0U;
    heard_size      = 0U;
    memset(templates, 0, sizeof(templates));
    seconds         = 5U;
    seconds_written = 0U;
    restarts        = false;
    cancel_first    = false;
    last_word       = 0U;
    think           = 3000U;
    refusal         = 0U;
    queued          = 0U;
    stale           = 0U;
    out_at          = 0U;
    out_next        = 0U;
    strays          = 0U;
    bad_packets     = 0U;
    too_early       = 0U;

    glass           = NOBODY;
    dirty           = false;
    dirty_touches   = 0U;
    memset(hand, 5, sizeof(hand));
    reaction        = 400U * MS;
    put_at            = FOREVER;
    lift_at           = FOREVER;
    obeys           = true;

    has_rtos        = true;
    mutexes         = 0U;
    mutex_held      = false;
    create_answer   = OSAL_ERR_NONE;
    lock_answer     = OSAL_ERR_NONE;
    other_thread    = NULL;
    assert_expected = false;
    seed            = 1U;
    clear();
}

void tearDown(void)
{
    TEST_ASSERT_FALSE(mutex_held);
    TEST_ASSERT_EQUAL_UINT32(0U, primask);
}

/*
 * ****************************************************************************************************
 * The start
 * ****************************************************************************************************
*/

static void test_init_finds_the_module_and_takes_over_its_time(void)
{
    static const uint16_t expected[] = { 0x0130U, 0x0150U, 0x010FU, 0x010EU };

    good(sm25_init(&fp, &uart));
    TEST_ASSERT_EQUAL_UINT32(4U, command_count);
    TEST_ASSERT_EQUAL_HEX16_ARRAY(expected, commands, 4U);
    TEST_ASSERT_EQUAL_UINT16(0U, seconds);
    TEST_ASSERT_EQUAL_UINT32(1U, mutexes);
    TEST_ASSERT_TRUE(ms_since(0U) < 50U);
    works();
}

static void test_init_writes_nothing_that_is_right_already(void)
{
    seconds = 0U;
    good(sm25_init(&fp, &uart));
    TEST_ASSERT_EQUAL_UINT32(3U, command_count);
    TEST_ASSERT_EQUAL_UINT32(0U, seconds_written);
    works();
}

static void test_a_packet_is_as_the_manual_has_it(void)
{
    static const uint8_t verify_1[PACKET] = { 0x55U, 0xAAU, 0x01U, 0x01U, 0x02U, 0x00U, 0x01U, 0x00U,
                                              0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                              0x04U, 0x01U };
    static const uint8_t identify[PACKET] = { 0x55U, 0xAAU, 0x02U, 0x01U, 0U, 0U, 0U, 0U,
                                              0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U,
                                              0x02U, 0x01U };
    uint16_t             id               = 0U;

    begin();
    is(SM25_ERR_EMPTY, sm25_verify(&fp, 1U, 100U));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(verify_1, last_packet, PACKET);
    is(SM25_ERR_EMPTY, sm25_identify(&fp, &id, 100U));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(identify, last_packet, PACKET);
}

static void test_init_waits_for_a_module_that_starts(void)
{
    uint32_t after;

    for (after = 0U; after <= 700U; after += 20U)
    {
        setUp();
        mode  = OFF;
        wakes = after * MS;
        good(sm25_init(&fp, &uart));
        TEST_ASSERT_TRUE(ms_since(0U) <= (after + 450U));
        works();
    }
}

static void test_init_gives_up_and_can_be_called_again(void)
{
    mode  = OFF;
    wakes = FOREVER;
    is(SM25_ERR_TIMEOUT, sm25_init(&fp, &uart));
    TEST_ASSERT_TRUE((ms_since(0U) >= 1000U) && (ms_since(0U) < 1450U));
    TEST_ASSERT_EQUAL_UINT32(0U, mutexes);
    is(SM25_ERR_INVALID, sm25_delete(&fp, 1U));
    is(SM25_ERR_INVALID, sm25_wake(&fp));
    is(SM25_ERR_INVALID, sm25_enroll_nb(&fp, 1U, 100U));

    wakes = 0U;
    good(sm25_init(&fp, &uart));
    TEST_ASSERT_EQUAL_UINT32(1U, mutexes);
    works();
}

/* The STM32 had a reset, and the module still waits for a finger. */
static void test_init_ends_what_the_module_was_at(void)
{
    static const uint16_t left[] = { 0x0101U, 0x0102U, 0x0103U };

    for (uint32_t i = 0U; i < 3U; i++)
    {
        for (uint32_t order = 0U; order < 2U; order++)
        {
            setUp();
            cancel_first = (order == 1U);
            cmd          = left[i];
            cmd_id       = 3U;
            sweep        = 1U;
            enter(WAIT_FINGER);
            good(sm25_init(&fp, &uart));
            TEST_ASSERT_EQUAL_UINT32(0U, too_early);
            TEST_ASSERT_TRUE(ms_since(0U) < 100U);
            works();
        }
    }
}

static void test_init_refuses_a_uart_that_does_not_fit(void)
{
    uart.Init.WordLength = UART_WORDLENGTH_9B;
    is(SM25_ERR_INVALID, sm25_init(&fp, &uart));
    uart.Init.Parity = UART_PARITY_EVEN;
    is(SM25_ERR_INVALID, sm25_init(&fp, &uart));
    uart.Init.WordLength = UART_WORDLENGTH_8B;
    is(SM25_ERR_INVALID, sm25_init(&fp, &uart));
    uart.Init.Parity   = UART_PARITY_NONE;
    uart.Init.BaudRate = 0U;
    is(SM25_ERR_INVALID, sm25_init(&fp, &uart));
    TEST_ASSERT_EQUAL_UINT32(0U, command_count);
    is(SM25_ERR_INVALID, sm25_process(&fp));
    is(SM25_ERR_INVALID, sm25_delete(&fp, 1U));
}

static void test_init_says_that_there_is_no_mutex(void)
{
    uint16_t total = 0U;

    create_answer = OSAL_ERR_MUTEX;
    is(SM25_ERR_MUTEX, sm25_init(&fp, &uart));
    is(SM25_ERR_INVALID, sm25_get_count(&fp, &total));

    create_answer = OSAL_ERR_NONE;
    begin();
    lock_answer = OSAL_ERR_MUTEX;
    is(SM25_ERR_MUTEX, sm25_get_count(&fp, &total));
    is(SM25_ERR_MUTEX, sm25_wake(&fp));
    TEST_ASSERT_EQUAL_UINT32(0U, command_count);
    lock_answer = OSAL_ERR_NONE;
    works();
}

static void test_init_says_why_a_module_with_a_password_does_not_work(void)
{
    refusal = 0x24U;
    is(SM25_ERR_MODULE, sm25_init(&fp, &uart));
}

/* What the module says on its own at its start is in the UART before the first command. */
static void test_bytes_from_before_the_first_command_do_no_harm(void)
{
    dr_full = true;
    overrun = true;
    begin();
    dr_full = true;
    overrun = true;
    works();
}

static void test_other_baud_rates(void)
{
    static const uint32_t rates[] = { 9600U, 19200U, 38400U, 57600U };

    for (uint32_t i = 0U; i < 4U; i++)
    {
        setUp();
        uart.Init.BaudRate = rates[i];
        begin();
        works();
    }
}

static void test_the_uart_interrupt_is_off(void)
{
    uint16_t total = 0U;

    irq_off = true;
    is(SM25_ERR_UART, sm25_init(&fp, &uart));

    irq_off    = false;
    heard_size = 0U;
    begin();
    irq_off = true;
    is(SM25_ERR_UART, sm25_get_count(&fp, &total));
    irq_off    = false;
    heard_size = 0U;
    works();
}

static void test_the_uart_refuses(void)
{
    uint16_t id = 0U;

    begin();
    tx_answer = HAL_BUSY;
    is(SM25_ERR_UART, sm25_identify(&fp, &id, 100U));
    is(SM25_ERR_UART, sm25_identify_nb(&fp, &id, 100U));
    is(SM25_ERR_UART, sm25_process(&fp));
    tx_answer = HAL_OK;
    rx_answer = HAL_ERROR;
    is(SM25_ERR_UART, sm25_identify(&fp, &id, 100U));
    rx_answer = HAL_OK;
    works();
}

/*
 * ****************************************************************************************************
 * Whose finger
 * ****************************************************************************************************
*/

static void test_identify(void)
{
    uint16_t id = 0U;

    begin();
    templates[1]    = 4U;
    templates[2999] = 5U;
    comes(5U, 1500U, 800U);
    good(sm25_identify(&fp, &id, 3000U));
    TEST_ASSERT_EQUAL_UINT16(2999U, id);
    expect_prompts("");
    works();
}

static void test_identify_a_stranger(void)
{
    uint16_t id = 1000U;

    begin();
    templates[1] = 4U;
    comes(6U, 100U, 800U);
    is(SM25_ERR_NO_MATCH, sm25_identify(&fp, &id, 3000U));
    TEST_ASSERT_EQUAL_UINT16(1000U, id);
    works();
}

static void test_identify_a_bad_touch(void)
{
    uint16_t id = 1000U;

    begin();
    templates[1]  = 4U;
    dirty_touches = 1U;
    comes(4U, 100U, 800U);
    is(SM25_ERR_IMAGE, sm25_identify(&fp, &id, 3000U));
    TEST_ASSERT_EQUAL_UINT16(1000U, id);
    TEST_ASSERT_EQUAL_UINT32(1U, command_count);
    works();
}

static void test_identify_with_nobody_enrolled(void)
{
    uint16_t id = 1000U;

    begin();
    is(SM25_ERR_EMPTY, sm25_identify(&fp, &id, HAL_MAX_DELAY));
    TEST_ASSERT_EQUAL_UINT16(1000U, id);
}

static void test_nobody_comes(void)
{
    static const uint32_t times[] = { 0U, 1U, 5U, 50U, 1000U, 7000U, 61000U };
    uint16_t              id      = 1000U;

    for (uint32_t i = 0U; i < 7U; i++)
    {
        uint64_t start;

        setUp();
        begin();
        templates[1] = 4U;
        start        = now;
        is(SM25_ERR_NO_FINGER, sm25_identify(&fp, &id, times[i]));
        TEST_ASSERT_TRUE((ms_since(start) >= times[i]) && (ms_since(start) <= (times[i] + 20U)));
        TEST_ASSERT_EQUAL_UINT16(1000U, id);
        TEST_ASSERT_EQUAL_HEX16(0x0130U, commands[command_count - 1U]);
        works();
    }
}

static void test_for_ever(void)
{
    uint16_t id = 0U;

    begin();
    tick_base    = 0xFFFFFFFFU - 50000U;
    templates[1] = 4U;
    comes(4U, 200000U, 500U);
    good(sm25_identify(&fp, &id, HAL_MAX_DELAY));
    TEST_ASSERT_EQUAL_UINT16(1U, id);
}

static void test_verify(void)
{
    begin();
    templates[8] = 4U;
    templates[9] = 5U;
    comes(5U, 100U, 500U);
    good(sm25_verify(&fp, 9U, 1000U));
    TEST_ASSERT_EQUAL_HEX16(0x0101U, commands[0]);
    spend(1000U * MS);

    /* One that the module knows, but not under this id. */
    comes(4U, 100U, 500U);
    is(SM25_ERR_NO_MATCH, sm25_verify(&fp, 9U, 1000U));
    is(SM25_ERR_EMPTY, sm25_verify(&fp, 10U, 1000U));
    is(SM25_ERR_INVALID, sm25_verify(&fp, 0U, 1000U));
    is(SM25_ERR_INVALID, sm25_verify(&fp, 3001U, 1000U));
    spend(1000U * MS);
    is(SM25_ERR_NO_FINGER, sm25_verify(&fp, 9U, 100U));
    works();
}

/* The search takes as long as it takes, also with a short time for the touch. */
static void test_a_slow_search_is_no_missing_finger(void)
{
    uint16_t id = 0U;

    begin();
    templates[1] = 4U;
    think        = 4500U * 1000U;
    comes(4U, 20U, 500U);
    good(sm25_identify(&fp, &id, 200U));
    TEST_ASSERT_EQUAL_UINT16(1U, id);
}

/* The module's own time, when something set it again. */
static void test_the_module_gives_up_first(void)
{
    uint16_t id = 0U;

    begin();
    templates[1] = 4U;
    seconds      = 1U;
    is(SM25_ERR_NO_FINGER, sm25_identify(&fp, &id, 5000U));
    TEST_ASSERT_EQUAL_UINT32(1U, command_count);
    works();
}

/*
 * ****************************************************************************************************
 * New fingers
 * ****************************************************************************************************
*/

static void test_enroll(void)
{
    begin();
    good(sm25_enroll(&fp, 12U, 5000U));
    TEST_ASSERT_EQUAL_UINT8(5U, templates[12]);
    TEST_ASSERT_EQUAL_UINT16(1U, count());
    expect_prompts("PLPLPL");
    TEST_ASSERT_EQUAL_UINT32(1U, command_count);
    works();
}

/* Each touch has the whole time, and all of them together may take longer. */
static void test_the_time_is_for_each_touch(void)
{
    begin();
    reaction = 900U * MS;
    good(sm25_enroll(&fp, 12U, 1100U));
    TEST_ASSERT_EQUAL_UINT8(5U, templates[12]);
}

static void test_enroll_with_bad_touches(void)
{
    begin();
    dirty_touches = 2U;
    good(sm25_enroll(&fp, 12U, 5000U));
    expect_prompts("PAALPLPL");
    TEST_ASSERT_EQUAL_UINT8(5U, templates[12]);
    TEST_ASSERT_EQUAL_UINT32(1U, command_count);
    works();
}

static void test_enroll_says_no(void)
{
    begin();
    templates[12] = 7U;
    is(SM25_ERR_USED, sm25_enroll(&fp, 12U, 5000U));
    is(SM25_ERR_INVALID, sm25_enroll(&fp, 0U, 5000U));
    is(SM25_ERR_INVALID, sm25_enroll(&fp, 3001U, 5000U));
    expect_prompts("");

    /* The same finger again. */
    memset(hand, 7, sizeof(hand));
    is(SM25_ERR_DUPLICATE, sm25_enroll(&fp, 13U, 5000U));
    expect_prompts("PLPLPL");
    TEST_ASSERT_EQUAL_UINT16(1U, count());
    works();
}

/* With both of what the manual says about it: over, or three new touches. */
static void test_enroll_with_two_fingers(void)
{
    for (uint32_t i = 0U; i < 4U; i++)
    {
        setUp();
        begin();
        restarts     = ((i & 1U) != 0U);
        cancel_first = ((i & 2U) != 0U);
        hand[1]      = 6U;
        is(SM25_ERR_MISMATCH, sm25_enroll(&fp, 12U, 5000U));
        expect_prompts("PLPLPL");
        TEST_ASSERT_EQUAL_UINT16(0U, count());
        works();
    }
}

static void test_enroll_with_nobody(void)
{
    static const uint32_t gone_after[] = { 0U, 1U, 2U, 3U, 4U };
    static const char     *seen[]      = { "P", "PL", "PLP", "PLPL", "PLPLP" };

    for (uint32_t i = 0U; i < 5U; i++)
    {
        uint64_t start = 0U;

        setUp();
        begin();
        good(sm25_enroll_nb(&fp, 12U, 2000U));

        /* The person does what the first prompts say, and then nothing. */
        while (prompt_count <= gone_after[i])
        {
            obeys = (prompt_count < gone_after[i]);
            spend(500U);
            is(SM25_ERR_BUSY, sm25_process(&fp));
            start = now;
        }

        is(SM25_ERR_NO_FINGER, follow(500U));
        TEST_ASSERT_TRUE((ms_since(start) >= 1998U) && (ms_since(start) <= 2020U));
        expect_prompts(seen[i]);
        TEST_ASSERT_EQUAL_UINT16(0U, count());
        glass = NOBODY;
        obeys = true;
        works();
    }
}

static void test_the_default_prompt_is_not_needed(void)
{
    /* sm25_prompt_cb() of this file took the place of the one in the library. */
    begin();
    good(sm25_enroll(&fp, 1U, 5000U));
    TEST_ASSERT_EQUAL_UINT32(6U, prompt_count);
}

/*
 * ****************************************************************************************************
 * A cancel
 * ****************************************************************************************************
*/

static uint64_t cancel_time;

static void cancels(void)
{
    if (now >= cancel_time)
    {
        sm25_cancel(&fp);
        cancel_time = FOREVER;
    }
}

static void test_cancel_from_another_thread(void)
{
    uint16_t id = 0U;

    for (uint32_t i = 0U; i < 60U; i++)
    {
        uint64_t start;

        setUp();
        cancel_first = ((i % 2U) != 0U);
        last_word    = cancel_first ? 5000U : 0U;
        begin();
        templates[1] = 4U;
        start        = now;
        cancel_time  = now + (i * 100U);
        other_thread = cancels;
        is(SM25_ERR_CANCELLED, sm25_identify(&fp, &id, HAL_MAX_DELAY));
        TEST_ASSERT_TRUE(ms_since(start) < 25U);
        TEST_ASSERT_EQUAL_UINT32(2U, command_count);
        other_thread = NULL;

        /* The same command again at once does not take an answer to the first for its own. */
        comes(4U, 30U, 500U);
        good(sm25_identify(&fp, &id, 1000U));
        spend(1000U * MS);
        works();
    }
}

/* A module that takes long over the cancel, in both orders. */
static void test_a_slow_cancel(void)
{
    uint16_t id = 0U;

    for (uint32_t i = 0U; i < 3U; i++)
    {
        setUp();
        begin();
        cancel_first = (i != 0U);
        templates[1] = 4U;

        /* The last time the end of the first command comes well after the cancel's own. */
        think     = (i < 2U) ? 1000000U : 300000U;
        last_word = (i < 2U) ? 0U : 100000U;
        is(SM25_ERR_NO_FINGER, sm25_identify(&fp, &id, 100U));
        think = 3000U;
        comes(4U, 30U, 500U);
        good(sm25_identify(&fp, &id, 1000U));
        spend(1000U * MS);
        works();
    }
}

static void test_cancel_at_every_prompt(void)
{
    for (uint32_t i = 1U; i <= 6U; i++)
    {
        setUp();
        begin();
        cancel_at_prompt = i;

        if (i < 6U)
        {
            is(SM25_ERR_CANCELLED, sm25_enroll(&fp, 12U, HAL_MAX_DELAY));
            TEST_ASSERT_EQUAL_UINT16(0U, count());
            TEST_ASSERT_EQUAL_UINT32(i, prompt_count);
        }
        else
        {
            /* It has all three, and is faster than the cancel. */
            good(sm25_enroll(&fp, 12U, HAL_MAX_DELAY));
            TEST_ASSERT_EQUAL_UINT16(1U, count());
        }

        glass = NOBODY;
        put_at  = FOREVER;
        works();
    }
}

/* A cancel at any time around the touch gives one answer or the other, and it is true. */
static void test_a_cancel_that_comes_late(void)
{
    uint32_t found     = 0U;
    uint32_t cancelled = 0U;

    for (uint32_t i = 0U; i < 200U; i++)
    {
        uint16_t   id = 1000U;
        sm25_err_t err;

        setUp();
        begin();
        cancel_first = ((i % 2U) != 0U);
        templates[1] = 4U;
        comes(4U, 20U, 500U);
        cancel_time  = now + (95U * MS) + (i * 100U);
        other_thread = cancels;
        err          = sm25_identify(&fp, &id, 1000U);
        other_thread = NULL;
        spend(5U * MS);

        if (err == SM25_ERR_NONE)
        {
            TEST_ASSERT_EQUAL_UINT16(1U, id);
            found++;
        }
        else
        {
            is(SM25_ERR_CANCELLED, err);
            TEST_ASSERT_EQUAL_UINT16(1000U, id);
            cancelled++;
        }

        glass = NOBODY;
        works();
    }

    TEST_ASSERT_TRUE((found > 20U) && (cancelled > 20U));
}

static void test_a_cancel_with_nothing_to_end(void)
{
    uint16_t id = 0U;

    begin();
    sm25_cancel(&fp);
    works();

    /* A command without a touch comes to its own end. */
    think        = 50000U;
    cancel_time  = now + (10U * MS);
    other_thread = cancels;
    good(sm25_get_free_id(&fp, &id));
    TEST_ASSERT_EQUAL_UINT32(FOREVER == cancel_time, 1U);
    other_thread = NULL;
    think        = 3000U;
    works();
}

/* The module is gone, and does not even answer the cancel. */
static void test_the_module_goes_away(void)
{
    uint16_t id = 0U;
    uint64_t start;

    begin();
    templates[1] = 4U;
    good(sm25_identify_nb(&fp, &id, 1000U));
    spend(10U * MS);
    mode  = OFF;
    wakes = FOREVER;
    is(SM25_ERR_TIMEOUT, follow(1000U));

    start = now;
    is(SM25_ERR_TIMEOUT, sm25_get_free_id(&fp, &id));
    TEST_ASSERT_TRUE((ms_since(start) >= 5000U) && (ms_since(start) < 5010U));
    is(SM25_ERR_TIMEOUT, sm25_wake(&fp));

    wakes = 0U;
    good(sm25_wake(&fp));
    works();
}

/* Only one of the two answers to a cancel comes. */
static void test_a_cancel_with_one_answer(void)
{
    for (uint32_t i = 0U; i < 4U; i++)
    {
        uint16_t id = 0U;
        uint64_t start;

        setUp();
        begin();
        cancel_first = ((i & 2U) != 0U);
        templates[1] = 4U;
        start        = now;
        fault        = LOST_ANSWER;
        fault_at     = i & 1U;
        is(SM25_ERR_NO_FINGER, sm25_identify(&fp, &id, 100U));

        /* Without the cancel's own it takes the module's whole time. */
        TEST_ASSERT_TRUE(ms_since(start) < (((i == 1U) || (i == 2U)) ? 5200U : 400U));
        works();
    }
}

/*
 * ****************************************************************************************************
 * Without waiting
 * ****************************************************************************************************
*/

static void test_jobs(void)
{
    static const uint32_t every[] = { 1U, 100U, 1000U, 20000U, 200000U };

    for (uint32_t i = 0U; i < 5U; i++)
    {
        uint16_t id = 0U;

        setUp();
        begin();
        lock_answer = OSAL_ERR_MUTEX;
        good(sm25_enroll_nb(&fp, 12U, 5000U));
        is(SM25_ERR_BUSY, sm25_process(&fp));
        good(follow(every[i]));
        expect_prompts("PLPLPL");
        TEST_ASSERT_EQUAL_UINT8(5U, templates[12]);
        spend(1000U * MS);

        comes(5U, 100U, 400U);
        good(sm25_identify_nb(&fp, &id, 5000U));
        good(follow(every[i]));
        TEST_ASSERT_EQUAL_UINT16(12U, id);
        spend(1000U * MS);

        comes(6U, 100U, 400U);
        good(sm25_verify_nb(&fp, 12U, 5000U));
        is(SM25_ERR_NO_MATCH, follow(every[i]));
        spend(1000U * MS);

        good(sm25_identify_nb(&fp, &id, HAL_MAX_DELAY));
        spend(50U * MS);
        is(SM25_ERR_BUSY, sm25_process(&fp));
        sm25_cancel(&fp);
        is(SM25_ERR_CANCELLED, follow(every[i]));
        TEST_ASSERT_EQUAL_UINT32(0U, pauses);
        lock_answer = OSAL_ERR_NONE;
        works();
    }
}

static void test_one_job_at_a_time(void)
{
    uint16_t id    = 0U;
    uint16_t other = 1000U;
    uint32_t before;

    begin();
    templates[1] = 4U;
    comes(4U, 300U, 400U);
    good(sm25_identify_nb(&fp, &id, 5000U));
    before = command_count;
    is(SM25_ERR_BUSY, sm25_identify_nb(&fp, &other, 5000U));
    is(SM25_ERR_BUSY, sm25_verify_nb(&fp, 1U, 5000U));
    is(SM25_ERR_BUSY, sm25_enroll_nb(&fp, 2U, 5000U));
    is(SM25_ERR_BUSY, sm25_identify(&fp, &other, 5000U));
    is(SM25_ERR_BUSY, sm25_delete(&fp, 1U));
    is(SM25_ERR_BUSY, sm25_wake(&fp));
    TEST_ASSERT_EQUAL_UINT32(before, command_count);
    TEST_ASSERT_TRUE(now < (200U * MS));
    good(follow(100U));
    TEST_ASSERT_EQUAL_UINT16(1U, id);
    TEST_ASSERT_EQUAL_UINT16(1000U, other);
    works();
}

static void barges_in(void)
{
    uint16_t id = 1000U;

    is(SM25_ERR_BUSY, sm25_identify_nb(&fp, &id, 100U));
    is(SM25_ERR_BUSY, sm25_process(&fp));
}

/* Another thread comes while the first has the module and has not sent its command yet. */
static void test_two_threads_begin_at_once(void)
{
    uint16_t id = 0U;

    begin();
    templates[1] = 4U;

    /* The answer to the same command from before is still in the buffer. */
    comes(4U, 30U, 500U);
    good(sm25_identify(&fp, &id, 1000U));
    spend(1000U * MS);
    clear();
    id = 0U;

    comes(4U, 30U, 500U);
    at_tick = barges_in;
    good(sm25_identify_nb(&fp, &id, 1000U));
    good(follow(100U));
    TEST_ASSERT_EQUAL_UINT16(1U, id);
    TEST_ASSERT_EQUAL_UINT32(1U, command_count);
}

/* A time is never shorter than it says, wherever in a tick it begins. */
static void test_the_time_in_full(void)
{
    uint16_t id = 0U;

    begin();
    templates[1] = 4U;

    for (uint32_t i = 0U; i < 100U; i++)
    {
        uint64_t start;

        spend((MS - (now % MS)) + (i * 10U));
        start = now;
        good(sm25_identify_nb(&fp, &id, 5U));
        is(SM25_ERR_NO_FINGER, follow(5U));
        TEST_ASSERT_TRUE((tx_start - start) >= (5U * MS));
        TEST_ASSERT_TRUE((tx_start - start) <= (6U * MS + 50U));
    }
}

static uint32_t looks;

static void looks_in(void)
{
    /* It started nothing, so it only sees that something runs. */
    is(SM25_ERR_BUSY, sm25_process(&fp));
    looks++;
}

static void test_process_from_another_thread_leaves_a_waiting_call_alone(void)
{
    uint16_t id = 0U;

    begin();
    looks        = 0U;
    templates[1] = 4U;
    comes(4U, 100U, 400U);
    other_thread = looks_in;
    good(sm25_identify(&fp, &id, 1000U));
    other_thread = NULL;
    TEST_ASSERT_TRUE(looks > 100U);
    TEST_ASSERT_EQUAL_UINT16(1U, id);
}

/* Two answers right behind each other, with the look at the first one at every point of
   the second, and with the interrupts off meanwhile. */
static void test_no_byte_is_lost_while_one_looks(void)
{
    for (uint32_t i = 0U; i < 700U; i++)
    {
        uint16_t id = 0U;

        setUp();
        begin();
        masked_us    = 1U + (i % 40U);
        templates[1] = 4U;
        think        = 0U;
        comes(4U, 5U, 400U);
        good(sm25_identify_nb(&fp, &id, 1000U));
        spend((100U * MS) + (i * 10U));
        good(follow(5U + (i % 3U)));
        TEST_ASSERT_EQUAL_UINT16(1U, id);
    }
}

/*
 * ****************************************************************************************************
 * The rest
 * ****************************************************************************************************
*/

static void test_delete_and_count(void)
{
    uint16_t total = 1000U;
    uint16_t id    = 0U;

    begin();
    good(sm25_get_count(&fp, &total));
    TEST_ASSERT_EQUAL_UINT16(0U, total);
    good(sm25_get_free_id(&fp, &id));
    TEST_ASSERT_EQUAL_UINT16(1U, id);

    templates[1]    = 4U;
    templates[2]    = 5U;
    templates[4]    = 6U;
    templates[3000] = 7U;
    good(sm25_get_count(&fp, &total));
    TEST_ASSERT_EQUAL_UINT16(4U, total);
    good(sm25_get_free_id(&fp, &id));
    TEST_ASSERT_EQUAL_UINT16(3U, id);

    good(sm25_delete(&fp, 3000U));
    TEST_ASSERT_EQUAL_UINT8(NOBODY, templates[3000]);
    TEST_ASSERT_EQUAL_UINT16(3U, count());
    is(SM25_ERR_EMPTY, sm25_delete(&fp, 3000U));
    is(SM25_ERR_INVALID, sm25_delete(&fp, 0U));

    good(sm25_delete_all(&fp));
    TEST_ASSERT_EQUAL_UINT16(0U, count());
    is(SM25_ERR_EMPTY, sm25_delete_all(&fp));

    memset(templates, 9, sizeof(templates));
    id = 1000U;
    is(SM25_ERR_FULL, sm25_get_free_id(&fp, &id));
    TEST_ASSERT_EQUAL_UINT16(1000U, id);
    TEST_ASSERT_EQUAL_UINT32(0U, bad_packets);
}

static void test_every_error_code_has_a_name(void)
{
    static const uint8_t codes[] = { 0x11U, 0x12U, 0x13U, 0x14U, 0x15U, 0x16U, 0x17U, 0x18U, 0x19U,
                                     0x21U, 0x23U, 0x24U, 0x30U, 0x41U, 0x50U, 0x51U, 0x52U, 0x60U,
                                     0x61U, 0x70U };
    static const sm25_err_t names[] = {
        SM25_ERR_NO_MATCH, SM25_ERR_NO_MATCH,  SM25_ERR_EMPTY,     SM25_ERR_USED,      SM25_ERR_EMPTY,
        SM25_ERR_FULL,     SM25_ERR_MODULE,    SM25_ERR_MODULE,    SM25_ERR_DUPLICATE, SM25_ERR_IMAGE,
        SM25_ERR_NO_FINGER, SM25_ERR_MODULE,   SM25_ERR_MISMATCH,  SM25_ERR_CANCELLED, SM25_ERR_MODULE,
        SM25_ERR_MODULE,   SM25_ERR_MODULE,    SM25_ERR_INVALID,   SM25_ERR_MODULE,    SM25_ERR_MODULE,
    };

    begin();
    for (uint32_t i = 0U; i < sizeof(codes); i++)
    {
        refusal = codes[i];
        is(names[i], sm25_delete(&fp, 1U));
    }
    works();
}

static void test_standby_and_wake(void)
{
    uint16_t total = 0U;

    begin();
    good(sm25_standby(&fp));
    TEST_ASSERT_EQUAL_HEX16(0x0117U, commands[0]);
    is(SM25_ERR_TIMEOUT, sm25_get_count(&fp, &total));

    /* Its reset, and what it had in RAM is gone. */
    mode    = OFF;
    wakes   = now + (400U * MS);
    seconds = 5U;
    good(sm25_wake(&fp));
    TEST_ASSERT_EQUAL_UINT16(0U, seconds);
    TEST_ASSERT_EQUAL_UINT32(1U, mutexes);
    works();
}

/*
 * ****************************************************************************************************
 * Faults on the line
 * ****************************************************************************************************
*/

/* Every byte of every answer of an enrolment goes wrong in every way. */
static void test_faults_in_an_enrolment(void)
{
    static const fault_t kinds[] = { BAD_BIT, LOST_BYTE, OVERRUN };

    for (uint32_t kind = 0U; kind < 3U; kind++)
    {
        for (uint32_t at = 0U; at < 7U; at++)
        {
            for (uint32_t byte = 0U; byte < PACKET; byte += 1U + any(4U))
            {
                sm25_err_t err;

                setUp();
                begin();
                reaction = 50U * MS;
                fault    = kinds[kind];
                fault_at = at;
                where    = byte;
                err      = sm25_enroll(&fp, 12U, 300U);

                /* A lost LIFT of the last touch does no harm. Else it says what it knows. */
                if (err == SM25_ERR_NONE)
                {
                    TEST_ASSERT_TRUE(at >= 5U);
                    TEST_ASSERT_EQUAL_UINT8(5U, templates[12]);
                }
                else if (kinds[kind] == OVERRUN)
                {
                    is(SM25_ERR_UART, err);
                }
                else
                {
                    TEST_ASSERT_TRUE((err == SM25_ERR_ANSWER) || (err == SM25_ERR_NO_FINGER));
                }

                spend(200U * MS);
                glass = NOBODY;
                put_at  = FOREVER;
                lift_at = FOREVER;
                works();
            }
        }
    }
}

static void test_faults_in_a_short_command(void)
{
    static const fault_t kinds[] = { BAD_BIT, LOST_BYTE, LOST_ANSWER, OVERRUN };

    for (uint32_t kind = 0U; kind < 4U; kind++)
    {
        for (uint32_t byte = 0U; byte < PACKET; byte++)
        {
            uint16_t   total = 1000U;
            sm25_err_t err;

            setUp();
            begin();
            templates[3] = 1U;
            fault        = kinds[kind];
            fault_at     = 0U;
            where        = byte;
            err          = sm25_get_count(&fp, &total);

            switch (kinds[kind])
            {
                case BAD_BIT:
                    is((byte < 2U) ? SM25_ERR_TIMEOUT : SM25_ERR_ANSWER, err);
                    break;
                case OVERRUN:
                    is((byte < (PACKET - 1U)) ? SM25_ERR_UART : SM25_ERR_NONE, err);
                    break;
                default:
                    is(SM25_ERR_TIMEOUT, err);
                    break;
            }

            TEST_ASSERT_EQUAL_UINT16((err == SM25_ERR_NONE) ? 1U : 1000U, total);

            /* No cancel for a command that ends by itself. */
            TEST_ASSERT_EQUAL_UINT32(1U, command_count);
            works();
        }
    }
}

static void test_bytes_between_the_answers(void)
{
    for (uint32_t size = 1U; size <= 60U; size++)
    {
        for (uint32_t at = 0U; at < 2U; at++)
        {
            uint16_t id = 0U;

            setUp();
            begin();
            templates[1] = 4U;
            comes(4U, 50U, 400U);
            fault    = STRAY;
            fault_at = at;
            where    = size;
            good(sm25_identify(&fp, &id, 1000U));
            TEST_ASSERT_EQUAL_UINT16(1U, id);
            clear();
            works();
        }
    }
}

/* An answer to something else, as from before the last reset. */
static void test_an_answer_to_another_command(void)
{
    uint16_t total = 0U;

    begin();
    templates[1] = 4U;
    stale        = 1U;
    say(0x0107U, false, 55U, 1000U);
    good(sm25_get_count(&fp, &total));
    TEST_ASSERT_EQUAL_UINT16(1U, total);
}

/* While it is being stopped, the module still says things. */
static void test_nobody_is_told_anything_after_a_cancel(void)
{
    for (uint32_t i = 0U; i < 100U; i++)
    {
        setUp();
        begin();
        reaction = 2U * MS;
        good(sm25_enroll_nb(&fp, 12U, 5000U));
        spend(108U * MS + (i * 100U));
        (void)sm25_process(&fp);
        sm25_cancel(&fp);
        (void)sm25_process(&fp);
        (void)sm25_process(&fp);
        (void)sm25_process(&fp);

        if (fp.priv.step == 3U)
        {
            uint32_t before = prompt_count;

            is(SM25_ERR_CANCELLED, follow(100U));
            TEST_ASSERT_EQUAL_UINT32(before, prompt_count);
        }
        else
        {
            (void)follow(100U);
        }

        glass = NOBODY;
        put_at  = FOREVER;
        works();
    }
}

/*
 * ****************************************************************************************************
 * Arguments, and all of it together
 * ****************************************************************************************************
*/

#define EXPECT_ASSERT(call)                         \
    do                                              \
    {                                               \
        assert_expected = true;                     \
        if (setjmp(assert_jump) == 0)               \
        {                                           \
            (void)(call);                           \
            assert_expected = false;                \
            TEST_FAIL_MESSAGE("no assert: " #call); \
        }                                           \
        assert_expected = false;                    \
    }                                               \
    while (false)

static void test_a_null_is_stopped(void)
{
    uint16_t id = 0U;

    begin();
    EXPECT_ASSERT(sm25_init(NULL, &uart));
    EXPECT_ASSERT(sm25_init(&fp, NULL));
    EXPECT_ASSERT(sm25_wake(NULL));
    EXPECT_ASSERT(sm25_standby(NULL));
    EXPECT_ASSERT(sm25_identify(NULL, &id, 0U));
    EXPECT_ASSERT(sm25_identify(&fp, NULL, 0U));
    EXPECT_ASSERT(sm25_verify(NULL, 1U, 0U));
    EXPECT_ASSERT(sm25_enroll(NULL, 1U, 0U));
    EXPECT_ASSERT(sm25_identify_nb(NULL, &id, 0U));
    EXPECT_ASSERT(sm25_identify_nb(&fp, NULL, 0U));
    EXPECT_ASSERT(sm25_verify_nb(NULL, 1U, 0U));
    EXPECT_ASSERT(sm25_enroll_nb(NULL, 1U, 0U));
    EXPECT_ASSERT(sm25_process(NULL));
    EXPECT_ASSERT((sm25_cancel(NULL), 0));
    EXPECT_ASSERT(sm25_delete(NULL, 1U));
    EXPECT_ASSERT(sm25_delete_all(NULL));
    EXPECT_ASSERT(sm25_get_count(NULL, &id));
    EXPECT_ASSERT(sm25_get_count(&fp, NULL));
    EXPECT_ASSERT(sm25_get_free_id(NULL, &id));
    EXPECT_ASSERT(sm25_get_free_id(&fp, NULL));
}

/* A long day at a door, bare metal and with an RTOS, against what the module has. */
static void test_a_long_day(void)
{
    for (uint32_t day = 0U; day < 2U; day++)
    {
        setUp();
        has_rtos = (day == 1U);
        begin();

        for (uint32_t i = 0U; i < 400U; i++)
        {
            uint16_t id     = 1000U;
            uint16_t target = (uint16_t)(1U + any(6U));
            uint8_t  finger = (uint8_t)(1U + any(8U));
            uint16_t known  = find(finger);
            bool     late   = (any(6U) == 0U);
            bool     used   = (templates[target] != NOBODY);
            bool     none   = (count() == 0U);

            clear();
            reaction = (20U + any(60U)) * MS;

            switch (any(5U))
            {
                case 0U:
                    memset(hand, finger, sizeof(hand));
                    is(used ? SM25_ERR_USED : ((known != 0U) ? SM25_ERR_DUPLICATE : SM25_ERR_NONE),
                       sm25_enroll(&fp, target, 500U));
                    TEST_ASSERT_TRUE(used || (known != 0U) || (templates[target] == finger));
                    break;

                case 1U:
                    comes(finger, late ? 900U : any(300U), 150U + any(100U));
                    is(!used ? SM25_ERR_EMPTY
                             : (late ? SM25_ERR_NO_FINGER
                                     : ((templates[target] == finger) ? SM25_ERR_NONE
                                                                      : SM25_ERR_NO_MATCH)),
                       sm25_verify(&fp, target, 500U));
                    break;

                case 2U:
                    is(used ? SM25_ERR_NONE : SM25_ERR_EMPTY, sm25_delete(&fp, target));
                    break;

                default:
                    comes(finger, late ? 900U : any(300U), 150U + any(100U));
                    is(none ? SM25_ERR_EMPTY
                            : (late ? SM25_ERR_NO_FINGER
                                    : ((known != 0U) ? SM25_ERR_NONE : SM25_ERR_NO_MATCH)),
                       sm25_identify(&fp, &id, 500U));
                    TEST_ASSERT_EQUAL_UINT16((!none && !late && (known != 0U)) ? known : 1000U, id);
                    break;
            }

            spend(1300U * MS);
            TEST_ASSERT_EQUAL_UINT8(NOBODY, glass);
        }

        works();
    }
}

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_init_finds_the_module_and_takes_over_its_time);
    RUN_TEST(test_init_writes_nothing_that_is_right_already);
    RUN_TEST(test_a_packet_is_as_the_manual_has_it);
    RUN_TEST(test_init_waits_for_a_module_that_starts);
    RUN_TEST(test_init_gives_up_and_can_be_called_again);
    RUN_TEST(test_init_ends_what_the_module_was_at);
    RUN_TEST(test_init_refuses_a_uart_that_does_not_fit);
    RUN_TEST(test_init_says_that_there_is_no_mutex);
    RUN_TEST(test_init_says_why_a_module_with_a_password_does_not_work);
    RUN_TEST(test_bytes_from_before_the_first_command_do_no_harm);
    RUN_TEST(test_other_baud_rates);
    RUN_TEST(test_the_uart_interrupt_is_off);
    RUN_TEST(test_the_uart_refuses);
    RUN_TEST(test_identify);
    RUN_TEST(test_identify_a_stranger);
    RUN_TEST(test_identify_a_bad_touch);
    RUN_TEST(test_identify_with_nobody_enrolled);
    RUN_TEST(test_nobody_comes);
    RUN_TEST(test_for_ever);
    RUN_TEST(test_verify);
    RUN_TEST(test_a_slow_search_is_no_missing_finger);
    RUN_TEST(test_the_module_gives_up_first);
    RUN_TEST(test_enroll);
    RUN_TEST(test_the_time_is_for_each_touch);
    RUN_TEST(test_enroll_with_bad_touches);
    RUN_TEST(test_enroll_says_no);
    RUN_TEST(test_enroll_with_two_fingers);
    RUN_TEST(test_enroll_with_nobody);
    RUN_TEST(test_the_default_prompt_is_not_needed);
    RUN_TEST(test_cancel_from_another_thread);
    RUN_TEST(test_a_slow_cancel);
    RUN_TEST(test_cancel_at_every_prompt);
    RUN_TEST(test_a_cancel_that_comes_late);
    RUN_TEST(test_a_cancel_with_nothing_to_end);
    RUN_TEST(test_the_module_goes_away);
    RUN_TEST(test_a_cancel_with_one_answer);
    RUN_TEST(test_jobs);
    RUN_TEST(test_one_job_at_a_time);
    RUN_TEST(test_two_threads_begin_at_once);
    RUN_TEST(test_the_time_in_full);
    RUN_TEST(test_process_from_another_thread_leaves_a_waiting_call_alone);
    RUN_TEST(test_no_byte_is_lost_while_one_looks);
    RUN_TEST(test_delete_and_count);
    RUN_TEST(test_every_error_code_has_a_name);
    RUN_TEST(test_standby_and_wake);
    RUN_TEST(test_faults_in_an_enrolment);
    RUN_TEST(test_faults_in_a_short_command);
    RUN_TEST(test_bytes_between_the_answers);
    RUN_TEST(test_an_answer_to_another_command);
    RUN_TEST(test_nobody_is_told_anything_after_a_cancel);
    RUN_TEST(test_a_null_is_stopped);
    RUN_TEST(test_a_long_day);

    return UNITY_END();
}
