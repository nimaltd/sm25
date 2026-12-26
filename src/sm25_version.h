/**
 * @file        sm25_version.h
 * @brief       The version of sm25, written by libNIMA from libnima.yml.
 *
 * Change version: in libnima.yml, not this file. libNIMA writes it again on every
 * install, and its editor whenever it saves libnima.yml.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SM25_VERSION_H
#define SM25_VERSION_H

#define SM25_VERSION_MAJOR      2
#define SM25_VERSION_MINOR      0
#define SM25_VERSION_PATCH      0

/** The version as one number, for #if SM25_VERSION >= SM25_VERSION_OF(1, 2, 0). */
#define SM25_VERSION_OF(major, minor, patch)  ((major) * 65536UL + (minor) * 256UL + (patch))
#define SM25_VERSION            SM25_VERSION_OF(SM25_VERSION_MAJOR, SM25_VERSION_MINOR, SM25_VERSION_PATCH)

/** The version as text, such as "1.2.0", made from the three numbers. */
#define SM25_VERSION_STRING     SM25_VERSION_TEXT(SM25_VERSION_MAJOR) "." \
                                SM25_VERSION_TEXT(SM25_VERSION_MINOR) "." \
                                SM25_VERSION_TEXT(SM25_VERSION_PATCH)
#define SM25_VERSION_TEXT(x)    SM25_VERSION_TEXT_(x)
#define SM25_VERSION_TEXT_(x)   #x

#endif /* SM25_VERSION_H */
