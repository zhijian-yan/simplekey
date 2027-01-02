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

* 固定周期扫描按键位图，按下和释放可分别设置消抖阈值
* 每组可使用内置积分消抖算法或自定义消抖函数
* 支持按下和释放事件，可按需开启长按和连击识别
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

### 按键位图

`skey_init_group()` 保存按键数组指针和按键数量。组使用期间，`keys` 数组须保持有效。每个扫描周期调用一次 `skey_scan(&group, bitmap)`，传入所有按键的当前状态，即使状态没有变化也要扫描。

* 位图至少需要 `SKEY_BITMAP_SIZE(key_count)` 字节，每字节从最低位开始。按下为 1，松开为 0。
* `keys[i]` 对应 `bitmap[i >> 3]` 的第 `i & 7` 位。例如，`{0x81, 0x01}` 表示下标 0、7、8 的按键按下。末字节中未使用的高位会被忽略。
* 扫描期间请保持位图不变。`skey_scan()` 返回后即可复用位图，即使还有事件等待分发。

### 消抖

一个 tick 为一个扫描周期。省略 `debounce` 或将其设为 `NULL` 时，使用内置积分消抖算法。每个按键独立计数。已释放时使用按下阈值 `press_debounce_ticks`，已按下时使用释放阈值 `release_debounce_ticks`。

* 采样值与已确认状态相同时，计数减 1，最低为 0。
* 采样值与已确认状态不同时，若计数已达到阈值，则确认变化并清零，否则计数加 1。

当计数为 0、阈值为 `N` 时，连续采到 `N + 1` 次新状态即可确认变化。示例中阈值为 1，首次采到变化后再过 10 ms，第二次采样即可确认。阈值为 0 时立即确认。

#### 自定义消抖函数

若希望连续采到相同的新状态才确认变化，可在 `main` 前定义以下函数，并在配置中加入 `.debounce = consecutive,`。例如，按下阈值为 3，从空闲开始输入 `1101111`，内置积分算法在第 6 次采样时确认按下。下面的算法遇到中间的 0 就清零，因此在第 7 次采样时确认。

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

消抖函数指针的类型为 `skey_debounce_fn_t`，每次调用返回一个 `skey_debounce_result_t` 判定结果。即使使用延迟回调，`skey_scan()` 也会同步调用消抖函数。

* `state` 指向当前按键的 `debounce_state`，初值为 0，仅由消抖函数更新。上例用它记录连续采样次数。
* `confirmed` 是上一次确认的状态位，`raw` 是当前位图中的采样位。
* `confirmed == 0` 时，`threshold` 为按下阈值，否则为释放阈值。

| 消抖返回值 | 本次扫描的处理 |
| --- | --- |
| `SKEY_DEBOUNCE_PENDING` | 保持已确认状态，正在进行的手势继续计时，暂停判定 |
| `SKEY_DEBOUNCE_KEEP` | 保持已确认状态，按累计时长判定手势，包括等待确认期间的时间 |
| `SKEY_DEBOUNCE_FLIP` | 确认按下或释放，新状态从第 1 个 tick 开始计时，当次即可判定已启用的手势 |

按键完全空闲时，扫描器在 `raw == 0` 时跳过消抖，首次采到 1 时立即调用消抖函数。按键已释放且无待处理手势时，若 `raw == 0`、返回值为 `SKEY_DEBOUNCE_KEEP` 或 `SKEY_DEBOUNCE_FLIP`，且 `*state == 0`，就会进入空闲。若释放后仍需继续采样，例如还在锁定期内，消抖函数应保持 `*state` 非零。

### 事件与时序

设置 `.enable_gesture = 1` 可开启长按和连击识别。设为 0 或省略该字段时，只报告按下和释放，`press_count` 均为 1。切换消抖算法或手势模式前，须用 `skey_init_key()` 重新初始化各个按键。仅重新初始化组会保留按键状态。

按键按数组下标从小到大处理。事件回调 `event_cb` 的类型为 `skey_event_cb_t`。同一按键的多个事件可合并到一次回调中，请用 `&` 逐位判断 `events`。

| 事件 | 示例配置下的触发条件 |
| --- | --- |
| `SKEY_EVENT_PRESS` | 确认按下，`press_count` 每轮从 1 开始累加，最多计到 255 |
| `SKEY_EVENT_RELEASE` | 确认释放 |
| `SKEY_EVENT_LONG_PRESS_START` | 确认按下后持续按住 1 s，每次按下仅触发一次 |
| `SKEY_EVENT_LONG_PRESS_END` | 长按后确认释放，与 `SKEY_EVENT_RELEASE` 同时触发 |
| `SKEY_EVENT_MULTI_PRESS_HOLD_TIMEOUT` | 确认按下后持续按住 300 ms |
| `SKEY_EVENT_MULTI_PRESS_GAP_TIMEOUT` | 连击期间，确认释放后保持松开 300 ms |

**两种超时中，先触发的一种结束本轮连击。** 释放和超时事件都会保留当前的 `press_count`，下一轮从 1 开始。示例在间隔超时后根据该计数识别单击、双击或多击。按住超时后仍可触发长按。

手势计时器 `gesture_ticks` 将确认按下或释放的当次扫描计为第 1 个 tick。输入保持稳定时，阈值为 `N` 的手势事件在确认后再过 `N` 个扫描周期触发。阈值为 0 时在确认当次触发，设为 `SKEY_MAX_TICK` 时禁用对应手势判定。内置消抖算法在该最大阈值下仍可确认状态变化。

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
