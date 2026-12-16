#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <poll.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include "battd.h"

static volatile sig_atomic_t g_quit = 0;

static void sig_handler(int sig) { (void)sig; g_quit = 1; }

uint64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL;
}

void battd_push_event(struct battd_ctx *ctx, const char *type, int val)
{
    /* 新事件插到第 0 位，老事件往后挤（最多保留 3 条） */
    if (ctx->recent_cnt > 0) {
        int move = (ctx->recent_cnt < 3) ? ctx->recent_cnt : 2;
        memmove(&ctx->recent[1], &ctx->recent[0], move * sizeof(struct ui_event));
    }
    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    strftime(ctx->recent[0].ts, sizeof(ctx->recent[0].ts), "%H:%M:%S", &tm_now);
    snprintf(ctx->recent[0].type, sizeof(ctx->recent[0].type), "%s", type);
    ctx->recent[0].val = val;
    if (ctx->recent_cnt < 3)
        ctx->recent_cnt++;
}

/* 经典双 fork 守护化 */
static int daemonize(void)
{
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid > 0) _exit(0);

    if (setsid() < 0) return -1;

    pid = fork();
    if (pid < 0) return -1;
    if (pid > 0) _exit(0);

    umask(0);
    if (chdir("/") < 0) {}

    int fd = open("/dev/null", O_RDWR);
    if (fd >= 0) {
        dup2(fd, STDIN_FILENO);
        dup2(fd, STDOUT_FILENO);
        dup2(fd, STDERR_FILENO);
        if (fd > 2) close(fd);
    }
    return 0;
}

int main(int argc, char *argv[])
{
    if (argc > 1 && strcmp(argv[1], "-d") == 0) {
        if (daemonize() < 0) {
            perror("daemonize");
            return 1;
        }
    }

    signal(SIGINT,  sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGPIPE, SIG_IGN);

    struct battd_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.battmon_fd = ctx.mpu_fd = ctx.beep_fd = ctx.ipc_srv_fd = -1;
    for (int i = 0; i < MAX_UI_CLIENTS; i++)
        ctx.ui_fds[i] = -1;

    sensor_init(&ctx);
    ipc_server_init(&ctx);
    /* TODO: 后续在这里加 can_bus_init() 和 logger_init() */
    battd_push_event(&ctx, "BOOT", 0);

    uint64_t t_50ms = 0, t_100ms = 0;

    while (!g_quit) {
        struct pollfd pfds[2 + MAX_UI_CLIENTS];
        int nfds = 0, idx_bm = -1, idx_srv = -1;
        int idx_cli[MAX_UI_CLIENTS];

        if (ctx.battmon_fd >= 0) {
            idx_bm = nfds;
            pfds[nfds++] = (struct pollfd){ .fd = ctx.battmon_fd, .events = POLLIN };
        }
        if (ctx.ipc_srv_fd >= 0) {
            idx_srv = nfds;
            pfds[nfds++] = (struct pollfd){ .fd = ctx.ipc_srv_fd, .events = POLLIN };
        }
        for (int i = 0; i < MAX_UI_CLIENTS; i++) {
            idx_cli[i] = -1;
            if (ctx.ui_fds[i] >= 0) {
                idx_cli[i] = nfds;
                pfds[nfds++] = (struct pollfd){ .fd = ctx.ui_fds[i], .events = POLLIN };
            }
        }

        int ret = poll(pfds, nfds, 20);
        if (ret < 0) {
            if (errno == EINTR) continue;
            break;
        }

        if (idx_bm >= 0 && (pfds[idx_bm].revents & POLLIN))
            sensor_handle_battmon(&ctx);
        if (idx_srv >= 0 && (pfds[idx_srv].revents & POLLIN))
            ipc_server_accept(&ctx);
        for (int i = 0; i < MAX_UI_CLIENTS; i++) {
            if (idx_cli[i] >= 0 && (pfds[idx_cli[i]].revents & (POLLIN | POLLHUP | POLLERR)))
                ipc_server_handle_cmd(&ctx, i);
        }

        uint64_t now = mono_ms();
        sensor_beep_tick(&ctx, now);

        if (now - t_50ms >= 50) {
            t_50ms = now;
            sensor_poll_mpu_50ms(&ctx);
        }
        if (now - t_100ms >= 100) {
            t_100ms = now;
            ipc_server_broadcast(&ctx);
            /* TODO: 后续在这里加 can_bus_send_300() */
        }
    }

    unlink(IPC_SOCK_PATH);
    if (ctx.battmon_fd >= 0) close(ctx.battmon_fd);
    if (ctx.mpu_fd >= 0)     close(ctx.mpu_fd);
    if (ctx.beep_fd >= 0)    close(ctx.beep_fd);
    if (ctx.ipc_srv_fd >= 0) close(ctx.ipc_srv_fd);
    for (int i = 0; i < MAX_UI_CLIENTS; i++)
        if (ctx.ui_fds[i] >= 0) close(ctx.ui_fds[i]);

    return 0;
}