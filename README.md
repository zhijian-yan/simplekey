<h1 align="center">SimpleKey</h1>

<p align="center"><a href="README.md">English</a> | <a href="README_zh.md">简体中文</a></p>

<p align="center"><em>Lightweight key scanning for embedded systems</em></p>

<p align="center">
<a href="LICENSE"><img alt="License" src="https://img.shields.io/badge/license-MIT-blue.svg?style=flat-square"></a>
<img alt="Language" src="https://img.shields.io/badge/language-C99-blue.svg?style=flat-square">
<img alt="Dependencies" src="https://img.shields.io/badge/dependencies-none-brightgreen.svg?style=flat-square">
<img alt="Dynamic memory" src="https://img.shields.io/badge/dynamic_memory-none-brightgreen.svg?style=flat-square">
<img alt="Platform" src="https://img.shields.io/badge/platform-bare--metal_%7C_RTOS-lightgrey.svg?style=flat-square">
</p>

## Features

* Fixed-period bitmap scanning with separate press and release thresholds
* Built-in integrator or a custom debounce function per group
* Press and release events with optional long-press and multi-click detection
* Independent key states with timing and an event callback shared within each group
* Immediate callbacks or deferred delivery through a fixed-size queue
* C99 with no OS dependency or dynamic allocation

## Usage

### Quick start

Compile [simplekey.c](simplekey.c), include [simplekey.h](simplekey.h) and implement the three `extern` functions below. The example scans two active-low buttons every 10 ms and reports the click count for each pin.

```c
#include "simplekey.h"

enum { KEY_COUNT = 2 };
static int pins[KEY_COUNT] = {1, 2};
static skey_t keys[KEY_COUNT];
static skey_group_t group;
static skey_message_t queue_buffer[16];

extern void wait_for_10ms_tick(void);
extern int gpio_get_level(int pin);
extern void handle_clicks(int pin, uint8_t count);

static void key_event_cb(uint8_t events, uint8_t press_count, void *user_data) {
    if (events & SKEY_EVENT_MULTI_PRESS_GAP_TIMEOUT)
        handle_clicks(*(const int *)user_data, press_count);
}

int main(void) {
    const skey_group_config_t config = {
        .keys = keys,
        .event_cb = key_event_cb,
        .callback_mode = SKEY_CALLBACK_MODE_DEFERRED,
        .queue_buffer = queue_buffer,
        .queue_size = sizeof queue_buffer / sizeof queue_buffer[0],
        .key_count = KEY_COUNT,
        .enable_gesture = 1,
        .press_debounce_ticks = 1,
        .release_debounce_ticks = 1,
        .long_press_threshold_ticks = 100,
        .multi_press_hold_timeout_ticks = 30,
        .multi_press_gap_timeout_ticks = 30,
    };

    for (int i = 0; i < KEY_COUNT; ++i) {
        if (skey_init_key(&keys[i], &pins[i]) != 0)
            return -1;
    }
    if (skey_init_group(&group, &config) != 0)
        return -1;

    for (;;) {
        wait_for_10ms_tick();
        uint8_t bitmap[SKEY_BITMAP_SIZE(KEY_COUNT)] = {0};
        for (int i = 0; i < KEY_COUNT; ++i) {
            if (gpio_get_level(pins[i]) == 0)
                bitmap[i >> 3] |= (uint8_t)(1U << (i & 7));
        }
        if (skey_scan(&group, bitmap) != 0)
            return -1;
        skey_dispatch(&group, 8);
    }
}
```

### Key bitmap

`skey_init_group()` stores the key array pointer and key count. Keep the array valid while the group uses it. Call `skey_scan(&group, bitmap)` every scan period with the current state of all keys, even when nothing has changed.

* Provide at least `SKEY_BITMAP_SIZE(key_count)` bytes, least significant bit first in each byte. Set a bit for a pressed key and clear it for a released key.
* `keys[i]` maps to bit `i & 7` of `bitmap[i >> 3]`. For example, `{0x81, 0x01}` marks keys 0, 7 and 8 as pressed. Unused high bits in the last byte are ignored.
* Keep the bitmap unchanged during the scan. You can reuse it as soon as `skey_scan()` returns, even if events are still queued.

### Debounce

One tick is one scan period. Omit `debounce` or set it to `NULL` to use the built-in integrator. Each key has its own counter. A released key uses `press_debounce_ticks` and a pressed key uses `release_debounce_ticks`.

* When a sample matches the confirmed state, the counter decreases by one, down to zero.
* When it differs, the filter checks the counter first. If it has reached the threshold, the filter confirms the change and clears the counter. Otherwise it adds one.

Starting from a count of zero with threshold `N`, a steady change takes `N + 1` samples to confirm. With the example threshold of 1, the second sample confirms the change 10 ms after the first. A threshold of 0 confirms immediately.

#### Custom filter

Define a function before `main` and add `.debounce = consecutive,` to the configuration to require consecutive samples. With a press threshold of 3 and input `1101111` from idle, the integrator confirms on sample 6. This filter resets the count on the intervening zero and confirms on sample 7.

```c
static skey_debounce_result_t consecutive(skey_tick_t *state, uint8_t confirmed,
                                          uint8_t raw, skey_tick_t threshold) {
    if (raw == confirmed) {
        *state = 0;
        return SKEY_DEBOUNCE_KEEP;
    }
    if (*state < threshold) {
        ++*state;
        return SKEY_DEBOUNCE_PENDING;
    }
    *state = 0;
    return SKEY_DEBOUNCE_FLIP;
}
```

`skey_scan()` calls the group's `skey_debounce_fn_t` filter synchronously, even in deferred mode. The filter returns a `skey_debounce_result_t` for each sample it processes.

* `state` points to the key's `debounce_state`. It starts at zero and only the filter updates it. This example uses it as a counter.
* `confirmed` is the last confirmed bit and `raw` is the current bitmap bit.
* `threshold` is the press threshold when `confirmed == 0` and the release threshold otherwise.

| Filter result | Effect on this scan |
| --- | --- |
| `SKEY_DEBOUNCE_PENDING` | Keep the confirmed state. Active gesture timers advance but checks wait. |
| `SKEY_DEBOUNCE_KEEP` | Keep the confirmed state and check gestures using all elapsed ticks, including those spent pending. |
| `SKEY_DEBOUNCE_FLIP` | Confirm a press or release. Start timing the new state at tick 1 and check enabled gestures immediately. |

While a key is idle, the scanner bypasses the filter for `raw == 0` and passes the first 1 to it immediately. A released key with no active gestures returns to idle when `raw == 0`, the result is `SKEY_DEBOUNCE_KEEP` or `SKEY_DEBOUNCE_FLIP`, and `*state == 0`. Keep `*state` nonzero while the filter needs more samples, for example during a lockout after release.

### Events and timing

Set `.enable_gesture = 1` to enable long presses and click sequences. If the field is zero or omitted, only press and release events fire, each with `press_count = 1`. Reinitialize each key with `skey_init_key()` before changing its filter or gesture mode. Reinitializing the group alone preserves key state.

Keys are processed in increasing array index order. The `event_cb` callback has type `skey_event_cb_t`. Test `events` with `&` because one callback can carry several events for the same key.

| Event | Trigger with the example settings |
| --- | --- |
| `SKEY_EVENT_PRESS` | Confirmed press. `press_count` starts at 1 per sequence and increments up to 255 |
| `SKEY_EVENT_RELEASE` | Confirmed release |
| `SKEY_EVENT_LONG_PRESS_START` | Held for 1 s after a confirmed press, once per press |
| `SKEY_EVENT_LONG_PRESS_END` | Confirmed release after a long press, together with `SKEY_EVENT_RELEASE` |
| `SKEY_EVENT_MULTI_PRESS_HOLD_TIMEOUT` | Held for 300 ms after a confirmed press |
| `SKEY_EVENT_MULTI_PRESS_GAP_TIMEOUT` | Still released 300 ms after a confirmed release during an active sequence |

**The first timeout ends the sequence.** Releases and timeouts preserve `press_count`. The next sequence starts at 1. The example reports clicks only on a gap timeout. Long-press detection continues after a hold timeout.

The gesture timer (`gesture_ticks`) counts the confirmation scan as tick 1. With steady input, a gesture threshold of `N` fires `N` scans later. A threshold of 0 fires on confirmation. `SKEY_MAX_TICK` disables the corresponding gesture check. The built-in debounce filter can still confirm a change at that threshold.

### Callbacks and queues

* `SKEY_CALLBACK_MODE_IMMEDIATE` runs `event_cb` in `skey_scan()`. No queue or dispatcher is needed.
* `SKEY_CALLBACK_MODE_DEFERRED` queues events, `press_count` and `user_data`. Call `skey_dispatch(&group, n)` to deliver up to `n` messages in FIFO order.

In deferred mode, set `queue_size` to a power of two from 2 to 256. One slot stays free. A full queue drops new messages. `skey_scan()` returns the number dropped or -1 for a null argument. Keep the buffer and user data valid throughout scanning and dispatch.

## Porting

The default hooks in [simplekey_port.h](simplekey_port.h) suffice for serial scanning and dispatch. Use one non-reentrant scanner and one non-reentrant dispatcher per group.

Concurrent access requires atomic index operations, compiler and hardware ordering, and shared memory visibility. Use `-DSKEY_PORT_HEADER='"my_port.h"'` for both library and application builds to supply custom hooks.

On CMSIS targets with atomic index access and coherent memory, use the following if `__DMB()` provides the required ordering.

```c
#include "cmsis_compiler.h"

#define SKEY_ACQUIRE() __DMB()
#define SKEY_RELEASE() __DMB()
```
