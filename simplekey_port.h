// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

/**
 * @file
 * @brief Queue ordering hooks for deferred callbacks.
 *
 * The defaults suffice when scanning and dispatch run serially. If they can
 * overlap, the platform must guarantee atomic index accesses and order the
 * slot and index accesses at both compiler and hardware levels. Volatile
 * indices alone do not provide portable thread synchronization. Serialize
 * access externally if the platform cannot provide these guarantees.
 *
 * Define SKEY_PORT_HEADER to use an application-provided header instead.
 */

#ifndef SIMPLEKEY_PORT_H
#define SIMPLEKEY_PORT_H

/**
 * @brief Order a successful index check before accessing the slot.
 *
 * The producer checks for space before reusing a slot. The consumer checks
 * for a published message before reading it.
 */
#define SKEY_ACQUIRE() ((void)0)

/**
 * @brief Order the slot access before advancing the local index.
 *
 * The producer publishes the message via write_index. The consumer releases
 * the slot for reuse via read_index after copying the message.
 */
#define SKEY_RELEASE() ((void)0)

#endif
