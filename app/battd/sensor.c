#include <stdio.h>
#include <string.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include "battd.h"

/* 简易线性 SoC 估算：11.6V=0%，12.8V=100%（后续可换分段查表） */
static int calc_soc(int mv)
{
    if (mv <= 11600) return 0;
    if (mv >= 12800) return 100;
    return (mv - 11600) * 100 / (12800 - 11600);
}

static void beep_write_val(struct battd_ctx *ctx, uint8_t on)
{
    if (ctx->beep_fd >= 0) {
        ssize_t r = write(ctx->beep_fd, &on, 1);
        (void)r;
    }
}

int sensor_init(struct battd_ctx *ctx)
{
    ctx->battmon_fd = open(BATTMON_DEV, O_RDWR | O_NONBLOCK);
    if (ctx->battmon_fd < 0)
        perror("warn: open " BATTMON_DEV);

    ctx->mpu_fd = open(MPU9250_DEV, O_RDONLY);
    if (ctx->mpu_fd < 0)
        perror("warn: open " MPU9250_DEV);

    ctx->beep_fd = open(BEEP_DEV, O_WRONLY);
    if (ctx->beep_fd < 0)
        perror("warn: open " BEEP_DEV);

    strcpy(ctx->motion, "PARKED");
    ctx->accel_g = 1.0f;
    return 0;
}

void sensor_set_relay(struct battd_ctx *ctx, int val)
{
    if (ctx->battmon_fd >= 0)
        ioctl(ctx->battmon_fd, BATTMON_IOC_SET_RELAY, &val);
}

void sensor_clear_events(struct battd_ctx *ctx)
{
    if (ctx->battmon_fd >= 0)
        ioctl(ctx->battmon_fd, BATTMON_IOC_CLEAR_EVENT);
    ctx->last_events = 0;
    ctx->recent_cnt = 0;
    battd_push_event(ctx, "CLR", 0);
}

/* /dev/battmon 可读时触发：读一帧快照 + 抓新增事件位 */
void sensor_handle_battmon(struct battd_ctx *ctx)
{
    struct battmon_state st;
    ssize_t n = read(ctx->battmon_fd, &st, sizeof(st));
    if (n != sizeof(st))
        return;

    ctx->bm = st;
    ctx->soc = calc_soc(st.voltage_mv);

    /* 只把“新亮起”的位推进最近事件列表，避免重复刷屏 */
    uint32_t delta = st.events & ~ctx->last_events;
    if (delta & BM_EV_WEAK)         battd_push_event(ctx, "WEAK",    st.raw_voltage_mv);
    if (delta & BM_EV_UNDER)        battd_push_event(ctx, "UNDER",   st.voltage_mv);
    if (delta & BM_EV_RECOVER)      battd_push_event(ctx, "RECOVER", st.voltage_mv);
    if (delta & BM_EV_OVER)         battd_push_event(ctx, "OVER",    st.raw_voltage_mv);
    if (delta & BM_EV_SENSOR_FAULT) battd_push_event(ctx, "FAULT",   0);
    ctx->last_events = st.events;
}

/* 50ms 读一次 MPU9250：温度 + >3g 撞击联动切断与蜂鸣器报警 */
void sensor_poll_mpu_50ms(struct battd_ctx *ctx)
{
    if (ctx->mpu_fd < 0)
        return;

    int raw[4]; /* { acc_x, acc_y, acc_z, temp } */
    if (read(ctx->mpu_fd, raw, sizeof(raw)) != sizeof(raw))
        return;

    float ax = raw[0] / 4096.0f;
    float ay = raw[1] / 4096.0f;
    float az = raw[2] / 4096.0f;
    float g  = sqrtf(ax * ax + ay * ay + az * az);

    ctx->accel_g = g;
    ctx->board_temp_c = raw[3] / 333.87f + 21.0f;

    uint64_t now = mono_ms();
    if (g > 3.0f) {
        if (now >= ctx->crash_until_ms) {
            sensor_set_relay(ctx, 0);               /* 撞击立刻硬切继电器 */
            ctx->beep_steps = 6;                    /* 启动非阻塞三声报警 */
            ctx->beep_next_ms = now;
            battd_push_event(ctx, "CRASH", (int)(g * 100));
        }
        ctx->crash_until_ms = now + 3000;           /* 保持 CRASH 显示 3 秒 */
    }

    if (now < ctx->crash_until_ms)
        strcpy(ctx->motion, "CRASH");
    else if (fabsf(g - 1.0f) > 0.15f)
        strcpy(ctx->motion, "DRIVING");
    else
        strcpy(ctx->motion, "PARKED");
}

/* 非阻塞推进蜂鸣器三声（每 120ms 翻转一次，绝不卡住主循环） */
void sensor_beep_tick(struct battd_ctx *ctx, uint64_t now)
{
    if (ctx->beep_steps <= 0 || now < ctx->beep_next_ms)
        return;

    uint8_t on = (ctx->beep_steps % 2 == 0) ? 1 : 0; /* 6,4,2 响；5,3,1 停 */
    beep_write_val(ctx, on);
    ctx->beep_steps--;
    ctx->beep_next_ms = now + 120;
}