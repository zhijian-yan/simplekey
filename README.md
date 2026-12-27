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

* Fixed-period scanning driven by the application, with independent state for each key
* Shared callbacks, timing settings and an optional event queue per group
* Separate press and release debounce intervals, with zero for immediate confirmation
* Press, release, long press, long release and multi-press timeouts while pressed or released
* A press count with each message for recognizing single, double and multiple clicks
* Immediate callbacks or deferred delivery, with each scan reporting messages dropped due to a full queue
* C99 with no OS dependency or dynamic allocation

## Usage

### Quick start

Compile [simplekey.c](simplekey.c) and include [simplekey.h](simplekey.h). This loop scans two active-low buttons every 10 ms, then dispatches their messages. Both calls run in one context, so the default port hooks suffice.

Provide three application functions. `wait_for_10ms_tick()` waits for the next fixed 10 ms tick, `gpio_get_level()` reads a pin, and `handle_clicks()` handles each completed click count for that pin. The example treats any dropped message as an error.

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

static uint8_t key_read_cb(void *user_data) {
    int pin = *(const int *)user_data;
    return gpio_get_level(pin) == 0;
}

static void key_event_cb(uint8_t events, uint8_t press_count, void *user_data) {
    if (events & SKEY_EVENT_MULTI_RELEASE_TIMEOUT)
        handle_clicks(*(const int *)user_data, press_count);
}

int main(void) {
    const skey_group_config_t config = {
        .read_cb = key_read_cb,
        .event_cb = key_event_cb,
        .callback_mode = SKEY_CALLBACK_MODE_DEFERRED,
        .queue_buffer = queue_buffer,
        .queue_size = sizeof queue_buffer / sizeof queue_buffer[0],
        .press_debounce_ticks = 1,
        .release_debounce_ticks = 1,
        .long_press_expired_ticks = 100,
        .multi_press_timeout_ticks = 30,
        .multi_release_timeout_ticks = 30,
    };

    for (int i = 0; i < KEY_COUNT; ++i) {
        if (skey_init_key(&keys[i], &pins[i]) != 0)
            return -1;
    }
    if (skey_init_group(&group, &config) != 0)
        return -1;

    for (;;) {
        wait_for_10ms_tick();
        if (skey_scan(keys, KEY_COUNT, &group) != 0)
            return -1;
        skey_dispatch(8, &group);
    }
}
```

`skey_scan()` calls `read_cb` once per key in increasing array index order. Return nonzero throughout a press and zero while released. The scanner samples idle keys too. If an idle key is still released, the scanner moves on to the next key.

A key with no events produces no callback or queued message. All flags raised for one key in a scan share one immediate callback or one deferred message. For example, a confirmed release after a long press sets both `SKEY_EVENT_RELEASE` and `SKEY_EVENT_LONG_RELEASE` in `events`. Test each bit with `&`.

### Recognizing clicks and long presses

Each confirmed press raises `SKEY_EVENT_PRESS`. The first sets `press_count` to 1. Further presses in the same sequence increment it up to `SKEY_MAX_COUNT` (255). **The first of the two multi-press timeouts to fire ends the sequence.** The count persists until the first confirmed press of the next sequence.

| Action with the example settings | Result |
| --- | --- |
| Tap once and stay released for 300 ms after confirmation | Dispatching the release timeout calls `handle_clicks(pin, 1)` for a single click |
| Tap twice, confirming the second press before the first release times out | The sequence times out 300 ms after the second confirmed release. Dispatch calls `handle_clicks(pin, 2)` for a double click |
| Hold for 300 ms after the confirmed press | `SKEY_EVENT_MULTI_PRESS_TIMEOUT` ends the sequence. Releasing the key later cannot generate `SKEY_EVENT_MULTI_RELEASE_TIMEOUT` for that sequence |
| Keep holding until 1 s after the confirmed press | `SKEY_EVENT_LONG_PRESS` fires once. The next confirmed release also raises `SKEY_EVENT_LONG_RELEASE` |

Long-press detection runs independently. A long press leaves the sequence open if neither timeout has fired. For example, setting the pressed timeout above the long-press threshold can allow a release timeout after a long press.

### Timing and debounce

One tick is one scan period. This table assumes a steady signal and a fixed 10 ms scan period. A physical edge can take up to one additional scan period to be sampled.

| Setting | Example | When it takes effect |
| --- | ---: | --- |
| `press_debounce_ticks` | 1 | Confirm a press if still pressed 10 ms after the first pressed sample |
| `release_debounce_ticks` | 1 | Confirm a release if still released 10 ms after the first released sample |
| `long_press_expired_ticks` | 100 | Report a long press 1 s after the confirmed press |
| `multi_press_timeout_ticks` | 30 | End an open sequence 300 ms after the confirmed press |
| `multi_release_timeout_ticks` | 30 | End an open sequence 300 ms after the confirmed release |

**Debounce** rechecks the input N scan periods after the first changed sample. Intermediate changes do not restart the window. Zero confirms the edge on the first sample. Gesture checks pause during debounce.

If the input has reverted at the recheck, the scanner reports no edge. It credits all N + 1 scans, from the first changed sample through the recheck, to the previous state, up to `SKEY_MAX_TICK`. For example, suppose `release_debounce_ticks = 2` and the key has been pressed for 10 ticks when the first released sample arrives. If the key reads pressed again two periods later, `ticks` advances from 10 to 13. A long press or timeout can fire on that same scan if the counter has exceeded its threshold.

**Long presses and both timeouts** use `ticks > N`. The confirmation scan already counts as tick 1, so zero can fire on confirmation and N fires N periods later if the state persists. The counter saturates at `SKEY_MAX_TICK`, the maximum of `skey_tick_t` (default `uint16_t`). Setting any of these three thresholds to that maximum disables the corresponding check. Debounce uses `>=` and still completes at the maximum.

### Configuration and queues

Use a C99 designated initializer for `skey_group_config_t` to zero omitted fields. The library supplies no timing defaults. Both `read_cb` and `event_cb` are required. Only the following two values of `callback_mode` are valid. Omitting the field selects deferred delivery (zero).

* `SKEY_CALLBACK_MODE_IMMEDIATE` calls `event_cb` before reading the next key. Skip `skey_dispatch()`. Initialization ignores `queue_buffer` and `queue_size`, so you can omit both fields.
* `SKEY_CALLBACK_MODE_DEFERRED` queues the flags, count and `user_data` pointer together. Supply `queue_buffer` and set `queue_size` to a power of two from 2 through 256, measured in `skey_message_t` elements. One slot stays free, so 16 elements hold 15 messages. A full queue drops the new message and the key state still advances.

`skey_init_group()` validates the configuration first. Successful reinitialization replaces the settings and discards pending messages. If validation fails, the previous settings and queued messages remain intact. Initializing a group leaves individual key states unchanged.

The configuration object may go out of scope after initialization. In deferred mode, give the group its own buffer and keep it valid while the group uses it. Keep any object referenced by `user_data` alive through the last scan and deferred callback that use it.

### Return values

| Function | Return value |
| --- | --- |
| `skey_init_key` | 0 on success, -1 for a null `key`. `user_data` may be null |
| `skey_init_group` | 0 on success, -1 for a null group, configuration or callback, an invalid callback mode or invalid queue settings in deferred mode |
| `skey_scan` | Messages dropped by this call, always 0 on success in immediate mode. -1 for a null `keys` or `group` |
| `skey_dispatch` | Delivers up to `max_event_count` messages in FIFO order. Zero requests none. Returns -1 for a null `group` and 0 otherwise |

## Porting

### Concurrency

Use a single scanner and a single dispatcher per group. Neither may reenter itself. Give independent groups separate keys and buffers. Avoid accessing internal key state from another context during a scan. Deferred callbacks receive the flags and press count captured when the message was queued.

If an interrupt scans and the main loop dispatches, finish initialization before enabling the interrupt. Ensure `read_cb` and any immediate callback can run in that interrupt.

### Platform hooks

The two hooks in [simplekey_port.h](simplekey_port.h) default to no-ops. To use your own header, compile the library and application with `-DSKEY_PORT_HEADER='"my_port.h"'`.

| Hook | Producer in `skey_scan` | Consumer in `skey_dispatch` |
| --- | --- | --- |
| `SKEY_ACQUIRE()` | Check for space before writing a slot | Check for a message before reading a slot |
| `SKEY_RELEASE()` | Finish writing before advancing the write index | Finish copying before advancing the read index to free the slot |

If scanning and dispatch can overlap, even on one core, verify that the platform provides atomic index access, compiler and hardware ordering, and visibility of shared data. `volatile` alone cannot synchronize threads. Serialize access externally if these guarantees are unavailable.

### CMSIS example

For a CMSIS target with atomic index access and coherent memory, the following hooks apply if `__DMB()` provides the required compiler and hardware ordering. Non-coherent caches require non-cacheable shared storage or explicit cache maintenance.

```c
#include "cmsis_compiler.h"

#define SKEY_ACQUIRE() __DMB()
#define SKEY_RELEASE() __DMB()
```
