# Changelog

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [2.0.0] - 2026-12-26

Written anew, with `sm25_` for every name. The [README](README.md) lists every old
call with its new one, under "Coming from version 1".

### Changed

- **The STM32 HAL in place of the LL driver, on every family.**
- **A handle for each module**, set up by `sm25_init()`. Version 1 had one, set in
  `FingerPrintConfig.h`.
- **Every call returns an error that says what happened.** Nobody came, a stranger and a
  module that does not answer were all the same 0 before.
- The time to wait for a finger is an argument, in milliseconds or for ever.
- What the person has to do comes through one callback, `sm25_prompt_cb()`.
- Nothing to call from the UART's interrupt or from the main loop.
- Waits and the mutex go through [osal](https://github.com/nimaltd/osal), for bare
  metal, FreeRTOS and ThreadX.
- The repository is called fingerprint-sm25. It was Fingerprint-SM25-, and the old
  address leads to it.
- The licence is Apache 2.0.

### Added

- `sm25_verify()`, which checks a finger against one id.
- `sm25_identify_nb()`, `sm25_verify_nb()`, `sm25_enroll_nb()` and `sm25_process()`, which
  never wait.
- `sm25_cancel()` from any thread or interrupt.
- `sm25_wake()`, for a module whose power is switched.
- Unit tests, with CI on every commit.
- `libnima.yml`, so [libNIMA](https://github.com/nimaltd/libNIMA) can install it.

### Fixed

- **An answer right behind another was lost.**
- **An enrolment waited for the finger without an end.**
- An enrolment was over at the first bad image. Now the person is asked for the touch
  again, as the module does it.
- One byte of noise in front of an answer made it unreadable.
- An answer was taken for the one to the last command, whatever it was to.
- The files did not compile where upper and lower case matter in a file name.

## [1.0.0] - 2019-08-08

The first version.
