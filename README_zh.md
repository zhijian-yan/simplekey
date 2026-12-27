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

* 由应用按固定周期扫描，每个按键独立维护状态
* 同组按键共享回调、时序参数和可选的事件队列
* 按下和释放可分别配置消抖时间，设为 0 时立即确认
* 支持按下、释放、长按、长按后释放，以及连击过程中的按住超时和释放超时
* 每条消息携带当前按下次数，可用于识别单击、双击和多击
* 支持扫描时立即回调或通过队列延迟分发，扫描时返回因队满丢弃的消息数
* 使用 C99，无需操作系统或动态分配内存

## 使用方法

### 快速上手

将 [simplekey.c](simplekey.c) 加入构建，包含 [simplekey.h](simplekey.h)。下面的主循环每 10 ms 扫描两个低电平有效的按键，再分发消息。扫描和分发串行执行，可直接使用默认移植钩子。

应用需提供三个函数。`wait_for_10ms_tick()` 等待下一个固定的 10 ms 节拍，`gpio_get_level()` 读取引脚电平，`handle_clicks()` 按引脚处理本轮点击次数。示例将任何消息丢失视为错误。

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

`read_cb` 每次都要返回按键当前的逻辑状态，按住期间持续返回非零，释放时返回 0。`skey_scan()` 从下标 0 开始依次读取按键。每个键在一次扫描中最多产生一条消息，`events` 是该键所有事件位的按位或。比如长按后松手会同时带有 `SKEY_EVENT_RELEASE` 和 `SKEY_EVENT_LONG_RELEASE`，请用 `&` 分别判断。

### 识别单击、双击和长按

每次确认按下都会产生 `SKEY_EVENT_PRESS`。首按将 `press_count` 置为 1，同一序列内再次按下会加 1，最多计到 `SKEY_MAX_COUNT`（255）。**两种连击超时中，先触发的一种结束本轮序列**。计数会保留到下一轮首次确认按下。

| 示例中的操作 | 事件与处理 |
| --- | --- |
| 短按一次，确认释放后保持 300 ms | 分发释放超时消息时，`handle_clicks(pin, 1)` 处理单击 |
| 短按两次，在第一次释放超时前确认第二次按下 | 第二次松手并确认释放 300 ms 后，分发时调用 `handle_clicks(pin, 2)` 处理双击 |
| 确认按下后持续按住 300 ms | `SKEY_EVENT_MULTI_PRESS_TIMEOUT` 结束本轮序列，随后松手不会再触发本轮的 `SKEY_EVENT_MULTI_RELEASE_TIMEOUT` |
| 继续按住到确认按下后 1 s | 产生一次 `SKEY_EVENT_LONG_PRESS`，确认松手时再产生 `SKEY_EVENT_LONG_RELEASE` |

长按检测独立于连击计数。长按本身不会结束序列。如果把按住超时设得比长按阈值大，长按后松手也可能触发释放超时。

### 时序与消抖

每扫描一次该键计一个 tick。下表假设扫描周期固定为 10 ms，输入保持稳定。物理电平变化到首次被采样还有最多约一个扫描周期的延迟。

| 配置字段 | 示例值 | 判定时刻 |
| --- | ---: | --- |
| `press_debounce_ticks` | 1 | 首次采到按下后 10 ms 复核，仍按下则确认 |
| `release_debounce_ticks` | 1 | 首次采到释放后 10 ms 复核，仍释放则确认 |
| `long_press_expired_ticks` | 100 | 确认按下后 1 s 报告长按 |
| `multi_press_timeout_ticks` | 30 | 确认按下后 300 ms 结束仍在进行的连击序列 |
| `multi_release_timeout_ticks` | 30 | 确认释放后 300 ms 结束仍在进行的连击序列 |

**消抖**采用固定窗口。首次采到变化后隔 N 个扫描周期复核，期间电平反复变化不会重启窗口。设为 0 时当次确认。窗口内暂缓长按与超时判断。复核失败时不报告边沿，经过的扫描次数补回原状态，因此长按或超时事件可能推迟到复核当次。

**长按和两种超时**按 `ticks > N` 判定。确认边沿当次 `ticks` 已为 1，所以阈值 0 当次就能触发，阈值 N 在持续保持该状态时于确认后 N 个周期触发。`skey_tick_t` 默认为 `uint16_t`，计数在 `SKEY_MAX_TICK` 饱和。将这三项中的任一项设为该上限可禁用对应判定。消抖用 `>=` 比较，设为上限仍能完成。

### 配置与队列

用指定初始化器填写 `skey_group_config_t`，省略的字段会清零。库不会补充时序默认值。`callback_mode` 为 0 时选择延迟模式，初始化不校验枚举值，未定义的模式不会投递消息。

* `SKEY_CALLBACK_MODE_IMMEDIATE` 在读取下一个按键前直接调用 `event_cb`，无需分发。初始化仍会读取队列字段，可将其置为 `NULL` 和 0。
* `SKEY_CALLBACK_MODE_DEFERRED` 将事件位、按下次数和 `user_data` 指针一起入队。`queue_size` 为 2 到 256 之间的 2 的幂，按 `skey_message_t` 元素计。环形队列保留一个空位，16 个元素可存 15 条消息。队满时丢弃新消息，按键状态照常更新。

配置对象在初始化后即可销毁。队列缓冲区应由该组独占并在组使用期间保持有效。`user_data` 指向的对象至少应保留到相关扫描和延迟回调全部结束。

### 返回值速查

| 接口 | 返回值 |
| --- | --- |
| `skey_init_key` | 成功返回 0，`key` 为空返回 -1。`user_data` 可为空 |
| `skey_init_group` | 成功返回 0。组、配置或任一回调为空，或延迟队列参数无效时返回 -1 |
| `skey_scan` | 返回本次丢弃的消息数，立即模式成功时为 0。`keys` 或 `group` 为空返回 -1 |
| `skey_dispatch` | 按入队顺序最多处理 `max_event_count` 条，传 0 不处理。`group` 为空返回 -1，其余情况返回 0 |

## 移植

### 并发要求

每组只允许一个扫描者和一个分发者，各自不可重入。不同组应使用独立的按键对象和缓冲区。若改为中断扫描、主循环分发，先完成初始化再启用中断，确保 `read_cb` 和任何立即回调都适合在中断中执行。

### 平台钩子

[simplekey_port.h](simplekey_port.h) 的两个钩子默认均为空操作。可在编译库和应用时传入 `-DSKEY_PORT_HEADER='"my_port.h"'` 选用自己的头文件。

| 钩子 | 生产者 `skey_scan` | 消费者 `skey_dispatch` |
| --- | --- | --- |
| `SKEY_ACQUIRE()` | 检查有空位后再写槽位 | 检查有消息后再读槽位 |
| `SKEY_RELEASE()` | 写完消息再更新写索引 | 复制完消息再更新读索引，允许复用槽位 |

扫描和分发可能并发时，即使在单核上，也要确认平台保证索引读写的原子性、编译器和处理器的访问顺序以及共享数据的可见性。仅靠 `volatile` 无法保证线程同步。无法满足这些条件时，由应用串行执行扫描与分发。

### CMSIS 示例

若目标平台已保证索引访问的原子性和缓存一致性，并确认 CMSIS 的 `__DMB()` 满足所需的编译器与硬件顺序，可这样定义钩子。非一致性缓存还需使用非缓存共享内存或显式维护缓存。

```c
#include "cmsis_compiler.h"

#define SKEY_ACQUIRE() __DMB()
#define SKEY_RELEASE() __DMB()
```
