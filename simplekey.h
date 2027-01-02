// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

/**
 * @file
 * @brief Public interface of SimpleKey.
 *
 * Initialize each key with skey_init_key() and bind the array to a group
 * with skey_init_group(). Pass a bitmap of all pressed keys to skey_scan()
 * at a fixed interval. Immediate callbacks run during the scan. Deferred
 * callbacks run when you call skey_dispatch().
 */

#ifndef SIMPLEKEY_H
#define SIMPLEKEY_H

#include <stdint.h>

/**
 * @brief Platform port header.
 *
 * Define this macro to the name of the header providing the platform hooks
 * (SKEY_ACQUIRE() and SKEY_RELEASE()) when the port file lives outside the
 * library tree, for example -DSKEY_PORT_HEADER='"my_port.h"'. When it is not
 * defined, the shipped "simplekey_port.h" next to this header is used.
 */
#ifdef SKEY_PORT_HEADER
#include SKEY_PORT_HEADER
#else
#include "simplekey_port.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Tick counter type.
 *
 * One tick is one scan of a key. Keep this type unsigned when changing the
 * range of the counters and timing settings.
 */
typedef uint16_t skey_tick_t;

/**
 * @brief Maximum value of the internal tick counters.
 *
 * Disables the corresponding gesture check when used as a threshold.
 * The built-in debounce filter can still confirm a change at this value.
 */
#define SKEY_MAX_TICK                       ((skey_tick_t)(-1))
/**
 * @brief Maximum value of the press counter.
 *
 * skey_t.press_count saturates at SKEY_MAX_PRESS_COUNT.
 */
#define SKEY_MAX_PRESS_COUNT                (0xFF)
/**
 * @brief Maximum number of elements of a queue buffer.
 *
 * @note The ring buffer always leaves one slot free, so a queue created with
 *       this size holds at most 255 messages.
 */
#define SKEY_MAX_QUEUE_SIZE                 (256)
/**
 * @brief Minimum number of elements of a queue buffer.
 *
 * @note A queue created with this size holds at most one message.
 */
#define SKEY_MIN_QUEUE_SIZE                 (2)
/** Number of bytes needed for a bitmap of key_count keys. */
#define SKEY_BITMAP_SIZE(key_count)         (((key_count) + 7U) >> 3)

/** Confirmed press. The count already includes this press. */
#define SKEY_EVENT_PRESS                    (1U << 0)
/** Confirmed release. May coincide with SKEY_EVENT_LONG_PRESS_END. */
#define SKEY_EVENT_RELEASE                  (1U << 1)
/** First gesture check past the long-press threshold while pressed. */
#define SKEY_EVENT_LONG_PRESS_START         (1U << 2)
/** First confirmed release after SKEY_EVENT_LONG_PRESS_START. */
#define SKEY_EVENT_LONG_PRESS_END           (1U << 3)
/** The multi-press sequence ended because the key was held too long. */
#define SKEY_EVENT_MULTI_PRESS_HOLD_TIMEOUT (1U << 4)
/** The gap after release ended the sequence. Use press_count for clicks. */
#define SKEY_EVENT_MULTI_PRESS_GAP_TIMEOUT  (1U << 5)

/** Debounce result for one sample. */
typedef enum {
    /** Keep timing the current state and defer gesture checks. */
    SKEY_DEBOUNCE_PENDING,
    /** Confirm a press or release. */
    SKEY_DEBOUNCE_FLIP,
    /** Keep the current state and allow gesture checks. */
    SKEY_DEBOUNCE_KEEP,
} skey_debounce_result_t;

/**
 * @brief Select when the event callback runs.
 */
typedef enum {
    /** Queue messages for delivery by skey_dispatch(). */
    SKEY_CALLBACK_MODE_DEFERRED = 0,
    /** The callback runs in skey_scan() as soon as an event is raised. */
    SKEY_CALLBACK_MODE_IMMEDIATE,
} skey_callback_mode_t;

/**
 * @brief Key object.
 *
 * Initialize with skey_init_key(). Treat all fields except user_data as
 * read-only. Do not read internal state concurrently with skey_scan().
 * Deferred callbacks receive the flags and count saved at scan time.
 */
typedef struct {
    /** Per-key filter state, initially zero. */
    skey_tick_t debounce_state;
    /** Elapsed gesture ticks, capped at SKEY_MAX_TICK. */
    skey_tick_t gesture_ticks;
    /**
     * Confirmed presses, capped at SKEY_MAX_PRESS_COUNT.
     * Retains the final count until the next sequence starts at 1.
     */
    uint8_t press_count;
    /** Internal packed state and flags. */
    uint8_t status;
    /** Passed to event_cb. Queued messages retain the pointer value. */
    void *user_data;
} skey_t;

/**
 * @brief Event queue message.
 *
 * Snapshot of one key's flags, press count and user pointer from one scan.
 */
typedef struct {
    /** Bitwise OR of the SKEY_EVENT_* flags raised for this key. */
    uint8_t events;
    /** Press count at scan time. Always 1 when gestures are disabled. */
    uint8_t press_count;
    /** User data of the key that raised the event. */
    void *user_data;
} skey_message_t;

/**
 * @brief Single-producer single-consumer event queue.
 *
 * In deferred mode the group retains the buffer pointer supplied in
 * skey_group_config_t. Keep the buffer valid while the group uses it.
 */
typedef struct {
    /** Application-provided array of messages. */
    skey_message_t *buffer;
    /**
     * Buffer length minus one. This is both the maximum number of pending
     * messages and the mask used to wrap the indices.
     */
    uint8_t capacity;
    /** Next slot for skey_scan() to fill. */
    volatile uint8_t write_index;
    /** Next slot for skey_dispatch() to read. */
    volatile uint8_t read_index;
} skey_queue_t;

/**
 * @brief Filter one sample in skey_scan().
 *
 * state points to the key's debounce_state. Only the filter updates it.
 * confirmed and raw are the last confirmed and current sampled bits.
 * threshold applies to the next transition.
 *
 * Idle keys skip raw zeros. After SKEY_DEBOUNCE_KEEP or SKEY_DEBOUNCE_FLIP,
 * keep *state nonzero if the filter needs more samples while released.
 */
typedef skey_debounce_result_t (*skey_debounce_fn_t)(skey_tick_t *state,
                                                     uint8_t confirmed,
                                                     uint8_t raw,
                                                     skey_tick_t threshold);

/** Receives one key's combined event flags, press count and user data. */
typedef void (*skey_event_cb_t)(uint8_t events, uint8_t press_count,
                                void *user_data);

/**
 * @brief Key group.
 *
 * skey_init_group() binds the key array and sets up the event callback,
 * timing settings and optional queue.
 */
typedef struct {
    /** Application-owned array of key states in bitmap order. */
    skey_t *keys;
    /** Number of keys processed by each scan. */
    uint8_t key_count;
    /** Nonzero enables long-press and multi-press detection. */
    uint8_t enable_gesture;
    /** The configured filter or the built-in integrator. */
    skey_debounce_fn_t debounce;
    /** Event callback, called with the events of one key. */
    skey_event_cb_t event_cb;
    /** Callback execution mode, copied from the configuration. */
    skey_callback_mode_t callback_mode;
    /** Threshold passed to the filter while the key is released. */
    skey_tick_t press_debounce_ticks;
    /** Threshold passed to the filter while the key is pressed. */
    skey_tick_t release_debounce_ticks;
    /** Threshold for starting a long press. */
    skey_tick_t long_press_threshold_ticks;
    /** Multi-press timeout while the key is held. */
    skey_tick_t multi_press_hold_timeout_ticks;
    /** Multi-press timeout while waiting for the next press. */
    skey_tick_t multi_press_gap_timeout_ticks;
    /** Pending messages for skey_dispatch(). Unused in immediate mode. */
    skey_queue_t queue;
} skey_group_t;

/**
 * @brief Group initialization configuration.
 *
 * Zero defaults select the built-in filter, press and release events only,
 * and deferred delivery. Only deferred mode requires a queue.
 *
 * The integrator counts opposing samples up to N. The next one confirms
 * the change and clears the count. Matching samples subtract one down to zero.
 *
 * Confirmation is tick 1. Gesture checks fire when the timer exceeds N.
 * Either timeout ends the click sequence. Long presses are independent.
 */
typedef struct {
    /**
     * Required. Initialize each element with skey_init_key() before scanning.
     * Keep the array valid while the group uses it.
     */
    skey_t *keys;
    /** Optional filter. NULL selects the built-in integrator. */
    skey_debounce_fn_t debounce;
    /**
     * Required. Test each relevant SKEY_EVENT_* bit with & because a single
     * call may report several flags for the same key.
     */
    skey_event_cb_t event_cb;
    /** Must be SKEY_CALLBACK_MODE_DEFERRED or SKEY_CALLBACK_MODE_IMMEDIATE. */
    skey_callback_mode_t callback_mode;
    /** Required for deferred delivery. Ignored in immediate mode. */
    skey_message_t *queue_buffer;
    /**
     * Deferred buffer length in elements, a power of two in
     * [SKEY_MIN_QUEUE_SIZE, SKEY_MAX_QUEUE_SIZE]. Ignored in immediate mode.
     */
    uint16_t queue_size;
    /** Number of elements in keys. Zero makes each scan a no-op. */
    uint8_t key_count;
    /** Nonzero enables long presses and click sequences. */
    uint8_t enable_gesture;
    /** Press threshold. Zero is immediate with the built-in filter. */
    skey_tick_t press_debounce_ticks;
    /** Release threshold. Zero is immediate with the built-in filter. */
    skey_tick_t release_debounce_ticks;
    /** Ticks from a confirmed press to SKEY_EVENT_LONG_PRESS_START. */
    skey_tick_t long_press_threshold_ticks;
    /**
     * Ticks from each confirmed press to SKEY_EVENT_MULTI_PRESS_HOLD_TIMEOUT.
     * A hold timeout prevents a gap timeout for the same sequence.
     */
    skey_tick_t multi_press_hold_timeout_ticks;
    /**
     * Ticks from a confirmed release to SKEY_EVENT_MULTI_PRESS_GAP_TIMEOUT
     * while a sequence is active. A new press confirmed before this timeout
     * adds to the same count.
     */
    skey_tick_t multi_press_gap_timeout_ticks;
} skey_group_config_t;

/**
 * @brief Initialize a key and bind its user data.
 *
 * The whole key state is cleared, so calling this function on an uninitialized
 * object is safe.
 *
 * @param key Key object to initialize in place.
 * @param user_data Optional pointer passed to event_cb. Keep its target
 *                  valid until all uses, including deferred callbacks, finish.
 *
 * @return 0 on success, -1 if key is NULL.
 */
int skey_init_key(skey_t *key, void *user_data);
/**
 * @brief Initialize a group from a configuration.
 *
 * Validate the configuration before modifying the group. Success replaces
 * the settings and discards pending messages. Failure leaves the group and
 * its queued messages unchanged. Neither case resets individual keys.
 * Call skey_init_key() again before changing the filter or gesture mode.
 *
 * @param group Group to initialize in place.
 * @param config Settings to copy into the group.
 *
 * @note The group retains config->keys and updates the keys in place.
 * @note config->queue_buffer must not be NULL in SKEY_CALLBACK_MODE_DEFERRED
 *       mode, and config->queue_size must then be a power of two between
 *       SKEY_MIN_QUEUE_SIZE and SKEY_MAX_QUEUE_SIZE.
 * @note Immediate mode ignores both queue fields. In deferred mode, keep the
 *       buffer valid while the group uses it. The config object itself may
 *       go out of scope after this call.
 *
 * @return 0 on success, -1 if group, config, config->keys or config->event_cb
 *         is NULL, callback_mode is invalid or the deferred queue is invalid.
 */
int skey_init_group(skey_group_t *group, const skey_group_config_t *config);
/**
 * @brief Scan a bitmap of the group's current key states.
 *
 * Key i uses bit (i & 7) of key_bitmap[i >> 3], least significant bit first.
 * Set the bit while the key is pressed and clear it while released. Unused
 * high bits in the last byte are ignored.
 *
 * Keys are processed in increasing index order. All events for one key
 * produce one immediate callback before the next key or one deferred message.
 * A full queue drops the new message. Key state still advances.
 *
 * @param group Initialized key group.
 * @param key_bitmap At least SKEY_BITMAP_SIZE(group->key_count) bytes.
 *                   Keep the bitmap unchanged until this call returns.
 *                   The group does not retain the pointer.
 * @return -1 if group or key_bitmap is NULL. Otherwise the number of
 *         messages dropped by this call, always 0 in immediate mode.
 *
 * @note Scan at a fixed period. Use one non-reentrant scanner per group and
 *       avoid concurrent access to the same key across groups.
 */
int skey_scan(skey_group_t *group, const uint8_t *key_bitmap);
/**
 * @brief Process queued events and run the event callback.
 *
 * In deferred mode, deliver queued messages in FIFO order, one callback per
 * message. Stop when the queue is empty or the limit is reached.
 *
 * @param group Initialized key group.
 * @param max_message_count Message limit for this call. Zero does no work.
 *
 * @return -1 if group is NULL, otherwise 0 regardless of messages delivered.
 *
 * @note Use one non-reentrant dispatcher per group. If scanning and dispatch
 *       can overlap, see the requirements in simplekey_port.h.
 */
int skey_dispatch(skey_group_t *group, uint8_t max_message_count);

#ifdef __cplusplus
}
#endif

#endif
