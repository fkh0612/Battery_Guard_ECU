/***************************************************************
文件名		: mpu9250.c
作者	  	: fkh
描述	   	: MPU9250 SPI 驱动程序（基于 regmap_spi，读取加速度与温度）
***************************************************************/
#include <linux/spi/spi.h>
#include <linux/regmap.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/init.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/device.h>
#include <linux/cdev.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include "mpu9250reg.h"

#define MPU9250_CNT	1
#define MPU9250_NAME	"mpu9250"

struct mpu9250_dev {
	struct spi_device *spi;		/* spi 设备 */
	struct regmap *regmap;		/* regmap_spi 句柄 */
	dev_t devid;			/* 设备号 */
	struct cdev cdev;		/* cdev */
	struct class *class;		/* 类 */
	struct device *device;		/* 设备 */
	struct mutex lock;		/* 保护下面的数据 */
	signed int acc_x, acc_y, acc_z;	/* 加速度原始值 */
	signed int temp;		/* 温度原始值 */
};

static const struct regmap_config mpu9250_regmap_cfg = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = 0x7F,
	.read_flag_mask = 0x80,		/* SPI 读操作首字节 bit7 自动置 1 */
};

/*
 * 一次 burst 读 8 个数据寄存器（0x3B~0x42）
 * 顺序：加速度 X/Y/Z、温度，全部为大端有符号 16 位
 */
static int mpu9250_readdata(struct mpu9250_dev *dev)
{
	u8 data[8];
	int ret;

	ret = regmap_bulk_read(dev->regmap, MPU9250_ACCEL_XOUT_H, data, sizeof(data));
	if (ret)
		return ret;

	dev->acc_x = (signed short)((data[0] << 8) | data[1]);
	dev->acc_y = (signed short)((data[2] << 8) | data[3]);
	dev->acc_z = (signed short)((data[4] << 8) | data[5]);
	dev->temp  = (signed short)((data[6] << 8) | data[7]);

	return 0;
}

/*
 * MPU9250 内部寄存器初始化
 */
static int mpu9250_reginit(struct mpu9250_dev *dev)
{
	unsigned int id = 0;
	int ret;

	ret = regmap_write(dev->regmap, MPU9250_PWR_MGMT_1, 0x80);	/* 软复位 */
	if (ret)
		return ret;
	msleep(100);

	ret = regmap_write(dev->regmap, MPU9250_USER_CTRL, 0x10);	/* 禁片内I2C，锁定SPI */
	if (ret)
		return ret;
	usleep_range(5000, 10000);

	ret = regmap_read(dev->regmap, MPU9250_WHO_AM_I, &id);
	if (ret)
		return ret;
	dev_info(&dev->spi->dev, "MPU9250 WHO_AM_I = 0x%02x\n", id);
	if (id == 0x00 || id == 0xFF) {
		dev_err(&dev->spi->dev, "SPI bus error (WHO_AM_I=0x%02x), check wiring/CS\n", id);
		return -ENODEV;
	}

	ret = regmap_write(dev->regmap, MPU9250_PWR_MGMT_1, 0x01);	/* 唤醒，PLL 时钟 */
	if (ret)
		return ret;
	msleep(10);

	ret = regmap_write(dev->regmap, MPU9250_PWR_MGMT_2, 0x07);	/* 关陀螺仪三轴，减自发热 */
	if (ret)
		return ret;

	ret = regmap_write(dev->regmap, MPU9250_SMPLRT_DIV, 0x09);	/* 100Hz */
	if (ret)
		return ret;

	ret = regmap_write(dev->regmap, MPU9250_ACCEL_CONFIG, 0x10);	/* ±8g (4096 LSB/g) */
	if (ret)
		return ret;

	ret = regmap_write(dev->regmap, MPU9250_ACCEL_CONFIG2, 0x03);	/* 加速度 DLPF ≈41Hz */
	if (ret)
		return ret;

	return regmap_write(dev->regmap, MPU9250_FIFO_EN, 0x00);	/* 关闭 FIFO */
}

static int mpu9250_open(struct inode *inode, struct file *filp)
{
	struct mpu9250_dev *dev = container_of(inode->i_cdev, struct mpu9250_dev, cdev);

	filp->private_data = dev;
	return 0;
}

static ssize_t mpu9250_read(struct file *filp, char __user *buf, size_t cnt, loff_t *off)
{
	struct mpu9250_dev *dev = filp->private_data;
	signed int data[4];
	int ret;

	if (cnt < sizeof(data))
		return -EINVAL;

	mutex_lock(&dev->lock);
	ret = mpu9250_readdata(dev);
	if (ret == 0) {
		data[0] = dev->acc_x;
		data[1] = dev->acc_y;
		data[2] = dev->acc_z;
		data[3] = dev->temp;
	}
	mutex_unlock(&dev->lock);

	if (ret)
		return ret;

	if (copy_to_user(buf, data, sizeof(data)))
		return -EFAULT;

	return sizeof(data);
}

static int mpu9250_release(struct inode *inode, struct file *filp)
{
	return 0;
}

static const struct file_operations mpu9250_ops = {
	.owner = THIS_MODULE,
	.open = mpu9250_open,
	.read = mpu9250_read,
	.release = mpu9250_release,
};

static int mpu9250_probe(struct spi_device *spi)
{
	struct mpu9250_dev *dev;
	int ret;

	dev_info(&spi->dev, "MPU9250 probe start: bus=%d cs=%d\n",
		 spi->master->bus_num, spi->chip_select);

	dev = devm_kzalloc(&spi->dev, sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;

	dev->spi = spi;
	mutex_init(&dev->lock);

	/* 1、配置 SPI 模式与速率，初始化 regmap_spi */
	spi->mode = SPI_MODE_0;
	spi->bits_per_word = 8;
	if (!spi->max_speed_hz)
		spi->max_speed_hz = 1000000;
	ret = spi_setup(spi);
	if (ret) {
		dev_err(&spi->dev, "spi_setup failed: %d\n", ret);
		return ret;
	}

	dev->regmap = devm_regmap_init_spi(spi, &mpu9250_regmap_cfg);
	if (IS_ERR(dev->regmap))
		return PTR_ERR(dev->regmap);

	/* 2、初始化 MPU9250 寄存器并校验芯片 ID */
	ret = mpu9250_reginit(dev);
	if (ret) {
		dev_err(&spi->dev, "MPU9250 reginit failed: %d\n", ret);
		return ret;
	}

	/* 3、申请设备号与注册字符设备 */
	ret = alloc_chrdev_region(&dev->devid, 0, MPU9250_CNT, MPU9250_NAME);
	if (ret) {
		dev_err(&spi->dev, "alloc_chrdev_region failed: %d\n", ret);
		return ret;
	}

	cdev_init(&dev->cdev, &mpu9250_ops);
	dev->cdev.owner = THIS_MODULE;
	ret = cdev_add(&dev->cdev, dev->devid, MPU9250_CNT);
	if (ret)
		goto err_region;

	dev->class = class_create(THIS_MODULE, MPU9250_NAME);
	if (IS_ERR(dev->class)) {
		ret = PTR_ERR(dev->class);
		goto err_cdev;
	}

	dev->device = device_create(dev->class, NULL, dev->devid, NULL, MPU9250_NAME);
	if (IS_ERR(dev->device)) {
		ret = PTR_ERR(dev->device);
		goto err_class;
	}

	spi_set_drvdata(spi, dev);
	dev_info(&spi->dev, "MPU9250 driver probed, /dev/%s created\n", MPU9250_NAME);
	return 0;

err_class:
	class_destroy(dev->class);
err_cdev:
	cdev_del(&dev->cdev);
err_region:
	unregister_chrdev_region(dev->devid, MPU9250_CNT);
	return ret;
}

static int mpu9250_remove(struct spi_device *spi)
{
	struct mpu9250_dev *dev = spi_get_drvdata(spi);

	device_destroy(dev->class, dev->devid);
	class_destroy(dev->class);
	cdev_del(&dev->cdev);
	unregister_chrdev_region(dev->devid, MPU9250_CNT);
	regmap_write(dev->regmap, MPU9250_PWR_MGMT_1, 0x40);	/* 进入休眠 */
	spi_set_drvdata(spi, NULL);

	return 0;
}

static const struct spi_device_id mpu9250_id[] = {
	{ "mpu9250", 0 },
	{}
};
MODULE_DEVICE_TABLE(spi, mpu9250_id);

static const struct of_device_id mpu9250_of_match[] = {
	{ .compatible = "alientek,mpu9250" },
	{ /* Sentinel */ }
};
MODULE_DEVICE_TABLE(of, mpu9250_of_match);

static struct spi_driver mpu9250_driver = {
	.probe = mpu9250_probe,
	.remove = mpu9250_remove,
	.driver = {
		.owner = THIS_MODULE,
		.name = "mpu9250",
		.of_match_table = mpu9250_of_match,
	},
	.id_table = mpu9250_id,
};
module_spi_driver(mpu9250_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("fkh");
MODULE_DESCRIPTION("MPU9250 SPI driver (regmap_spi)");
