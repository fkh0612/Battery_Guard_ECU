#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "unistd.h"
#include "fcntl.h"
#include "sys/ioctl.h"
#include "sys/types.h"
#include "sys/stat.h"

int main(int argc,char *argv[]){
    int fd;
    fd = open("/dev/mpu9250",O_RDWR);
    if(fd < 0){
        printf("open /dev/mpu9250 failed\n");
        return -1;
    }
    signed int data[4];
    int ret;
    while(1){
        ret = read(fd,data,sizeof(data));
        if(ret < 0){
            printf("read /dev/mpu9250 failed\n");
            return -1;
        }
        printf("acc_x = %d, acc_y = %d, acc_z = %d, temp = %d\n",data[0],data[1],data[2],data[3]);
    }
    return 0;
}