// SPDX-License-Identifier: MIT
// Copyright (c) 2025-2026 Zhijian Yan

#include "simplekey.h"
#include <string.h>

#define skey_check_param(param) \
    do {                        \
        if ((param) == 0)       \
            return -1;          \
    } while (0)

#define skey_is_pow2(param)         (!(param == 0 || param & (param - 1)))

// state: 0..2 bits
#define SKEY_STATE_IDLE             0
#define SKEY_STATE_PRESS_DEBOUNCE   1
#define SKEY_STATE_PRESSED          2
#define SKEY_STATE_RELEASE_DEBOUNCE 3
#define SKEY_STATE_RELEASED         4
#define SKEY_STATE_SHIFT            0
#define SKEY_STATE_MASK             0x07U

// flag: 3..4 bits
#define SKEY_FLAG_LONG_PRESSED      0
#define SKEY_FLAG_MULTI_PRESSED     1
#define SKEY_FLAG_SHIFT             3

#define skey_state_get(shift, mask) ((uint8_t)((key->state & mask) >> shift))
#define skey_state_set(shift, mask, value) \
    (key->state = (uint8_t)((key->state & ~mask) | (value << shift)))

#define skey_flag_get(shift, flag) \
    ((uint8_t)(key->state & (1U << (flag + shift))))
#define skey_flag_set(shift, flag) \
    (key->state |= (uint8_t)(1U << (flag + shift)))
#define skey_flag_reset(shift, flag) \
    (key->state &= (uint8_t)~(1U << (flag + shift)))

#define skey_event_set(events, value) (events |= value)
#define skey_event_get(events, value) ((events) & value)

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

static uint8_t skey_scan_signal(skey_t *key, const skey_group_t *group,
                                uint8_t pressed) {
    uint8_t events = 0;
    for (;;) {
        switch (skey_state_get(SKEY_STATE_SHIFT, SKEY_STATE_MASK)) {
            case SKEY_STATE_IDLE:
                if (pressed != 0) {
                    key->debounce_ticks = 0;
                    skey_state_set(SKEY_STATE_SHIFT, SKEY_STATE_MASK,
                                   SKEY_STATE_PRESS_DEBOUNCE);
                    continue;
                }
                break;
            case SKEY_STATE_PRESS_DEBOUNCE:
                if (key->debounce_ticks >= group->press_debounce_ticks) {
                    if (pressed != 0) {
                        key->ticks = 0;
                        skey_state_set(SKEY_STATE_SHIFT, SKEY_STATE_MASK,
                                       SKEY_STATE_PRESSED);
                        skey_event_set(events, SKEY_EVENT_PRESS);
                        continue;
                    } else {
                        skey_state_set(SKEY_STATE_SHIFT, SKEY_STATE_MASK,
                                       SKEY_STATE_RELEASED);
                        if (key->ticks < SKEY_MAX_TICK) {
                            if (key->ticks + 1 >=
                                SKEY_MAX_TICK - key->debounce_ticks)
                                key->ticks = SKEY_MAX_TICK;
                            else
                                key->ticks +=
                                    (skey_tick_t)(key->debounce_ticks + 1);
                        }
                    }
                } else
                    key->debounce_ticks += 1;
                break;
            case SKEY_STATE_PRESSED:
                if (pressed == 0) {
                    key->debounce_ticks = 0;
                    skey_state_set(SKEY_STATE_SHIFT, SKEY_STATE_MASK,
                                   SKEY_STATE_RELEASE_DEBOUNCE);
                    continue;
                }
                if (key->ticks < SKEY_MAX_TICK)
                    key->ticks += 1;
                break;
            case SKEY_STATE_RELEASE_DEBOUNCE:
                if (key->debounce_ticks >= group->release_debounce_ticks) {
                    if (pressed == 0) {
                        key->ticks = 0;
                        skey_state_set(SKEY_STATE_SHIFT, SKEY_STATE_MASK,
                                       SKEY_STATE_RELEASED);
                        skey_event_set(events, SKEY_EVENT_RELEASE);
                        continue;
                    } else {
                        skey_state_set(SKEY_STATE_SHIFT, SKEY_STATE_MASK,
                                       SKEY_STATE_PRESSED);
                        if (key->ticks < SKEY_MAX_TICK) {
                            if (key->ticks + 1 >=
                                SKEY_MAX_TICK - key->debounce_ticks)
                                key->ticks = SKEY_MAX_TICK;
                            else
                                key->ticks +=
                                    (skey_tick_t)(key->debounce_ticks + 1);
                        }
                    }
                } else
                    key->debounce_ticks += 1;
                break;
            case SKEY_STATE_RELEASED:
                if (pressed != 0) {
                    key->debounce_ticks = 0;
                    skey_state_set(SKEY_STATE_SHIFT, SKEY_STATE_MASK,
                                   SKEY_STATE_PRESS_DEBOUNCE);
                    continue;
                }
                if (key->ticks < SKEY_MAX_TICK)
                    key->ticks += 1;
        }
        break;
    }
    return events;
}

static uint8_t skey_gesture_process(skey_t *key, const skey_group_t *group,
                                    uint8_t pressed) {
    uint8_t events = skey_scan_signal(key, group, pressed);
    switch (skey_state_get(SKEY_STATE_SHIFT, SKEY_STATE_MASK)) {
        case SKEY_STATE_PRESSED:
            // long press
            if (!skey_flag_get(SKEY_FLAG_SHIFT, SKEY_FLAG_LONG_PRESSED)) {
                if (key->ticks > group->long_press_expired_ticks) {
                    skey_flag_set(SKEY_FLAG_SHIFT, SKEY_FLAG_LONG_PRESSED);
                    skey_event_set(events, SKEY_EVENT_LONG_PRESS);
                }
            }
            // multi press
            if (skey_event_get(events, SKEY_EVENT_PRESS)) {
                if (skey_flag_get(SKEY_FLAG_SHIFT, SKEY_FLAG_MULTI_PRESSED)) {
                    if (key->press_count < SKEY_MAX_COUNT)
                        key->press_count += 1;
                } else {
                    key->press_count = 1;
                    skey_flag_set(SKEY_FLAG_SHIFT, SKEY_FLAG_MULTI_PRESSED);
                }
            }
            if (skey_flag_get(SKEY_FLAG_SHIFT, SKEY_FLAG_MULTI_PRESSED)) {
                if (key->ticks > group->multi_press_timeout_ticks) {
                    skey_flag_reset(SKEY_FLAG_SHIFT, SKEY_FLAG_MULTI_PRESSED);
                    skey_event_set(events, SKEY_EVENT_MULTI_PRESS_TIMEOUT);
                }
            }
            break;
        case SKEY_STATE_RELEASED:
            // long press
            if (skey_flag_get(SKEY_FLAG_SHIFT, SKEY_FLAG_LONG_PRESSED)) {
                skey_flag_reset(SKEY_FLAG_SHIFT, SKEY_FLAG_LONG_PRESSED);
                skey_event_set(events, SKEY_EVENT_LONG_RELEASE);
            }
            // multi press
            if (skey_flag_get(SKEY_FLAG_SHIFT, SKEY_FLAG_MULTI_PRESSED)) {
                if (key->ticks > group->multi_release_timeout_ticks) {
                    skey_flag_reset(SKEY_FLAG_SHIFT, SKEY_FLAG_MULTI_PRESSED);
                    skey_event_set(events, SKEY_EVENT_MULTI_RELEASE_TIMEOUT);
                }
            } else
                skey_state_set(SKEY_STATE_SHIFT, SKEY_STATE_MASK,
                               SKEY_STATE_IDLE);
            break;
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
    skey_check_param(config->read_cb);
    skey_check_param(config->event_cb);
    skey_check_param(config->callback_mode == SKEY_CALLBACK_MODE_IMMEDIATE ||
                     config->callback_mode == SKEY_CALLBACK_MODE_DEFERRED);
    memset(group, 0, sizeof(skey_group_t));
    if (config->callback_mode == SKEY_CALLBACK_MODE_DEFERRED) {
        skey_check_param(config->queue_buffer);
        skey_check_param(skey_queue_size_valid(config->queue_size));
        group->queue.buffer = config->queue_buffer;
        group->queue.capacity = (uint8_t)(config->queue_size - 1);
    }
    group->read_cb = config->read_cb;
    group->event_cb = config->event_cb;
    group->callback_mode = config->callback_mode;
    group->press_debounce_ticks = config->press_debounce_ticks;
    group->release_debounce_ticks = config->release_debounce_ticks;
    group->long_press_expired_ticks = config->long_press_expired_ticks;
    group->multi_press_timeout_ticks = config->multi_press_timeout_ticks;
    group->multi_release_timeout_ticks = config->multi_release_timeout_ticks;
    return 0;
}

int skey_scan(skey_t keys[], uint8_t key_count, skey_group_t *group) {
    skey_check_param(keys);
    skey_check_param(group);
    int ret = 0;
    for (uint8_t i = 0; i < key_count; ++i) {
        skey_t *key = &keys[i];
        uint8_t pressed = group->read_cb(key->user_data);
        uint8_t events = skey_gesture_process(key, group, pressed);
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

int skey_dispatch(uint8_t max_event_count, skey_group_t *group) {
    skey_check_param(group);
    skey_message_t message;
    while (max_event_count > 0 &&
           !skey_queue_receive(&group->queue, &message)) {
        max_event_count -= 1;
        group->event_cb(message.events, message.press_count, message.user_data);
    }
    return 0;
}
