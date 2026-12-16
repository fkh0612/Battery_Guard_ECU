#ifndef __BATTD_H__
#define __BATTD_H__

#include <stdint.h>
#include <stdbool.h>
#include "../../my_drivers/battmon/battmon_uapi.h"

#define BATTMON_DEV      "/dev/battmon"
#define MPU9250_DEV      "/dev/mpu9250"
#define BEEP_DEV         "/dev/beep"
#define IPC_SOCK_PATH    "/run/battmon.sock"
#define MAX_UI_CLIENTS   4

struct ui_event {
    char ts[16];     /* "HH:MM:SS" */
    char type[16];   /* "WEAK" / "UNDER" / "OVER" / "CRASH" ... */
    int  val;
};

struct battd_ctx {
    /* 设备与通信句柄，未打开为 -1 */
    int battmon_fd;
    int mpu_fd;
    int beep_fd;
    int ipc_srv_fd;
    int ui_fds[MAX_UI_CLIENTS];

    /* 汇总遥测数据 */
    struct battmon_state bm;
    uint32_t last_events;
    float    board_temp_c;
    float    accel_g;
    char     motion[16];     /* "PARKED" / "DRIVING" / "CRASH" */
    int      soc;            /* 0 ~ 100 */

    /* 最近 3 条事件（显示在 LVGL 底部） */
    struct ui_event recent[3];
    int recent_cnt;

    /* 蜂鸣器非阻塞三声报警 & 撞击保持时间 */
    int      beep_steps;     /* 6 步 = 响-停-响-停-响-停 */
    uint64_t beep_next_ms;
    uint64_t crash_until_ms;
};

/* main.c 提供的工具函数 */
uint64_t mono_ms(void);
void     battd_push_event(struct battd_ctx *ctx, const char *type, int val);

/* 模块 1：sensor.c */
int  sensor_init(struct battd_ctx *ctx);
void sensor_handle_battmon(struct battd_ctx *ctx);
void sensor_poll_mpu_50ms(struct battd_ctx *ctx);
void sensor_beep_tick(struct battd_ctx *ctx, uint64_t now);
void sensor_set_relay(struct battd_ctx *ctx, int val); /* -1自动 0断 1吸 */
void sensor_clear_events(struct battd_ctx *ctx);

/* 模块 2：ipc_server.c */
int  ipc_server_init(struct battd_ctx *ctx);
void ipc_server_accept(struct battd_ctx *ctx);
void ipc_server_handle_cmd(struct battd_ctx *ctx, int idx);
void ipc_server_broadcast(struct battd_ctx *ctx);

#endif