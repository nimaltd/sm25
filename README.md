# 👆 fingerprint-sm25

[![CI](https://github.com/nimaltd/fingerprint-sm25/actions/workflows/ci.yml/badge.svg)](https://github.com/nimaltd/fingerprint-sm25/actions/workflows/ci.yml)
[![Stars](https://img.shields.io/github/stars/nimaltd/fingerprint-sm25?style=social)](https://github.com/nimaltd/fingerprint-sm25)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE.md)

The SM25 optical fingerprint module from CAMA, on a UART, written in C for the STM32 HAL.

It tells whose finger is on the glass, checks a finger against one id, and takes new fingers in, up to 3000 of them. The module does the comparing by itself, and the library speaks its protocol: every answer is checked, a finger is waited for as long as you like, and the wait can be ended at any time. It works on any STM32 family, bare metal or with an RTOS.

---

## ✨ What you get

- `sm25_identify()`: whose finger is it
- `sm25_verify()`: is it the finger of this id, which is quicker with many of them
- `sm25_enroll()`: a new finger, with three touches, and a callback that tells the person what to do next
- Delete one finger or all of them, how many there are, and the first free id
- Each of the three touch calls also as a job that returns at once: `sm25_identify_nb()`, `sm25_verify_nb()` and `sm25_enroll_nb()`, with `sm25_process()`
- A time to wait for the finger in milliseconds, or for ever, and `sm25_cancel()` that ends it from any thread or interrupt
- An error that says what happened: nobody came, a stranger, a bad image, an id in use, or a module that does not answer
- Every answer checked: its header, its command, its length and its sum
- Sleep, and getting ready again after it
- Nothing to configure, and no HAL callback to write
- As many modules as you have UARTs for
- Small: about 1.6 KB of flash, and 160 bytes of RAM for each module
- Unit tested on every commit

Not in it: moving the fingerprint data itself between the module and the STM32, the module's own security level, duplicate check and baud rate settings, and DMA.

---

## 📁 Layout

```
src/    sm25.h, sm25.c, sm25_version.h
test/   host unit tests, run on a PC
```

Installed into a project, the code keeps its `src/` folder, with the README, changelog and licence files around it. There is no `test/`: the section below about the tests refers to this repository, not to an installed copy.

`sm25_version.h` is for code that needs to know the version: `#if SM25_VERSION >= SM25_VERSION_OF(2, 0, 0)`, or `SM25_VERSION_STRING` to print it.

---

## ⚙️ Installing it

[libNIMA](https://github.com/nimaltd/libNIMA) copies the library into your project and adds it to your CMake, STM32CubeIDE, Keil, IAR or Makefile project for you. Your project file is backed up first.

Get it once per machine from [its releases page](https://github.com/nimaltd/libNIMA/releases/latest): the installer for Windows, macOS or Linux, which puts the `libnima` command on your PATH as well.

Then, from the root of your STM32 project:

```bash
libnima nimaltd/fingerprint-sm25
```

sm25 waits and locks through [osal](https://github.com/nimaltd/osal), so with an RTOS the wait sleeps and other threads run. libNIMA puts osal in first, and asks for its folder like any library. If another library already brought osal into your project, that copy is kept and nothing is asked.

### From a downloaded zip

Downloaded this repository with **Code**, **Download ZIP**? Give libNIMA the zip in place of `nimaltd/fingerprint-sm25`, with no need to unpack it:

```bash
libnima D:/Downloads/fingerprint-sm25-main.zip
```

Only the files the library needs are copied into your project, and the zip is left alone. An unpacked folder works the same way. On a machine with no internet, give it the osal zip as well, `libnima D:/Downloads/fingerprint-sm25-main.zip D:/Downloads/osal-main.zip`, so it does not try to fetch osal. [libNIMA's README](https://github.com/nimaltd/libNIMA#using-it) has every option, and how to install on a machine with no internet at all.

### Updating, and pinning a version

Run the same command again. Every file is replaced, and one you changed is saved to a `.bak` file first. osal is updated only when sm25 needs a newer one, and your `osal_config.h` is kept.

By default you get the newest code on `main`. To hold a project on one version, add `--ref` with a commit:

```bash
libnima nimaltd/fingerprint-sm25 --ref 0f1c07a
```

### Or copy the files in by hand

1. Copy `src/sm25.h` and `src/sm25_version.h` into your project's `Core/Inc`
2. Copy `src/sm25.c` into your project's `Core/Src`
3. Copy every header in the `src` folder of [osal](https://github.com/nimaltd/osal) into `Core/Inc`

### Or add the whole repository to a CMake build

If you keep this repository as a submodule rather than installing it:

```cmake
add_subdirectory(osal)     # sm25 needs it, and links it for you
add_subdirectory(fingerprint-sm25)
target_link_libraries(${CMAKE_PROJECT_NAME} nimaltd::sm25)
```

`target_link_libraries` has no `PRIVATE` on purpose. CubeMX links your application without one, and CMake refuses to mix the two forms on one target.

The target is INTERFACE, the same kind `libnima` writes: the sources compile as part of your own target, so they find `main.h` and the HAL with your include paths and defines.

---

## 🔌 Wiring and CubeMX

### The module

| SM25 | Pin | Goes to |
|---|---|---|
| Touch power | 1 | 3.3 V, always on. It feeds only the ring that feels a finger, about 2 microamperes |
| Finger detect | 2 | Any GPIO input, or nothing. High while a finger is there |
| TX | 3 | RX of the UART |
| RX | 4 | TX of the UART |
| GND | 5 | GND |
| VIN | 6 | 3.3 V, up to 150 mA while it looks at a finger |
| Reset | 7 | Any GPIO output, or nothing. Low for more than 100 ms is a reset |

The numbers are from the maker's page. Boards and cables differ, so go by what is printed on yours. The module is a 3.3 V one, its supply and its lines. A regulator for the STM32 alone may be too small for both.

The library needs TX, RX, power and ground. The other pins are yours, for [saving power](#saving-power).

The commands are from CAMA's manual of the SM50, a module of the same family, and the pins from [their page of the SM25](https://www.camabio.com/en/cama-sm25-oem-optical-fingerprint-module.html).

### In CubeMX

- **The UART**: Mode **Asynchronous**, **115200 Bits/s**, **8 Bits**, parity **None**, stop bits **1**
- **NVIC Settings**: enable the UART's **global interrupt**
- **RX** pin: **Pull-up**, so that a module without power sends nothing
- **DMA Settings**: nothing. At 115200 baud there is a byte every 87 microseconds, and only while an answer comes

There is no HAL callback to write. The UART belongs to the library, and nothing else may send or receive on it, `printf()` included.

---

## 🚀 Getting started

```c
#include "sm25.h"

sm25_t reader;

int main(void)
{
    uint16_t id;

    /* ... HAL init, MX_GPIO_Init(), MX_USART1_UART_Init() ... */

    if (sm25_init(&reader, &huart1) != SM25_ERR_NONE)
    {
        Error_Handler();
    }

    while (1)
    {
        /* Up to 10 seconds for a finger. */
        switch (sm25_identify(&reader, &id, 10000))
        {
            case SM25_ERR_NONE:      open_the_door(id); break;
            case SM25_ERR_NO_MATCH:  red_light();       break;
            case SM25_ERR_NO_FINGER: break;                     /* Nobody came. */
            default:                 break;                     /* Try again.   */
        }

        HAL_Delay(1000);
    }
}
```

`sm25_init()` waits until the module is there, up to a second after power on. A finger that is still on the glass is read again by the next call. That is what the second in the loop is for, or look at the finger detect pin.

`sm25_verify(&reader, id, 10000)` is the same for one id: `SM25_ERR_NONE` when it is that finger, `SM25_ERR_NO_MATCH` when it is another. Use it after a card or a code has said who it should be.

### A new finger

It takes three touches of the same finger, and it is lifted between them. The library tells you what the person has to do, in a function that you write:

```c
void sm25_prompt_cb(sm25_t *handle, sm25_prompt_t prompt)
{
    switch (prompt)
    {
        case SM25_PROMPT_PUT:   lcd_print("Put your finger on");       break;
        case SM25_PROMPT_LIFT:  lcd_print("Take it off");              break;
        case SM25_PROMPT_AGAIN: lcd_print("Not good. Take it off,\n"
                                          "and put it on again");      break;
    }
}
```

```c
uint16_t   id;
sm25_err_t err = sm25_get_free_id(&reader, &id);

if (err == SM25_ERR_NONE)
{
    /* 20 seconds for each touch. */
    err = sm25_enroll(&reader, id, 20000);
}

if (err == SM25_ERR_NONE)
{
    /* The finger is in the module, under id. */
}
else if (err == SM25_ERR_DUPLICATE)
{
    /* It was there already, under another one. */
}
```

- The module keeps the fingers through a power off. Which person an id stands for is yours to keep
- An id that has a finger gives `SM25_ERR_USED`. To replace one, call `sm25_delete()` first
- The callback comes from inside `sm25_enroll()`. Show something there and return. Of this library, only `sm25_cancel()` may be called in it

### Without waiting

`sm25_identify()` waits for a person, and that can take long. When your loop has other things to do, start it as a job and ask on every turn:

```c
sm25_err_t err = sm25_process(&reader);

if (err != SM25_ERR_BUSY)
{
    if (err == SM25_ERR_NONE)
    {
        open_the_door(id);
    }

    /* The next one. id has to stay where it is, so it is a global or a static one. */
    sm25_identify_nb(&reader, &id, HAL_MAX_DELAY);
}
```

- `sm25_identify_nb()`, `sm25_verify_nb()` and `sm25_enroll_nb()` return `SM25_ERR_NONE` once the job has begun, or at once what is wrong. `SM25_ERR_BUSY` means that another job runs, and nothing happened
- `sm25_process()` moves the job on. It returns `SM25_ERR_BUSY` while it runs, then how it ended. Asked again, it says the same until the next job
- The answers come in by themselves, so a loop that is late by a second loses nothing. The prompts of an enrolment only come later
- Call it at least every few milliseconds during an enrolment, and the person sees no delay

### Ending the wait

`sm25_cancel()` ends the wait for a finger, from another thread, from `sm25_prompt_cb()` or from the interrupt of a button. It returns at once, and the call that waits, or the job, then ends with `SM25_ERR_CANCELLED`. When the finger came just before it, the job ends with what the module found.

While a job waits for a finger, `sm25_delete()` and the other calls give `SM25_ERR_BUSY`. So cancel it, ask `sm25_process()` until it is no longer busy, and go on.

### Saving power

Asleep, the module still takes about 5 mA. Off, it takes nothing, and the finger detect pin still works from the touch power. So the least power is a switch in VIN, a transistor on a GPIO pin, and the finger detect pin on an interrupt that wakes the STM32:

```c
/* A finger is there: finger detect went high. */
HAL_GPIO_WritePin(SM25_POWER_GPIO_Port, SM25_POWER_Pin, GPIO_PIN_SET);

if (sm25_wake(&reader) == SM25_ERR_NONE)
{
    err = sm25_identify(&reader, &id, 2000);
}

HAL_GPIO_WritePin(SM25_POWER_GPIO_Port, SM25_POWER_Pin, GPIO_PIN_RESET);
```

`sm25_wake()` waits until the module is ready, about 400 ms after power on, and is needed after every reset or power on that comes later than `sm25_init()`. With no switch in VIN, `sm25_standby()` puts it to sleep, and only its reset pin wakes it: low for more than 100 ms, then `sm25_wake()`.

### With an RTOS

Set `OSAL_RTOS` in your `osal_config.h`:

| Value | For |
|---|---|
| `OSAL_RTOS_NONE` | Bare metal, no RTOS |
| `OSAL_RTOS_CMSIS_V1` | FreeRTOS through CMSIS-RTOS v1, `cmsis_os.h` |
| `OSAL_RTOS_CMSIS_V2` | FreeRTOS through CMSIS-RTOS v2, `cmsis_os2.h` |
| `OSAL_RTOS_THREADX` | ThreadX, `tx_api.h` |

The calls that wait then sleep meanwhile, and other threads run. Any number of threads may call them, and they take turns. So a thread that wants to delete a finger while another waits for one calls `sm25_cancel()` first, or it waits as long as the other. A job from an `_nb` call belongs to the thread that started it, which also calls `sm25_process()`. While it runs, the others get `SM25_ERR_BUSY`.

Start the RTOS first. With one set, call every function but `sm25_cancel()` from a thread, `sm25_init()` included, and never from `main()` before the kernel starts.

### Several modules

Each has an `sm25_t` and a UART of its own. `sm25_prompt_cb()` is told which one it is about.

---

## 🧰 API

| Function | What it does |
|---|---|
| `sm25_err_t sm25_init(sm25_t *handle, UART_HandleTypeDef *huart)` | Set up a module, and wait until it is there |
| `sm25_err_t sm25_wake(sm25_t *handle)` | Get ready again after its reset or its power came back |
| `sm25_err_t sm25_standby(sm25_t *handle)` | Put it to sleep |
| `sm25_err_t sm25_identify(sm25_t *handle, uint16_t *id, uint32_t timeout_ms)` | Wait for a finger, and find out whose it is |
| `sm25_err_t sm25_verify(sm25_t *handle, uint16_t id, uint32_t timeout_ms)` | Wait for a finger, and check it against one id |
| `sm25_err_t sm25_enroll(sm25_t *handle, uint16_t id, uint32_t timeout_ms)` | Take a new finger in. The time is for each touch |
| `sm25_identify_nb(...)`, `sm25_verify_nb(...)`, `sm25_enroll_nb(...)` | The same as jobs. Return at once |
| `sm25_err_t sm25_process(sm25_t *handle)` | Move the job on, and say how it goes |
| `void sm25_cancel(sm25_t *handle)` | End the wait for a finger |
| `sm25_err_t sm25_delete(sm25_t *handle, uint16_t id)` | Forget one finger |
| `sm25_err_t sm25_delete_all(sm25_t *handle)` | Forget all of them |
| `sm25_err_t sm25_get_count(sm25_t *handle, uint16_t *count)` | How many there are |
| `sm25_err_t sm25_get_free_id(sm25_t *handle, uint16_t *id)` | The first id with no finger |
| `void sm25_prompt_cb(sm25_t *handle, sm25_prompt_t prompt)` | Yours to write: what the person has to do next |

`HAL_MAX_DELAY` as the time waits for ever. A number that comes back through a pointer changes only when the call returns `SM25_ERR_NONE`.

| Error | Means |
|---|---|
| `SM25_ERR_NONE` | Done, or started. It is 0 |
| `SM25_ERR_INVALID` | `sm25_init()` did not work, the UART is not set to 8 bits without parity, or the id is out of range |
| `SM25_ERR_BUSY` | A job runs |
| `SM25_ERR_UART` | The command did not go out, or something else uses the UART |
| `SM25_ERR_TIMEOUT` | The module does not answer |
| `SM25_ERR_ANSWER` | An answer with a bit wrong |
| `SM25_ERR_MUTEX` | The RTOS could not create the mutex, usually a heap that is too small, or refused it, as from an interrupt |
| `SM25_ERR_MODULE` | The module failed, or refused it for a reason of its own |
| `SM25_ERR_NO_FINGER` | Nobody touched it in time |
| `SM25_ERR_CANCELLED` | `sm25_cancel()` ended it |
| `SM25_ERR_IMAGE` | The finger was not well on the glass, or too dirty or dry |
| `SM25_ERR_NO_MATCH` | Not one of the fingers, or not the one of that id |
| `SM25_ERR_EMPTY` | No finger under that id, or none at all |
| `SM25_ERR_USED` | The id has a finger already |
| `SM25_ERR_DUPLICATE` | The finger is there already, under another id |
| `SM25_ERR_MISMATCH` | The three touches do not make one finger |
| `SM25_ERR_FULL` | No id is free |

Only `sm25_cancel()` may be called from an interrupt.

Everything in an `sm25_t` is the library's own, in its member `priv`. What you ask for comes through the pointer you give.

A `NULL` pointer is a bug in the calling code, so it is not returned as an error: `assert_param()` stops at it, the way the HAL does. That needs **Enable Full Assert** in CubeMX (Project Manager, Code Generator), which defines `USE_FULL_ASSERT`. Turn it on while developing, and a `NULL` lands in `assert_failed()` with the file and line. Without it, nothing checks.

---

## 🧪 Running the tests

The tests run on your PC, not on hardware. They have a module of their own that keeps to the maker's protocol, a person whose finger comes, stays and goes, a UART, and a clock that moves by the microsecond. Answers come late, cut short or with a wrong bit, the module loses its power, a wait is cancelled at every point there is, and two threads come at once. After each fault the next call has to work. You need cmake and any C compiler, nothing else: [Unity](https://github.com/ThrowTheSwitch/Unity) is vendored into `test/unity/`, so there is nothing to install.

One command does everything:

```bash
python test/run_tests.py
```

It configures, builds and runs the suite, then tells you plainly whether it passed. The RTOS is osal's, which has its own tests. Add `--clean` to start from an empty build folder.

If you prefer doing it by hand:

```bash
cmake -S test -B test/build
cmake --build test/build
ctest --test-dir test/build --output-on-failure
```

---

## ⬆️ Coming from version 1

Version 1 is kept as the release [v1.0.0](https://github.com/nimaltd/fingerprint-sm25/releases/tag/v1.0.0), for a project that stays on it.

| Was | Is now |
|---|---|
| `FingerPrint.h`, `FingerPrint.c`, `FingerPrintConfig.h`, `FingerPrintUser.c` at the top | `src/sm25.h`, `src/sm25.c`, and nothing to configure |
| The LL driver for the USART | The HAL. Set the USART back to HAL in CubeMX |
| `_FP_USART`, `_FP_DETECT_GPIO`, `_FP_DETECT_PIN` | The UART is given to `sm25_init()`. The pin is yours |
| `_FP_USE_FREERTOS` | `OSAL_RTOS` in `osal_config.h` |
| `FP_Init()` | `sm25_init(&reader, &huart1)` |
| `FP_RxCallback()` in the USART's interrupt handler, `FP_Loop()` in the main loop | Gone. `sm25_process()` only for a job of your own |
| `FP_TestConnection()` | `sm25_init()` and `sm25_wake()` say if it is there |
| `FP_Identify()`, 0 for no match and for every error | `sm25_identify(&reader, &id, time)`, with an error that says which |
| `FP_UserDetect(id)` | What `sm25_identify()` returns |
| `FP_Enroll(id)` | `sm25_enroll(&reader, id, time)` |
| `FP_UserPutFinger()`, `FP_UserRelaseFinger()` | `sm25_prompt_cb()` with `SM25_PROMPT_PUT` and `SM25_PROMPT_LIFT` |
| `FP_ClearTemplate(id)`, `FP_ClearAllTemplate()` | `sm25_delete(&reader, id)`, `sm25_delete_all(&reader)` |
| `FP_GetEmptyID()`, `FP_GetEnrollCount()` | `sm25_get_free_id(&reader, &id)`, `sm25_get_count(&reader, &count)` |
| `FP_SetFingerTimeOut()`, `FP_GetFingerTimeOut()` | The time is an argument of each call, in milliseconds |
| `FP_Cancel()` | `sm25_cancel(&reader)` |
| `FP_EnterStadbyMode()` | `sm25_standby(&reader)` |
| `FP_GetFirmwareVersion()` | Gone |
| `true` when it worked | `SM25_ERR_NONE`, which is 0. So check for it by name |

The [changelog](CHANGELOG.md) lists what is fixed.

---

## 🛠️ Troubleshooting

**`SM25_ERR_TIMEOUT` from `sm25_init()`.** The module hears nothing, or cannot be heard. In this order: TX to RX and RX to TX, 3.3 V on VIN that holds while the module starts, the baud rate, which is 115200 unless somebody changed it, and the ground.

**`SM25_ERR_UART`.** The UART's global interrupt is off in CubeMX, or something else in the program uses the same UART.

**`SM25_ERR_INVALID` from `sm25_init()`.** It comes before `MX_USART1_UART_Init()`, or the UART is not set to 8 bits and parity None.

**`SM25_ERR_INVALID` from every other call.** `sm25_init()` did not work. After an error it may be called again.

**The same finger opens the door again and again.** It is still on the glass. Wait until the finger detect pin is low, or for a second.

**`SM25_ERR_IMAGE` with some people.** A dry finger, or only its tip. Clean the glass, and let them press a little harder with the flat of the finger. Taking a second finger in under another id helps those with worn ones.

---

## 🤝 Contributing

Bug reports and pull requests are welcome. See [CONTRIBUTING.md](CONTRIBUTING.md) for the style rules and how to run the tests. Nothing to sign, just open a pull request.

---

## 💖 Support

I write these libraries in my own time and give them away, because good tools should be easy to get. If this one saved you an afternoon, there are two things that genuinely help:

**⭐ Star the repo.** It costs you one click, it helps other engineers find the library, and it is the main reason I keep going.

**☕ [Buy me a coffee on Ko-fi](https://ko-fi.com/nimaltd).** Any amount is a real motivation to keep writing, documenting and maintaining this work.

[![GitHub](https://img.shields.io/badge/GitHub-Follow-black?style=for-the-badge&logo=github)](https://github.com/NimaLTD)
[![YouTube](https://img.shields.io/badge/YouTube-Subscribe-red?style=for-the-badge&logo=youtube)](https://youtube.com/@nimaltd)
[![Instagram](https://img.shields.io/badge/Instagram-Follow-purple?style=for-the-badge&logo=instagram)](https://instagram.com/github.nimaltd)
[![LinkedIn](https://img.shields.io/badge/LinkedIn-Connect-blue?style=for-the-badge&logo=linkedin)](https://linkedin.com/in/nimaltd)
[![Email](https://img.shields.io/badge/Email-Contact-red?style=for-the-badge&logo=gmail)](mailto:nima.askari@gmail.com)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-Support-orange?style=for-the-badge&logo=ko-fi)](https://ko-fi.com/nimaltd)

---

## 📜 License

Apache License 2.0. See [LICENSE.md](LICENSE.md).

You are free to use this in commercial and closed source products. What the license asks in return is that you keep the copyright notice and pass along the [NOTICE](NOTICE) file, so the credit travels with the code.

The test folder vendors [Unity](https://github.com/ThrowTheSwitch/Unity) under its own MIT license, kept in [test/unity/LICENSE.txt](test/unity/LICENSE.txt). It is only used for testing and is not part of what you flash to a device.
