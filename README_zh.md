<h1 align="center">SimpleKey</h1>

<p align="center"><a href="README.md">English</a> | <a href="README_zh.md">简体中文</a></p>

<p align="center"><em>轻量级嵌入式按键扫描</em></p>

<p align="center">
<a href="LICENSE"><img alt="License" src="https://img.shields.io/badge/license-MIT-blue.svg?style=flat-square"></a>
<img alt="Language" src="https://img.shields.io/badge/language-C99-blue.svg?style=flat-square">
<img alt="Dependencies" src="https://img.shields.io/badge/dependencies-none-brightgreen.svg?style=flat-square">
<img alt="Dynamic memory" src="https://img.shields.io/badge/dynamic_memory-none-brightgreen.svg?style=flat-square">
<img alt="Platform" src="https://img.shields.io/badge/platform-bare--metal_%7C_RTOS-lightgrey.svg?style=flat-square">
</p>

## 特性

* 固定周期扫描按键位图，按下和释放可分别设置消抖时间
* 支持按下、释放、长按、单击、双击和多击
* 每个按键独立维护状态，同组共享时序参数和事件回调
* 支持立即回调或通过定长队列延迟分发
* 使用 C99，无需操作系统或动态内存分配

## 使用方法

### 快速上手

将 [simplekey.c](simplekey.c) 加入构建，包含 [simplekey.h](simplekey.h)，并实现下方三个 `extern` 函数。示例每 10 ms 扫描两个低电平有效的按键，按引脚上报点击次数。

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

### 按键位图

`skey_init_group()` 保存按键数组指针和按键数量。组使用期间，`keys` 数组须保持有效。每个扫描周期调用一次 `skey_scan(&group, bitmap)`，传入所有按键的当前状态，即使状态没有变化也要扫描。

* 位图至少需要 `SKEY_BITMAP_SIZE(key_count)` 字节，每字节从最低位开始。按下为 1，松开为 0。
* `keys[i]` 对应 `bitmap[i >> 3]` 的第 `i & 7` 位。例如，`{0x81, 0x01}` 表示下标 0、7、8 的按键按下。末字节中未使用的高位会被忽略。
* 扫描期间请保持位图不变。`skey_scan()` 返回后即可复用位图，即使还有事件等待分发。

### 事件与时序

按键按数组下标从小到大处理。同一按键的多个事件可合并到一次回调中，请用 `&` 逐位判断 `events`。

| 事件 | 示例配置下的触发条件 |
| --- | --- |
| `SKEY_EVENT_PRESS` | 确认按下，`press_count` 每轮从 1 开始累加，最多计到 255 |
| `SKEY_EVENT_RELEASE` | 确认释放 |
| `SKEY_EVENT_LONG_PRESS_START` | 确认按下后持续按住 1 s，每次按下仅触发一次 |
| `SKEY_EVENT_LONG_PRESS_END` | 长按后确认释放，与 `SKEY_EVENT_RELEASE` 同时触发 |
| `SKEY_EVENT_MULTI_PRESS_HOLD_TIMEOUT` | 确认按下后持续按住 300 ms |
| `SKEY_EVENT_MULTI_PRESS_GAP_TIMEOUT` | 连击期间，确认释放后保持松开 300 ms |

**两种超时中，先触发的一种结束本轮连击。** 示例在间隔超时后根据 `press_count` 识别单击、双击或多击。按住超时后仍可触发长按。

一个 tick 为一个扫描周期。首次采到变化后隔 N 个周期复核（示例为 10 ms），期间抖动不会重启计时。消抖时间设为 0 时立即确认。

长按和超时从确认按下或释放时开始计时。阈值设为 0 时在确认当次触发，设为 `SKEY_MAX_TICK` 时禁用对应判定。

### 回调与队列

* `SKEY_CALLBACK_MODE_IMMEDIATE` 在 `skey_scan()` 中直接调用 `event_cb`，无需队列和分发。
* `SKEY_CALLBACK_MODE_DEFERRED` 将事件位、`press_count` 和 `user_data` 入队。调用 `skey_dispatch(&group, n)` 按入队顺序最多分发 `n` 条消息。

延迟模式下，`queue_size` 须为 2 到 256 之间的 2 的幂，队列保留一个空位。队满时丢弃新消息。`skey_scan()` 返回本次丢弃的消息数，指针参数为空时返回 -1。扫描和分发期间，队列缓冲区和用户数据须保持有效。

## 移植

扫描与分发串行执行时，可直接使用 [simplekey_port.h](simplekey_port.h) 的默认钩子。每组只允许一个扫描者和一个分发者，各自不可重入。

并发执行时，须保证索引访问的原子性、编译器和处理器的访问顺序以及共享数据的可见性。编译库和应用时均可通过 `-DSKEY_PORT_HEADER='"my_port.h"'` 指定自定义钩子。

若 CMSIS 平台已保证索引访问的原子性和缓存一致性，且 `__DMB()` 满足访问顺序要求，可使用以下定义。

```c
#include "cmsis_compiler.h"

#define SKEY_ACQUIRE() __DMB()
#define SKEY_RELEASE() __DMB()
```
