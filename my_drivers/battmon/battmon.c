// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/i2c.h>
#include <linux/regmap.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/workqueue.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/ktime.h>
#include <linux/of.h>
#include <linux/delay.h>
#include "battmon_uapi.h"

#define BATTMON_NAME	"battmon"

/* INA226 寄存器地址 */
#define INA226_REG_CONFIG          0x00 /* 配置寄存器 */
#define INA226_REG_SHUNT_VOLTAGE   0x01 /* 分流电压寄存器 */
#define INA226_REG_BUS_VOLTAGE     0x02 /* 总线电压寄存器 */
#define INA226_REG_POWER           0x03 /* 功率寄存器 */
#define INA226_REG_CURRENT         0x04 /* 电流寄存器 */
#define INA226_REG_CALIBRATION     0x05 /* 校准寄存器 */
#define INA226_REG_MASK_ENABLE     0x06 /* 使能掩码寄存器 */
#define INA226_REG_ALERT_LIMIT     0x07 /* 警告限制寄存器 */
#define INA226_REG_MANUFACTURER_ID 0xFE /* 制造商ID寄存器 */
#define INA226_REG_DIE_ID          0xFF /* 芯片ID寄存器 */

/* 补回缺失的掩码位定义 */
#define INA226_MASK_BOL            BIT(13)
#define INA226_MASK_AFF            BIT(4)
#define INA226_MASK_LEN            BIT(0)

/* 内部保护状态机 */
enum battmon_fsm {
	FSM_RUN = 0,     /* 正常运行（继电器吸合） */
	FSM_CRANK_MASK,  /* 打火跌落后的 8s 屏蔽期（继电器吸合，不判欠压） */
	FSM_UNDER_CUT,   /* 欠压切断态（继电器断开，等回差恢复） */
	FSM_OVER_CUT,    /* 过压锁存态（继电器断开，等回落恢复） */
};

/* 核心数据结构 */
struct battmon_dev {
	dev_t devid;
	struct i2c_client *client;
	struct regmap *regmap;
	struct gpio_desc *load_gpio;    /* 控制继电器 */
	int alert_irq;                  /* INA226 ALERT 外部中断号 */
	struct cdev cdev;
	struct class *class;
	struct device *device;
	struct mutex lock;              /* 保护 I2C、GPIO、阈值、状态机 */
	spinlock_t spinlock;            /* 仅极短时间保护 state 快照拷贝 */
	wait_queue_head_t wq;           /* 唤醒阻塞 read / poll */
	struct battmon_state state;
	struct delayed_work work;
	/* 保护阈值 & 采样周期 */
	struct battmon_thresholds th;
	u32 sample_ms;
	int relay_manual;               /* -1=自动, 0=强断, 1=强吸 */
	/* 状态机内部计时 */
	u64 boot_ns;                    /* probe 时刻，用于前 2s 上电屏蔽窗 */
	enum battmon_fsm fsm;           /* 内部保护状态机 */
	u32 hold_ms;                    /* 当前状态计时累加器 (ms) */
	u32 crank_ms;                   /* 打火跌落 200ms 计时累加器 (ms) */
	/* 调试统计（通过 sysfs 暴露） */
	u64 samples, irq_count, i2c_errors, cut_count;
};

struct battmon_client {
	struct battmon_dev *dev;
	u32 last_seq;
};

static const struct regmap_config ina226_regmap_cfg = {
	.reg_bits = 8,
	.val_bits = 16,
	.max_register = 0xFF,
	.val_format_endian = REGMAP_ENDIAN_BIG, /* INA226 寄存器是大端序 */
};

/* 硬件初始化 */
static int battmon_hw_set_alert_locked(struct battmon_dev *dev)
{
	int ret;
	u32 limit_raw = (dev->th.over_mv * 4) / 5; /* 1.25mV/LSB */

	ret = regmap_write(dev->regmap, INA226_REG_ALERT_LIMIT, limit_raw);
	if (ret) {
		dev_err(&dev->client->dev, "Failed to set alert limit: %d\n", ret);
		return ret;
	}
	/* 使能总线过压 BOL + 锁存 LEN，触发后拉低 ALERT 直到读 0x06 */
	return regmap_write(dev->regmap, INA226_REG_MASK_ENABLE,
			    INA226_MASK_BOL | INA226_MASK_LEN);
}

static int battmon_hw_init(struct battmon_dev *dev)
{
	unsigned int mfg = 0, die = 0;
	int ret;

	ret = regmap_read(dev->regmap, INA226_REG_MANUFACTURER_ID, &mfg);
	if (ret || mfg != 0x5449) {
		dev_err(&dev->client->dev, "Invalid manufacturer ID: 0x%04x (ret=%d)\n", mfg, ret);
		return ret ? ret : -ENODEV;
	}
	ret = regmap_read(dev->regmap, INA226_REG_DIE_ID, &die);
	if (ret || (die & 0xFFF0) != 0x2260) {
		dev_err(&dev->client->dev, "Invalid die ID: 0x%04x (ret=%d)\n", die, ret);
		return ret ? ret : -ENODEV;
	}
	/* AVG = 4, 1.1ms 采样时间，连续模式(~8.8ms一轮) */
	ret = regmap_write(dev->regmap, INA226_REG_CONFIG, 0x4327);
	if (ret)
		return ret;
	/* 校准寄存器：0.01Ω + 1mA/LSB -> 512 (0x0200) */
	ret = regmap_write(dev->regmap, INA226_REG_CALIBRATION, 0x0200);
	if (ret)
		return ret;
	/* 使能 ALERT */
	return battmon_hw_set_alert_locked(dev);
}

/* 快路径：ALERT 线程化中断 */
static irqreturn_t battmon_alert_irq(int irq, void *data)
{
	struct battmon_dev *dev = data;
	unsigned int mask_val = 0, vbus_raw = 0;
	s32 mv;
	bool should_cut = false;
	unsigned long flags;

	mutex_lock(&dev->lock);

	/* 1. 读 0x06 清锁存并确认 AFF 位 */
	if (regmap_read(dev->regmap, INA226_REG_MASK_ENABLE, &mask_val) != 0 ||
	    !(mask_val & INA226_MASK_AFF))
		goto out_unlock;

	regmap_read(dev->regmap, INA226_REG_BUS_VOLTAGE, &vbus_raw);
	mv = ((s32)vbus_raw * 5) / 4;

	/* 2. 分级防尖峰判断（避开开机前 2s 浪涌，已在过压锁存态时不重复 msleep(20)） */
	if (dev->fsm == FSM_OVER_CUT) {
		dev->hold_ms = 0;
	} else if (ktime_get_ns() - dev->boot_ns >= 2ULL * NSEC_PER_SEC) {
		if (mv >= dev->th.over_mv + 1500) {
			/* 极端高压 (>=16.5V)：毫秒级零延迟直切 */
			should_cut = true;
		} else if (mv >= dev->th.over_mv) {
			/* 临界过压 (15.0~16.5V)：20ms 二次复核滤除瞬态毛刺 */
			msleep(20);
			if (regmap_read(dev->regmap, INA226_REG_BUS_VOLTAGE, &vbus_raw) == 0) {
				mv = ((s32)vbus_raw * 5) / 4;
				if (mv >= dev->th.over_mv)
					should_cut = true;
			}
		}
	}

	/* 3. 确认过压后立刻切继电器并切入 FSM_OVER_CUT */
	if (should_cut) {
		if (dev->state.relay != 0)
			gpiod_set_value_cansleep(dev->load_gpio, 0);
		dev->fsm = FSM_OVER_CUT;
		dev->hold_ms = 0;
		dev->crank_ms = 0;
		dev->cut_count++;
	}

	/* 4. 同步更新快照（连同 voltage_mv 和 relay 一起更新） */
	spin_lock_irqsave(&dev->spinlock, flags);
	dev->irq_count++;
	dev->state.raw_voltage_mv = mv;
	dev->state.voltage_mv = mv;
	if (should_cut) {
		dev->state.relay = 0;
		dev->state.status = BM_CUTOFF;
		dev->state.events |= BM_EV_OVER;
	}
	dev->state.ts_ns = ktime_get_real_ns();
	dev->state.seq++;
	spin_unlock_irqrestore(&dev->spinlock, flags);

	wake_up_interruptible(&dev->wq);

out_unlock:
	mutex_unlock(&dev->lock);
	return IRQ_HANDLED;
}

/* 慢路径采样，50ms 循环回调 delayed_work */
static void battmon_work_fn(struct work_struct *work)
{
	struct battmon_dev *dev = container_of(work, struct battmon_dev, work.work);
	unsigned int v_raw = 0, i_raw = 0, p_raw = 0;
	unsigned long flags;
	s32 raw_mv, filt_mv, ma, mw;
	u32 new_events = 0;
	u8 new_relay = 1, new_status;
	int ret;

	mutex_lock(&dev->lock);
	ret = regmap_read(dev->regmap, INA226_REG_BUS_VOLTAGE, &v_raw);
	if (!ret)
		ret = regmap_read(dev->regmap, INA226_REG_CURRENT, &i_raw);
	if (!ret)
		ret = regmap_read(dev->regmap, INA226_REG_POWER, &p_raw);
	if (ret < 0) {
		dev->i2c_errors++;
		if (dev->i2c_errors >= 3) {
			spin_lock_irqsave(&dev->spinlock, flags);
			dev->state.status = BM_FAULT;
			dev->state.events |= BM_EV_SENSOR_FAULT;
			dev->state.seq++;
			spin_unlock_irqrestore(&dev->spinlock, flags);
		}
		goto out_unlock;
	}

	raw_mv = ((s32)v_raw * 5) / 4;
	ma = -(s16)i_raw;      /* 放电为负、充电为正 */
	mw = (s32)p_raw * 25;

	/* EMA 软件一阶滤波 (a = 0.2) */
	filt_mv = dev->state.voltage_mv ?
		  (dev->state.voltage_mv + ((raw_mv - dev->state.voltage_mv) * 2) / 10) :
		  raw_mv;

	/* ==================== 状态机保护逻辑 ==================== */
	switch (dev->fsm) {
	case FSM_RUN:
		new_relay = 1;

		/* 1) 打火跌落检测：raw_mv < 9.5V 满 200ms -> 进入 8s 屏蔽态 */
		if (raw_mv < dev->th.crank_mv) {
			dev->crank_ms += dev->sample_ms;
			if (dev->crank_ms >= 200) {
				dev->fsm = FSM_CRANK_MASK;
				dev->hold_ms = 0;
				dev->crank_ms = 0;
				new_events |= BM_EV_WEAK;
				break;
			}
		} else {
			dev->crank_ms = 0;
		}

		/* 2) 欠压检测：filt_mv < 11.8V 满 30s -> 进入欠压切断态 */
		if (dev->relay_manual != 0 && filt_mv < dev->th.low_mv) {
			dev->hold_ms += dev->sample_ms;
			if (dev->hold_ms >= 30000) {
				dev->fsm = FSM_UNDER_CUT;
				dev->hold_ms = 0;
				new_relay = 0;
				dev->cut_count++;
				new_events |= BM_EV_UNDER;
			}
		} else {
			dev->hold_ms = 0;
		}
		break;

	case FSM_CRANK_MASK:
		new_relay = 1;
		dev->hold_ms += dev->sample_ms;

		/* 8s 打火屏蔽窗到期 */
		if (dev->hold_ms >= 8000) {
			dev->hold_ms = 0;
			if (dev->relay_manual != 0 && raw_mv < dev->th.crank_mv) {
				/* 超过 8s 仍低于 9.5V：判定为严重亏电（非打火），直接切断保护 */
				dev->fsm = FSM_UNDER_CUT;
				new_relay = 0;
				dev->cut_count++;
				new_events |= BM_EV_UNDER;
			} else {
				/* 电压已抬回 9.5V 以上：打火结束，回到正常运行态 */
				dev->fsm = FSM_RUN;
			}
		}
		break;	

	case FSM_UNDER_CUT:
		new_relay = 0;

		/* 欠压回差恢复：filt_mv > 12.8V 满 10s -> 恢复供电 */
		if (filt_mv > dev->th.recover_mv) {
			dev->hold_ms += dev->sample_ms;
			if (dev->hold_ms >= 10000) {
				dev->fsm = FSM_RUN;
				dev->hold_ms = 0;
				new_relay = 1;
				new_events |= BM_EV_RECOVER;
			}
		} else {
			dev->hold_ms = 0;
		}
		break;

	case FSM_OVER_CUT:
		new_relay = 0;

		/* 过压回差恢复：filt_mv <= (over_mv - 800mV) 满 5s -> 恢复供电 */
		if (filt_mv <= dev->th.over_mv - 800) {
			dev->hold_ms += dev->sample_ms;
			if (dev->hold_ms >= 5000) {
				dev->fsm = FSM_RUN;
				dev->hold_ms = 0;
				new_relay = 1;
				new_events |= BM_EV_RECOVER;
			}
		} else {
			dev->hold_ms = 0;
		}
		break;
	}

	/*
	 * 手动控制优先级：
	 * - relay_manual == 0（人工关断 / 碰撞切断）：永远保持断开，绝不自动吸回
	 * - relay_manual == 1（人工强吸）：仅在未过压时生效，过压保护优先级最高
	 * - relay_manual == -1（自动模式）：完全服从上面状态机结果
	 */
	if (dev->relay_manual == 0)
		new_relay = 0;
	else if (dev->relay_manual == 1 && dev->fsm != FSM_OVER_CUT)
		new_relay = 1;

	if (new_relay != dev->state.relay)
		gpiod_set_value_cansleep(dev->load_gpio, new_relay);	/*在里执行状态机出来的结果，更新继电器状态，状态机之后还要走一遍
																手动控制优先级，手动控制优先与自动状态机*/

	if (new_relay == 0) {
		new_status = BM_CUTOFF;       /* 优先级 1：继电器已断开 -> 切断保护态 */
	} else if (dev->fsm == FSM_CRANK_MASK) {
		new_status = BM_WEAK;         /* 优先级 2：8s 启动屏蔽期内 -> 弱电瓶态 */
	} else if (ma > 100) {
		new_status = BM_CHARGING;     /* 优先级 3：电流 > +100mA -> 充电中 */
	} else if (ma < -100) {
		new_status = BM_DISCHARGING;  /* 优先级 4：电流 < -100mA -> 放电中 */
	} else {
		new_status = BM_NORMAL;       /* 优先级 5：静置正常 */
	}

	spin_lock_irqsave(&dev->spinlock, flags);
	dev->samples++;
	dev->i2c_errors = 0;
	dev->state.raw_voltage_mv = raw_mv;
	dev->state.voltage_mv = filt_mv;
	dev->state.current_ma = ma;
	dev->state.power_mw = mw;
	dev->state.relay = new_relay;
	dev->state.status = new_status;
	dev->state.events |= new_events;
	dev->state.ts_ns = ktime_get_real_ns();
	dev->state.seq++;
	spin_unlock_irqrestore(&dev->spinlock, flags);

out_unlock:
	mutex_unlock(&dev->lock);
	wake_up_interruptible(&dev->wq);
	schedule_delayed_work(&dev->work, msecs_to_jiffies(dev->sample_ms));
}

/* 字符设备 */
static int battmon_open(struct inode *inode, struct file *filp)
{
	struct battmon_dev *dev = container_of(inode->i_cdev, struct battmon_dev, cdev);
	struct battmon_client *client = kzalloc(sizeof(*client), GFP_KERNEL);

	if (!client)
		return -ENOMEM;
	client->dev = dev;
	filp->private_data = client;
	return 0;
}

static int battmon_release(struct inode *inode, struct file *filp)
{
	struct battmon_client *client = filp->private_data;

	kfree(client);
	return 0;
}

static ssize_t battmon_read(struct file *filp, char __user *buf, size_t count, loff_t *f_pos)
{
	struct battmon_client *client = filp->private_data;
	struct battmon_dev *dev = client->dev;
	unsigned long flags;
	struct battmon_state st;
	int ret;

	if (count < sizeof(st))
		return -EINVAL;

	if (!(filp->f_flags & O_NONBLOCK)) {
		ret = wait_event_interruptible(dev->wq,
					       READ_ONCE(dev->state.seq) != client->last_seq);
		if (ret)
			return ret;
	}

	spin_lock_irqsave(&dev->spinlock, flags);
	if ((filp->f_flags & O_NONBLOCK) && dev->state.seq == client->last_seq) {
		spin_unlock_irqrestore(&dev->spinlock, flags);
		return -EAGAIN;
	}
	st = dev->state;
	client->last_seq = st.seq;
	spin_unlock_irqrestore(&dev->spinlock, flags);

	if (copy_to_user(buf, &st, sizeof(st)))
		return -EFAULT;
	return sizeof(st);
}

/* 拆回正确的 battmon_poll */
static __poll_t battmon_poll(struct file *filp, struct poll_table_struct *wait)
{
	struct battmon_client *client = filp->private_data;
	struct battmon_dev *dev = client->dev;

	poll_wait(filp, &dev->wq, wait);
	return (READ_ONCE(dev->state.seq) != client->last_seq) ? (EPOLLIN | EPOLLRDNORM) : 0;
}

/* 独立的 battmon_ioctl */
static long battmon_ioctl(struct file *filp, unsigned int cmd, unsigned long arg)
{
	struct battmon_client *client = filp->private_data;
	struct battmon_dev *dev = client->dev;
	struct battmon_thresholds th;
	struct battmon_state st;
	unsigned long flags;
	int val;

	switch (cmd) {
	case BATTMON_IOC_GET_STATE:
		spin_lock_irqsave(&dev->spinlock, flags);
		st = dev->state;
		spin_unlock_irqrestore(&dev->spinlock, flags);
		return copy_to_user((void __user *)arg, &st, sizeof(st)) ? -EFAULT : 0;

	case BATTMON_IOC_SET_THRESH:
		if (copy_from_user(&th, (void __user *)arg, sizeof(th)))
			return -EFAULT;
		mutex_lock(&dev->lock);
		dev->th = th;
		battmon_hw_set_alert_locked(dev); /* 同步更新芯片过压门限 */
		mutex_unlock(&dev->lock);
		return 0;

	case BATTMON_IOC_SET_RELAY:
		if (copy_from_user(&val, (void __user *)arg, sizeof(val)))
			return -EFAULT;
		mutex_lock(&dev->lock);
		dev->relay_manual = (val < 0) ? -1 : (val ? 1 : 0);
		if (dev->relay_manual == 0 ||
		    (dev->relay_manual == 1 && dev->fsm != FSM_OVER_CUT)) {
			gpiod_set_value_cansleep(dev->load_gpio, dev->relay_manual);
			spin_lock_irqsave(&dev->spinlock, flags);
			dev->state.relay = dev->relay_manual;
			dev->state.seq++;
			spin_unlock_irqrestore(&dev->spinlock, flags);
			wake_up_interruptible(&dev->wq);
		}
		mutex_unlock(&dev->lock);
		return 0;

	case BATTMON_IOC_CLEAR_EVENT:
		spin_lock_irqsave(&dev->spinlock, flags);
		dev->state.events = 0;
		dev->state.seq++;
		spin_unlock_irqrestore(&dev->spinlock, flags);
		wake_up_interruptible(&dev->wq);
		return 0;

	default:
		return -ENOTTY;
	}
}

static const struct file_operations battmon_fops = {
	.owner          = THIS_MODULE,
	.open           = battmon_open,
	.release        = battmon_release,
	.read           = battmon_read,
	.poll           = battmon_poll,
	.unlocked_ioctl = battmon_ioctl,
};

static int battmon_probe(struct i2c_client *client, const struct i2c_device_id *id)
{
	struct battmon_dev *dev;
	int ret;

	dev = devm_kzalloc(&client->dev, sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;

	dev->client = client;
	dev->relay_manual = -1;
	dev->sample_ms = 50;
	dev->th = (struct battmon_thresholds){ 11800, 12800, 9500, 15000 };
	mutex_init(&dev->lock);
	spin_lock_init(&dev->spinlock);
	init_waitqueue_head(&dev->wq);
	/*初始化上电时间戳，作为前 2s 上电屏蔽窗的参考*/
	dev->boot_ns = ktime_get_ns();
	/* 1. 初始化 regmap_i2c 与硬件 */
	dev->regmap = devm_regmap_init_i2c(client, &ina226_regmap_cfg);
	if (IS_ERR(dev->regmap)) {
		dev_err(&client->dev, "Failed to initialize regmap: %ld\n", PTR_ERR(dev->regmap));
		return PTR_ERR(dev->regmap);
	}
	ret = battmon_hw_init(dev);
	if (ret) {
		dev_err(&client->dev, "Failed to initialize hardware: %d\n", ret);
		return ret;
	}

	/* 2. 获取 load_gpio */
	dev->load_gpio = devm_gpiod_get(&client->dev, "load", GPIOD_OUT_HIGH);
	if (IS_ERR(dev->load_gpio)) {
		dev_err(&client->dev, "Failed to get load_gpio: %ld\n", PTR_ERR(dev->load_gpio));
		return PTR_ERR(dev->load_gpio);
	}
	dev->state.relay = 1;

	/* 3. 注册 /dev/battmon 字符设备 */
	ret = alloc_chrdev_region(&dev->devid, 0, 1, BATTMON_NAME);
	if (ret)
		return ret;

	cdev_init(&dev->cdev, &battmon_fops);
	dev->cdev.owner = THIS_MODULE;
	ret = cdev_add(&dev->cdev, dev->devid, 1);
	if (ret)
		goto err_region;

	dev->class = class_create(THIS_MODULE, BATTMON_NAME);
	if (IS_ERR(dev->class)) {
		ret = PTR_ERR(dev->class);
		goto err_cdev;
	}

	dev->device = device_create(dev->class, &client->dev, dev->devid, NULL, BATTMON_NAME);
	if (IS_ERR(dev->device)) {
		ret = PTR_ERR(dev->device);
		goto err_class;
	}

	i2c_set_clientdata(client, dev);

	/* 4. 注册 ALERT 中断并启动 50ms 周期采样 */
	dev->alert_irq = client->irq;
	if (dev->alert_irq > 0) {
		ret = devm_request_threaded_irq(&client->dev, dev->alert_irq, NULL,
						battmon_alert_irq,
						IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
						"battmon-alert", dev);
		if (ret) {
			dev_err(&client->dev, "Failed to request irq %d: %d\n",
				dev->alert_irq, ret);
			goto err_device;
		}
	}

	INIT_DELAYED_WORK(&dev->work, battmon_work_fn);
	schedule_delayed_work(&dev->work, 0);
	return 0;

err_device:
	device_destroy(dev->class, dev->devid);
err_class:
	class_destroy(dev->class);
err_cdev:
	cdev_del(&dev->cdev);
err_region:
	unregister_chrdev_region(dev->devid, 1);
	return ret;
}

static int battmon_remove(struct i2c_client *client)
{
	struct battmon_dev *dev = i2c_get_clientdata(client);

	/* 先停中断和 work，再删 /dev 节点，最后断继电器 */
	if (dev->alert_irq > 0)
		disable_irq(dev->alert_irq);
	cancel_delayed_work_sync(&dev->work);
	device_destroy(dev->class, dev->devid);
	class_destroy(dev->class);
	cdev_del(&dev->cdev);
	unregister_chrdev_region(dev->devid, 1);
	gpiod_set_value_cansleep(dev->load_gpio, 0);
	return 0;
}

static const struct of_device_id device_id[] = {
	{ .compatible = "alientek,ina226-battmon" },
	{}
};
MODULE_DEVICE_TABLE(of, device_id);

static const struct i2c_device_id id_table[] = {
	{ "ina226-battmon", 0 },
	{}
};
MODULE_DEVICE_TABLE(i2c, id_table);

static struct i2c_driver battmon_driver = {
	.driver = {
		.name           = "ina226-battmon",
		.of_match_table = device_id,
	},
	.probe    = battmon_probe,
	.remove   = battmon_remove,
	.id_table = id_table,
};
module_i2c_driver(battmon_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("fkh");
MODULE_DESCRIPTION("INA226 battery monitor driver");