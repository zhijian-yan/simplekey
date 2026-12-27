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

`skey_scan()` 按数组下标从小到大为每个按键调用一次 `read_cb`。按住期间应持续返回非零，释放时返回 0。空闲键也会被采样，若仍为释放状态，就跳过该键的后续处理。

没有事件时不会调用 `event_cb`，也不会入队。同一个键在一次扫描中产生的所有事件位会合并到一次立即回调或一条延迟消息中。例如，长按后确认释放时，`events` 同时包含 `SKEY_EVENT_RELEASE` 和 `SKEY_EVENT_LONG_RELEASE`，请用 `&` 分别判断。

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

一个扫描周期为一个 tick。下表假设扫描周期固定为 10 ms，输入保持稳定。从物理电平变化到首次采样还可能相差一个扫描周期。

| 配置字段 | 示例值 | 判定时刻 |
| --- | ---: | --- |
| `press_debounce_ticks` | 1 | 首次采到按下后 10 ms 复核，仍按下则确认 |
| `release_debounce_ticks` | 1 | 首次采到释放后 10 ms 复核，仍释放则确认 |
| `long_press_expired_ticks` | 100 | 确认按下后 1 s 报告长按 |
| `multi_press_timeout_ticks` | 30 | 确认按下后 300 ms 结束仍在进行的连击序列 |
| `multi_release_timeout_ticks` | 30 | 确认释放后 300 ms 结束仍在进行的连击序列 |

**消抖**采用固定窗口。首次采到变化后隔 N 个扫描周期复核，期间电平反复变化不会重启窗口。设为 0 时当次确认。窗口内暂缓长按与超时判断。

若复核时电平已恢复，库会忽略这次跳变，将首次采到变化至复核当次的 N + 1 次扫描补计到原状态，最多计到 `SKEY_MAX_TICK`。例如，设置 `release_debounce_ticks = 2`，首次采到释放时按键已按下 10 个 tick。若 2 个周期后复核时仍为按下状态，`ticks` 就从 10 增至 13。若补计后超过长按或超时阈值，相应事件可在复核当次触发。

**长按和两种超时**按 `ticks > N` 判定。确认边沿当次 `ticks` 已为 1，所以阈值 0 当次就能触发，阈值 N 在持续保持该状态时于确认后 N 个周期触发。`skey_tick_t` 默认为 `uint16_t`，计数在 `SKEY_MAX_TICK` 饱和。将这三项中的任一项设为该上限可禁用对应判定。消抖用 `>=` 比较，设为上限仍能完成。

### 配置与队列

用 C99 指定初始化器填写 `skey_group_config_t` 时，省略的字段会清零。库不会补充时序默认值。`read_cb` 和 `event_cb` 均为必填项。`callback_mode` 只接受以下两种模式，省略时为延迟模式（值为 0）。

* `SKEY_CALLBACK_MODE_IMMEDIATE` 在读取下一个按键前直接调用 `event_cb`，无需调用 `skey_dispatch()`。初始化时忽略 `queue_buffer` 和 `queue_size`，可省略这两个字段。
* `SKEY_CALLBACK_MODE_DEFERRED` 将事件位、按下次数和 `user_data` 指针一起入队。必须提供 `queue_buffer`，并将 `queue_size` 设为 2 到 256 之间的 2 的幂，按 `skey_message_t` 元素计。环形队列保留一个空位，16 个元素可存 15 条消息。队满时丢弃新消息，按键状态照常更新。

`skey_init_group()` 先校验参数。重新初始化成功时，新配置生效，原队列中待分发的消息被丢弃。校验失败时，原配置和待分发消息均保持不变。分组初始化不会重置按键状态。

配置对象在初始化后即可销毁。延迟模式下，每组应独占一个缓冲区，且缓冲区在使用期间必须保持有效。`user_data` 指向的对象至少应保留到相关扫描和延迟回调全部结束。

### 返回值速查

| 接口 | 返回值 |
| --- | --- |
| `skey_init_key` | 成功返回 0，`key` 为空返回 -1。`user_data` 可为空 |
| `skey_init_group` | 成功返回 0。组、配置或任一回调为空、回调模式无效或延迟模式的队列参数无效时返回 -1 |
| `skey_scan` | 返回本次丢弃的消息数，立即模式成功时为 0。`keys` 或 `group` 为空返回 -1 |
| `skey_dispatch` | 按入队顺序最多处理 `max_event_count` 条，传 0 不处理。`group` 为空返回 -1，其余情况返回 0 |

## 移植

### 并发要求

每组只允许一个扫描者和一个分发者，各自不可重入。不同组应使用独立的按键对象和缓冲区。扫描期间不要从其他上下文直接读写按键的内部状态。延迟回调可直接使用消息中保存的事件位和按下次数。

若改为中断扫描、主循环分发，先完成初始化再启用中断，确保 `read_cb` 和任何立即回调都适合在中断中执行。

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
