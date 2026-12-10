#ifndef BATTUI_DATA_MODEL_H
#define BATTUI_DATA_MODEL_H

#include <stdbool.h>
#include <stdint.h>

#define MAX_RECENT_EVENTS 3
#define EVENT_TEXT_LEN    32

typedef enum {
	DATA_SRC_DEMO = 0,
	DATA_SRC_LOCAL_IMU,
	DATA_SRC_SOCKET,
} data_src_mode_t;

typedef struct {
	char ts[12];
	char type[16];
	int32_t val;
} ecu_event_t;

typedef struct {
	double voltage_v;
	double raw_voltage_v;
	double current_a;
	double power_w;
	int soc;

	double board_temp_c;
	double accel_g;
	char motion[16];     /* PARKED / DRIVING / CRASH */
	char status[16];     /* INIT / NORMAL / CHARGING / DISCHARGING / WEAK / CUTOFF / FAULT */

	int relay;           /* 1=ON, 0=CUTOFF */
	int ign_on;          /* 1=ON, 0=OFF */
	char can_state[20];  /* ERROR-ACTIVE / BUS-OFF / SIMULATED */
	uint32_t can_tx;
	uint32_t can_rx;
	uint32_t seq;
	uint32_t irq_count;
	uint32_t events;

	int recent_count;
	ecu_event_t recent_events[MAX_RECENT_EVENTS];

	data_src_mode_t src_mode;
	bool imu_online;
	bool beep_online;
	uint32_t uptime_sec;
} ecu_telemetry_t;

void data_model_init(void);
void data_model_get(ecu_telemetry_t *out);
void data_model_set(const ecu_telemetry_t *in);
void data_model_push_event(ecu_telemetry_t *st, const char *type, int32_t val);

int data_source_start(const char *sock_path, bool force_local, bool force_demo);
void data_source_stop(void);

void data_source_toggle_relay(void);
void data_source_clear_alerts(void);
void data_source_toggle_demo(void);

#endif /* BATTUI_DATA_MODEL_H */
