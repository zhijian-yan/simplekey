// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

#include "simplekey.h"
#include <string.h>

#define skey_check_param(param) \
    do {                        \
        if ((param) == 0)       \
            return -1;          \
    } while (0)

// state: 0..2 bits
#define SKEY_STATE_MASK              0x07U
#define SKEY_STATE_IDLE              0
#define SKEY_STATE_PRESS_DEBOUNCE    1
#define SKEY_STATE_PRESSED           2
#define SKEY_STATE_RELEASE_DEBOUNCE  3
#define SKEY_STATE_RELEASED          4

// flag: 3..4 bits
#define SKEY_FLAG_SHIFT              3
#define SKEY_FLAG_LONG_PRESS_ACTIVE  (1U << (SKEY_FLAG_SHIFT))
#define SKEY_FLAG_MULTI_PRESS_ACTIVE (1U << (SKEY_FLAG_SHIFT + 1))

#define skey_state_get(param, mask)  ((uint8_t)((param) & (mask)))
#define skey_state_set(param, mask, state) \
    ((param) = (uint8_t)(((param) & ~(mask)) | (state)))

#define skey_flag_get(param, flag)   ((uint8_t)((param) & (flag)))
#define skey_flag_set(param, flag)   ((param) |= (uint8_t)(flag))
#define skey_flag_reset(param, flag) ((param) &= (uint8_t)~(flag))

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

static inline skey_tick_t skey_restore_ticks(skey_tick_t ticks,
                                             skey_tick_t debounce_ticks) {
    if (debounce_ticks >= SKEY_MAX_TICK - ticks)
        return SKEY_MAX_TICK;
    return (skey_tick_t)(ticks + debounce_ticks + 1);
}

static uint8_t skey_update_state(skey_t *key, const skey_group_t *group,
                                 uint8_t pressed) {
    uint8_t events = 0;
    uint8_t state = key->state;
    skey_tick_t ticks = key->ticks;
    for (;;) {
        switch (skey_state_get(state, SKEY_STATE_MASK)) {
            case SKEY_STATE_IDLE:
                if (pressed != 0) {
                    key->debounce_ticks = 0;
                    skey_state_set(state, SKEY_STATE_MASK,
                                   SKEY_STATE_PRESS_DEBOUNCE);
                    continue;
                }
                break;
            case SKEY_STATE_PRESS_DEBOUNCE:
                if (key->debounce_ticks >= group->press_debounce_ticks) {
                    if (pressed != 0) {
                        ticks = 0;
                        skey_state_set(state, SKEY_STATE_MASK,
                                       SKEY_STATE_PRESSED);
                        skey_event_set(events, SKEY_EVENT_PRESS);
                        continue;
                    } else {
                        skey_state_set(state, SKEY_STATE_MASK,
                                       SKEY_STATE_RELEASED);
                        ticks = skey_restore_ticks(ticks, key->debounce_ticks);
                    }
                } else
                    key->debounce_ticks += 1;
                break;
            case SKEY_STATE_PRESSED:
                if (pressed == 0) {
                    key->debounce_ticks = 0;
                    skey_state_set(state, SKEY_STATE_MASK,
                                   SKEY_STATE_RELEASE_DEBOUNCE);
                    continue;
                }
                if (ticks < SKEY_MAX_TICK)
                    ticks += 1;
                break;
            case SKEY_STATE_RELEASE_DEBOUNCE:
                if (key->debounce_ticks >= group->release_debounce_ticks) {
                    if (pressed == 0) {
                        ticks = 0;
                        skey_state_set(state, SKEY_STATE_MASK,
                                       SKEY_STATE_RELEASED);
                        skey_event_set(events, SKEY_EVENT_RELEASE);
                        continue;
                    } else {
                        skey_state_set(state, SKEY_STATE_MASK,
                                       SKEY_STATE_PRESSED);
                        ticks = skey_restore_ticks(ticks, key->debounce_ticks);
                    }
                } else
                    key->debounce_ticks += 1;
                break;
            case SKEY_STATE_RELEASED:
                if (pressed != 0) {
                    key->debounce_ticks = 0;
                    skey_state_set(state, SKEY_STATE_MASK,
                                   SKEY_STATE_PRESS_DEBOUNCE);
                    continue;
                }
                if (ticks < SKEY_MAX_TICK)
                    ticks += 1;
        }
        break;
    }
    key->state = state;
    key->ticks = ticks;
    return events;
}

static uint8_t skey_process_gesture(skey_t *key, const skey_group_t *group,
                                    uint8_t pressed) {
    uint8_t events = skey_update_state(key, group, pressed);
    uint8_t state = key->state;
    switch (skey_state_get(state, SKEY_STATE_MASK)) {
        case SKEY_STATE_PRESSED:
            // long press
            if (!skey_flag_get(state, SKEY_FLAG_LONG_PRESS_ACTIVE)) {
                if (key->ticks > group->long_press_threshold_ticks) {
                    skey_flag_set(state, SKEY_FLAG_LONG_PRESS_ACTIVE);
                    skey_event_set(events, SKEY_EVENT_LONG_PRESS_START);
                }
            }
            // multi press
            if (skey_event_get(events, SKEY_EVENT_PRESS)) {
                if (skey_flag_get(state, SKEY_FLAG_MULTI_PRESS_ACTIVE)) {
                    if (key->press_count < SKEY_MAX_PRESS_COUNT)
                        key->press_count += 1;
                } else {
                    key->press_count = 1;
                    skey_flag_set(state, SKEY_FLAG_MULTI_PRESS_ACTIVE);
                }
            }
            if (skey_flag_get(state, SKEY_FLAG_MULTI_PRESS_ACTIVE)) {
                if (key->ticks > group->multi_press_hold_timeout_ticks) {
                    skey_flag_reset(state, SKEY_FLAG_MULTI_PRESS_ACTIVE);
                    skey_event_set(events, SKEY_EVENT_MULTI_PRESS_HOLD_TIMEOUT);
                }
            }
            break;
        case SKEY_STATE_RELEASED:
            // long press
            if (skey_flag_get(state, SKEY_FLAG_LONG_PRESS_ACTIVE)) {
                skey_flag_reset(state, SKEY_FLAG_LONG_PRESS_ACTIVE);
                skey_event_set(events, SKEY_EVENT_LONG_PRESS_END);
            }
            // multi press
            if (skey_flag_get(state, SKEY_FLAG_MULTI_PRESS_ACTIVE)) {
                if (key->ticks > group->multi_press_gap_timeout_ticks) {
                    skey_flag_reset(state, SKEY_FLAG_MULTI_PRESS_ACTIVE);
                    skey_event_set(events, SKEY_EVENT_MULTI_PRESS_GAP_TIMEOUT);
                }
            } else
                skey_state_set(state, SKEY_STATE_MASK, SKEY_STATE_IDLE);
            break;
    }
    key->state = state;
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
    int ret = 0;
    uint8_t key_count = group->key_count;
    for (uint8_t i = 0; i < key_count; ++i) {
        skey_t *key = &group->keys[i];
        uint8_t pressed = (key_bitmap[i >> 3] >> (i & 7)) & 1U;
        if (pressed == 0 &&
            skey_state_get(key->state, SKEY_STATE_MASK) == SKEY_STATE_IDLE)
            continue;
        uint8_t events = skey_process_gesture(key, group, pressed);
        if (events == 0)
            continue;
        if (group->callback_mode == SKEY_CALLBACK_MODE_IMMEDIATE) {
            group->event_cb(events, key->press_count, key->user_data);
        } else {
            skey_message_t message;
            message.events = events;
            message.press_count = key->press_count;
            message.user_data = key->user_data;
            ret += skey_queue_send(&group->queue, &message);
        }
    }
    return ret;
}

int skey_dispatch(uint8_t max_message_count, skey_group_t *group) {
    skey_check_param(group);
    skey_message_t message;
    while (max_message_count > 0 &&
           !skey_queue_receive(&group->queue, &message)) {
        max_message_count -= 1;
        group->event_cb(message.events, message.press_count, message.user_data);
    }
    return 0;
}
