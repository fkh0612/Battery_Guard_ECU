#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include "battd.h"

static const char *status_to_str(uint8_t s)
{
    static const char *names[] = {
        "INIT", "NORMAL", "CHARGING", "DISCHARGING",
        "WEAK", "CUTOFF", "FAULT"
    };
    return (s < 7) ? names[s] : "INIT";
}

int ipc_server_init(struct battd_ctx *ctx)
{
    unlink(IPC_SOCK_PATH);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, IPC_SOCK_PATH, sizeof(addr.sun_path) - 1);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 4) < 0) {
        perror("bind/listen");
        close(fd);
        return -1;
    }
    ctx->ipc_srv_fd = fd;
    return 0;
}

void ipc_server_accept(struct battd_ctx *ctx)
{
    int cfd = accept(ctx->ipc_srv_fd, NULL, NULL);
    if (cfd < 0)
        return;

    fcntl(cfd, F_SETFL, O_NONBLOCK);
    for (int i = 0; i < MAX_UI_CLIENTS; i++) {
        if (ctx->ui_fds[i] < 0) {
            ctx->ui_fds[i] = cfd;
            return;
        }
    }
    close(cfd); /* 连接数满 */
}

/* 接收 battui 触摸屏发来的反向控制命令（RELAY / CLR） */
void ipc_server_handle_cmd(struct battd_ctx *ctx, int idx)
{
    char buf[256];
    ssize_t n = read(ctx->ui_fds[idx], buf, sizeof(buf) - 1);
    if (n <= 0) {
        close(ctx->ui_fds[idx]);
        ctx->ui_fds[idx] = -1;
        return;
    }
    buf[n] = '\0';

    if (strstr(buf, "set_relay")) {
        if (strstr(buf, "\"off\"")) {
            sensor_set_relay(ctx, 0);
            battd_push_event(ctx, "MAN_OFF", 0);
        } else if (strstr(buf, "\"on\"")) {
            sensor_set_relay(ctx, -1); /* 恢复自动模式（想强吸可改成 1） */
            battd_push_event(ctx, "MAN_ON", 1);
        }
    } else if (strstr(buf, "clear_events")) {
        sensor_clear_events(ctx);
    }
}

/* 10Hz 向已连接的 battui 广播一行 JSON */
void ipc_server_broadcast(struct battd_ctx *ctx)
{
    char ev_buf[256] = "[";
    for (int i = 0; i < ctx->recent_cnt; i++) {
        char item[64];
        snprintf(item, sizeof(item), "%s{\"ts\":\"%s\",\"type\":\"%s\",\"val\":%d}",
                 (i > 0) ? "," : "",
                 ctx->recent[i].ts, ctx->recent[i].type, ctx->recent[i].val);
        strncat(ev_buf, item, sizeof(ev_buf) - strlen(ev_buf) - 2);
    }
    strcat(ev_buf, "]");

    char line[768];
    int len = snprintf(line, sizeof(line),
        "{\"voltage_v\":%.2f,\"raw_voltage_v\":%.2f,\"current_a\":%.2f,"
        "\"power_w\":%.2f,\"soc\":%d,\"board_temp_c\":%.1f,\"accel_g\":%.2f,"
        "\"motion\":\"%s\",\"status\":\"%s\",\"relay\":%d,\"ign_on\":0,"
        "\"can_state\":\"OFFLINE\",\"can_tx\":0,\"can_rx\":0,"
        "\"seq\":%u,\"irq_count\":0,\"events\":%u,\"recent_events\":%s}\n",
        ctx->bm.voltage_mv / 1000.0,
        ctx->bm.raw_voltage_mv / 1000.0,
        ctx->bm.current_ma / 1000.0,
        ctx->bm.power_mw / 1000.0,
        ctx->soc,
        ctx->board_temp_c,
        ctx->accel_g,
        ctx->motion,
        status_to_str(ctx->bm.status),
        ctx->bm.relay,
        ctx->bm.seq,
        ctx->bm.events,
        ev_buf);

    for (int i = 0; i < MAX_UI_CLIENTS; i++) {
        if (ctx->ui_fds[i] < 0)
            continue;
        if (send(ctx->ui_fds[i], line, len, MSG_NOSIGNAL) < 0) {
            close(ctx->ui_fds[i]);
            ctx->ui_fds[i] = -1;
        }
    }
}