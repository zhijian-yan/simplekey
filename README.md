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

* Fixed-period bitmap scanning with separate press and release debounce times
* Press, release and long-press events with a count for single, double and multiple clicks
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
        .key_count = KEY_COUNT,
        .event_cb = key_event_cb,
        .callback_mode = SKEY_CALLBACK_MODE_DEFERRED,
        .queue_buffer = queue_buffer,
        .queue_size = sizeof queue_buffer / sizeof queue_buffer[0],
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

### Events and timing

Keys are processed in increasing array index order. Test `events` with `&` because one callback can carry several events for the same key.

| Event | Trigger with the example settings |
| --- | --- |
| `SKEY_EVENT_PRESS` | Confirmed press. `press_count` starts at 1 per sequence and increments up to 255 |
| `SKEY_EVENT_RELEASE` | Confirmed release |
| `SKEY_EVENT_LONG_PRESS_START` | Held for 1 s after a confirmed press, once per press |
| `SKEY_EVENT_LONG_PRESS_END` | Confirmed release after a long press, together with `SKEY_EVENT_RELEASE` |
| `SKEY_EVENT_MULTI_PRESS_HOLD_TIMEOUT` | Held for 300 ms after a confirmed press |
| `SKEY_EVENT_MULTI_PRESS_GAP_TIMEOUT` | Still released 300 ms after a confirmed release during an active sequence |

**The first timeout ends the sequence.** The example uses `press_count` to report clicks only on a gap timeout. Long-press detection continues even after a hold timeout.

One tick is one scan period. Debounce rechecks the input N periods after the first changed sample (10 ms here). Further changes do not restart the window. A zero delay confirms the change immediately.

Long presses and timeouts count from confirmation. A threshold of 0 triggers on confirmation. `SKEY_MAX_TICK` disables that threshold.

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
