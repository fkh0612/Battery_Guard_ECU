/*battr_testAPP*/
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <poll.h>       // 用户态标准 poll 头文件
#include <errno.h>      // 错误码定义
#include "battmon_uapi.h"

int main(int argc, char *argv[])
{
    int fd;
    int ret;
    struct pollfd pfd;

    // 1. 非阻塞方式打开设备：read 本身不阻塞，没数据直接返回 EAGAIN
    fd = open("/dev/battmon", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        perror("open /dev/battmon failed");
        return -1;
    }

    struct battmon_state *st = malloc(sizeof(struct battmon_state));
    if (st == NULL) {
        printf("malloc failed\n");
        close(fd);
        return -1;
    }

    // 2. 配置 poll 监听项：只监听「可读事件」
    pfd.fd = fd;
    pfd.events = POLLIN;

    while (1) {
        ret = poll(&pfd, 1, -1);
        if (ret < 0) {
            if (errno == EINTR)
                continue;  
            perror("poll failed");
            break;
        }

        // 4. 检查是否真的有可读事件
        if (pfd.revents & POLLIN) {
            ret = read(fd, st, sizeof(struct battmon_state));
            if (ret < 0) {
                if (errno == EAGAIN)
                    continue;   
                perror("read /dev/battmon failed");
                break;
            }
            printf("voltage = %.3f V, current = %.3f A, power = %.3f W\n",
                   (float)st->voltage_mv / 1000.0, (float)st->current_ma / 1000.0,
                   (float)st->power_mw / 1000.0);
            printf("status = %d,seq = %d,relay = %d,events = %d\n",
                   st->status,st->seq,st->relay,st->events);
        }
    }

    free(st);
    close(fd);
    return 0;
}
