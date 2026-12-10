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
        printf("acc_x = %f, acc_y = %f, acc_z = %f, temp = %f\n",data[0]/4096.0,data[1]/4096.0,data[2]/4096.0,data[3]/333.87+21.0);
        usleep(500000);
    }
    return 0;
}