/*beep驱动*/
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/gpio/consumer.h>

#define BEEP_NAME   "beep"
#define BEEP_CNT    1
#define BEEP_OFF    0
#define BEEP_ON     1

struct beep_dev {
	dev_t devid;
	struct cdev cdev;               /* 值成员，不要写成指针 */
	struct class *class;
	struct device *device;
	struct gpio_desc *beep_gpio;    /* gpiod 描述符 */
};

static int beep_open(struct inode *inode, struct file *filp)
{
	struct beep_dev *dev = container_of(inode->i_cdev, struct beep_dev, cdev);

	filp->private_data = dev;
	return 0;
}

static ssize_t beep_write(struct file *filp, const char __user *buf, size_t cnt, loff_t *off)
{
	struct beep_dev *dev = filp->private_data;
	char val;

	if (cnt == 0)
		return 0;

	if(copy_from_user(&val,buf,1)){
        return -EFAULT;
    }
    if(val == BEEP_ON){
        gpiod_set_value(dev->beep_gpio,1);
    }
    else if(val == BEEP_OFF){
        gpiod_set_value(dev->beep_gpio,0);
    }
	return cnt;
}

static const struct file_operations beep_fops = {
	.owner = THIS_MODULE,
	.open  = beep_open,
	.write = beep_write,
};

static int beep_probe(struct platform_device *pdev)
{
	struct beep_dev *dev;
	int ret;

	dev = devm_kzalloc(&pdev->dev, sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;

	/* 1. 从设备树获取 bp-gpio / bp-gpios，初始设为逻辑关闭(不响) */
	dev->beep_gpio = devm_gpiod_get(&pdev->dev, "bp", GPIOD_OUT_LOW);
	if (IS_ERR(dev->beep_gpio)) {
		ret = PTR_ERR(dev->beep_gpio);
		dev_err(&pdev->dev, "get bp gpio failed: %d\n", ret);
		return ret;
	}

	/* 2. 申请设备号并注册字符设备 */
	ret = alloc_chrdev_region(&dev->devid, 0, BEEP_CNT, BEEP_NAME);
	if (ret < 0) {
		dev_err(&pdev->dev, "alloc_chrdev_region failed: %d\n", ret);
		return ret;
	}

	cdev_init(&dev->cdev, &beep_fops);
	dev->cdev.owner = THIS_MODULE;
	ret = cdev_add(&dev->cdev, dev->devid, BEEP_CNT);
	if (ret < 0)
		goto err_unregister;

	dev->class = class_create(THIS_MODULE, BEEP_NAME);
	if (IS_ERR(dev->class)) {
		ret = PTR_ERR(dev->class);
		goto err_cdev;
	}

	dev->device = device_create(dev->class, &pdev->dev,
				    dev->devid, NULL, BEEP_NAME);
	if (IS_ERR(dev->device)) {
		ret = PTR_ERR(dev->device);
		goto err_class;
	}

	platform_set_drvdata(pdev, dev);
	return 0;

err_class:
	class_destroy(dev->class);
err_cdev:
	cdev_del(&dev->cdev);
err_unregister:
	unregister_chrdev_region(dev->devid, BEEP_CNT);
	return ret;
}

static int beep_remove(struct platform_device *pdev)
{
	struct beep_dev *dev = platform_get_drvdata(pdev);

	gpiod_set_value(dev->beep_gpio, BEEP_OFF);      /* 卸载前关闭蜂鸣器 */
	device_destroy(dev->class, dev->devid);
	class_destroy(dev->class);
	cdev_del(&dev->cdev);
	unregister_chrdev_region(dev->devid, BEEP_CNT);
	return 0;
}

static const struct of_device_id beep_of_match[] = {
	{ .compatible = "alientek,beep" },
	{ /* Sentinel */ }
};
MODULE_DEVICE_TABLE(of, beep_of_match);

static struct platform_driver beep_driver = {
	.driver = {
		.name           = BEEP_NAME,
		.of_match_table = beep_of_match,
	},
	.probe  = beep_probe,
	.remove = beep_remove,
};
module_platform_driver(beep_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("fkh");
MODULE_DESCRIPTION("Beep gpiod platform driver");