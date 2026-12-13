#ifndef __BATTMON_UAPI_H__
#define __BATTMON_UAPI_H__

#include <linux/types.h>
#include <linux/ioctl.h>

enum battmon_status {
	BM_INIT = 0,
	BM_NORMAL,
	BM_CHARGING,
	BM_DISCHARGING,
	BM_WEAK,
	BM_CUTOFF,
	BM_FAULT,
};

#define BM_EV_WEAK          (1U << 0)
#define BM_EV_UNDER         (1U << 1)
#define BM_EV_RECOVER       (1U << 2)
#define BM_EV_OVER          (1U << 3)
#define BM_EV_SENSOR_FAULT  (1U << 4)

struct battmon_state {
	__s32 voltage_mv;       /* EMA 滤波后电压 */
	__s32 raw_voltage_mv;   /* 原始电压（用于启动跌落判定） */
	__s32 current_ma;       /* 正=充电，负=放电 */
	__s32 power_mw;
	__u8  status;
	__u8  relay;            /* 1=吸合, 0=断开 */
	__u16 reserved;
	__u32 events;           /* 事件位图 */
	__u32 seq;              /* 每次更新递增，用于 read/poll 唤醒判定 */
	__u64 ts_ns;            /* 挂钟时间戳，供日志使用 */
};

struct battmon_thresholds {
	__s32 low_mv;           /* 默认 11800 */
	__s32 recover_mv;       /* 默认 12800 */
	__s32 crank_mv;         /* 默认 9500  */
	__s32 over_mv;          /* 默认 15000 */
};

#define BATTMON_IOC_MAGIC       'B'
#define BATTMON_IOC_GET_STATE   _IOR(BATTMON_IOC_MAGIC, 0, struct battmon_state)
#define BATTMON_IOC_SET_THRESH  _IOW(BATTMON_IOC_MAGIC, 1, struct battmon_thresholds)
#define BATTMON_IOC_CLEAR_EVENT _IO (BATTMON_IOC_MAGIC, 2)
#define BATTMON_IOC_SET_RELAY   _IOW(BATTMON_IOC_MAGIC, 3, int) /* -1自动 0断 1吸 */

#endif