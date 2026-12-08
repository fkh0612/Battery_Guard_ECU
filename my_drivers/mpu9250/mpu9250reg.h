/*mpu9250寄存器地址定义*/
#ifndef __MPU9250REG_H__
#define __MPU9250REG_H__


#define MPU9250_SMPLRT_DIV 0x19     /*采样率分频*/
#define MPU9250_ACCEL_CONFIG 0x1C   /*加速度量程*/
#define MPU9250_ACCEL_CONFIG2 0x1D  /*加速度DLPF*/
#define MPU9250_PWR_MGMT_1 0x6B     /*电源管理*/
#define MPU9250_PWR_MGMT_2 0x6C     /*电源管理2（可关闭不用轴）*/
#define MPU9250_USER_CTRL 0x6A      /*用户控制（Bit4禁用I2C锁定SPI）*/
#define MPU9250_WHO_AM_I 0x75       /*器件ID*/
#define MPU9250_TEMP_OUT_H 0x41     /*温度高字节*/
#define MPU9250_TEMP_OUT_L 0x42     /*温度低字节*/
#define MPU9250_ACCEL_XOUT_H 0x3B   /*加速度X高字节*/
#define MPU9250_ACCEL_XOUT_L 0x3C   /*加速度X低字节*/
#define MPU9250_ACCEL_YOUT_H 0x3D   /*加速度Y高字节*/
#define MPU9250_ACCEL_YOUT_L 0x3E   /*加速度Y低字节*/
#define MPU9250_ACCEL_ZOUT_H 0x3F   /*加速度Z高字节*/
#define MPU9250_ACCEL_ZOUT_L 0x40   /*加速度Z低字节*/
#define MPU9250_FIFO_EN 0x23        /*FIFO使能*/


#endif


