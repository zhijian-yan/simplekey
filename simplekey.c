// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

#include "simplekey.h"
#include <string.h>

#define skey_check_param(param) \
    do {                        \
        if ((param) == 0)       \
            return -1;          \
    } while (0)

// state bits 0..1
#define SKEY_STATE_MASK              0x03U
#define SKEY_STATE_IDLE              0
#define SKEY_STATE_PRESSED           1
#define SKEY_STATE_RELEASED          2

// flag bits 2..3
#define SKEY_FLAG_SHIFT              2
#define SKEY_FLAG_LONG_PRESS_ACTIVE  (1U << (SKEY_FLAG_SHIFT))
#define SKEY_FLAG_MULTI_PRESS_ACTIVE (1U << (SKEY_FLAG_SHIFT + 1))

#define skey_state_get(param, mask)  ((uint8_t)((param) & (mask)))
#define skey_state_set(param, mask, state) \
    ((param) = (uint8_t)(((param) & ~(mask)) | (state)))

#define skey_flag_get(param, flag)   ((uint8_t)((param) & (flag)))
#define skey_flag_set(param, flag)   ((param) |= (uint8_t)(flag))
#define skey_flag_clear(param, flag) ((param) &= (uint8_t)~(flag))

#define skey_event_set(param, event) ((param) |= (event))
#define skey_event_get(param, event) ((param) & (event))

static inline int skey_queue_size_valid(uint16_t size) {
    return size >= SKEY_MIN_QUEUE_SIZE && size <= SKEY_MAX_QUEUE_SIZE &&
           (size & (size - 1)) == 0;
}

static int skey_queue_send(skey_queue_t *queue, const skey_message_t *message) {
    uint8_t w = queue->write_index;
    uint8_t next = (w + 1) & queue->capacity;
    if (next == queue->read_index)
        return 1;
    SKEY_ACQUIRE();
    queue->buffer[w] = *message;
    SKEY_RELEASE();
    queue->write_index = next;
    return 0;
}

static int skey_queue_receive(skey_queue_t *queue, skey_message_t *message) {
    uint8_t r = queue->read_index;
    if (r == queue->write_index)
        return 1;
    SKEY_ACQUIRE();
    *message = queue->buffer[r];
    SKEY_RELEASE();
    queue->read_index = (r + 1) & queue->capacity;
    return 0;
}

static void skey_process_gesture(const skey_group_t *group, skey_t *key,
                                 uint8_t *sample_events) {
    uint8_t events = *sample_events;
    uint8_t status = key->status;
    const skey_tick_t gesture_ticks = key->gesture_ticks;
    switch (skey_state_get(status, SKEY_STATE_MASK)) {
        case SKEY_STATE_PRESSED:
            // long press
            if (!skey_flag_get(status, SKEY_FLAG_LONG_PRESS_ACTIVE)) {
                if (gesture_ticks > group->long_press_threshold_ticks) {
                    skey_flag_set(status, SKEY_FLAG_LONG_PRESS_ACTIVE);
                    skey_event_set(events, SKEY_EVENT_LONG_PRESS_START);
                }
            }
            // multi press
            if (skey_event_get(events, SKEY_EVENT_PRESS)) {
                if (skey_flag_get(status, SKEY_FLAG_MULTI_PRESS_ACTIVE)) {
                    if (key->press_count < SKEY_MAX_PRESS_COUNT)
                        ++key->press_count;
                } else {
                    key->press_count = 1;
                    skey_flag_set(status, SKEY_FLAG_MULTI_PRESS_ACTIVE);
                }
            }
            if (skey_flag_get(status, SKEY_FLAG_MULTI_PRESS_ACTIVE)) {
                if (gesture_ticks > group->multi_press_hold_timeout_ticks) {
                    skey_flag_clear(status, SKEY_FLAG_MULTI_PRESS_ACTIVE);
                    skey_event_set(events, SKEY_EVENT_MULTI_PRESS_HOLD_TIMEOUT);
                }
            }
            break;
        case SKEY_STATE_RELEASED:
            // long press
            if (skey_flag_get(status, SKEY_FLAG_LONG_PRESS_ACTIVE)) {
                skey_flag_clear(status, SKEY_FLAG_LONG_PRESS_ACTIVE);
                skey_event_set(events, SKEY_EVENT_LONG_PRESS_END);
            }
            // multi press
            if (skey_flag_get(status, SKEY_FLAG_MULTI_PRESS_ACTIVE)) {
                if (gesture_ticks > group->multi_press_gap_timeout_ticks) {
                    skey_flag_clear(status, SKEY_FLAG_MULTI_PRESS_ACTIVE);
                    skey_event_set(events, SKEY_EVENT_MULTI_PRESS_GAP_TIMEOUT);
                }
            }
            break;
        default:
            return;
    }
    key->status = status;
    *sample_events = events;
}

static inline skey_debounce_result_t
skey_debounce_integrator(skey_tick_t *state, uint8_t confirmed, uint8_t raw,
                         skey_tick_t threshold) {
    if (raw == confirmed) {
        if (*state > 0)
            --*state;
        return SKEY_DEBOUNCE_KEEP;
    }
    if (*state < threshold) {
        ++*state;
        return SKEY_DEBOUNCE_PENDING;
    }
    *state = 0;
    return SKEY_DEBOUNCE_FLIP;
}

static uint8_t skey_process_sample(const skey_group_t *group, skey_t *key,
                                   uint8_t raw) {
    // exit idle
    if (key->status == SKEY_STATE_IDLE) {
        if (raw == 0)
            return 0;
        key->status = SKEY_STATE_RELEASED;
    }

    // debounce
    uint8_t confirmed =
        skey_state_get(key->status, SKEY_STATE_MASK) == SKEY_STATE_PRESSED;
    skey_tick_t threshold =
        confirmed ? group->release_debounce_ticks : group->press_debounce_ticks;
    skey_debounce_result_t result =
        group->debounce(&key->debounce_state, confirmed, raw, threshold);

    // state transition
    uint8_t events = 0;
    if (result == SKEY_DEBOUNCE_FLIP) {
        events = confirmed ? SKEY_EVENT_RELEASE : SKEY_EVENT_PRESS;
        skey_state_set(key->status, SKEY_STATE_MASK,
                       confirmed ? SKEY_STATE_RELEASED : SKEY_STATE_PRESSED);
        key->gesture_ticks = 0;
        if (!group->enable_gesture)
            key->press_count = 1;
    }

    // process gestures
    if (group->enable_gesture && key->status != SKEY_STATE_RELEASED) {
        if (key->gesture_ticks < SKEY_MAX_TICK)
            ++key->gesture_ticks;
        if (result != SKEY_DEBOUNCE_PENDING)
            skey_process_gesture(group, key, &events);
    }

    // enter idle
    if (key->status == SKEY_STATE_RELEASED) {
        key->gesture_ticks = 0;
        if (raw == 0 && result != SKEY_DEBOUNCE_PENDING &&
            key->debounce_state == 0)
            key->status = SKEY_STATE_IDLE;
    }
    return events;
}

int skey_init_key(skey_t *key, void *user_data) {
    skey_check_param(key);
    memset(key, 0, sizeof(skey_t));
    key->user_data = user_data;
    return 0;
}

int skey_init_group(skey_group_t *group, const skey_group_config_t *config) {
    skey_check_param(group);
    skey_check_param(config);
    skey_check_param(config->keys);
    skey_check_param(config->event_cb);
    skey_check_param(config->callback_mode == SKEY_CALLBACK_MODE_IMMEDIATE ||
                     config->callback_mode == SKEY_CALLBACK_MODE_DEFERRED);
    if (config->callback_mode == SKEY_CALLBACK_MODE_DEFERRED) {
        skey_check_param(config->queue_buffer);
        skey_check_param(skey_queue_size_valid(config->queue_size));
    }
    memset(group, 0, sizeof(skey_group_t));
    if (config->callback_mode == SKEY_CALLBACK_MODE_DEFERRED) {
        group->queue.buffer = config->queue_buffer;
        group->queue.capacity = (uint8_t)(config->queue_size - 1);
    }
    group->keys = config->keys;
    group->key_count = config->key_count;
    group->enable_gesture = config->enable_gesture;
    group->debounce =
        config->debounce ? config->debounce : skey_debounce_integrator;
    group->event_cb = config->event_cb;
    group->callback_mode = config->callback_mode;
    group->press_debounce_ticks = config->press_debounce_ticks;
    group->release_debounce_ticks = config->release_debounce_ticks;
    group->long_press_threshold_ticks = config->long_press_threshold_ticks;
    group->multi_press_hold_timeout_ticks =
        config->multi_press_hold_timeout_ticks;
    group->multi_press_gap_timeout_ticks =
        config->multi_press_gap_timeout_ticks;
    return 0;
}

int skey_scan(skey_group_t *group, const uint8_t *key_bitmap) {
    skey_check_param(group);
    skey_check_param(key_bitmap);
    int dropped = 0;
    uint8_t key_count = group->key_count;
    for (uint8_t i = 0; i < key_count; ++i) {
        skey_t *key = &group->keys[i];
        uint8_t events = skey_process_sample(
            group, key, (key_bitmap[i >> 3] >> (i & 7)) & 1U);
        if (events == 0)
            continue;
        if (group->callback_mode == SKEY_CALLBACK_MODE_IMMEDIATE) {
            group->event_cb(events, key->press_count, key->user_data);
        } else {
            skey_message_t message;
            message.events = events;
            message.press_count = key->press_count;
            message.user_data = key->user_data;
            dropped += skey_queue_send(&group->queue, &message);
        }
    }
    return dropped;
}

int skey_dispatch(skey_group_t *group, uint8_t max_message_count) {
    skey_check_param(group);
    skey_message_t message;
    while (max_message_count > 0 &&
           !skey_queue_receive(&group->queue, &message)) {
        max_message_count -= 1;
        group->event_cb(message.events, message.press_count, message.user_data);
    }
    return 0;
}
