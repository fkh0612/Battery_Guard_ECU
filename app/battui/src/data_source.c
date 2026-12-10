#define _GNU_SOURCE
#include "data_model.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MPU9250_DEV_PATH    "/dev/mpu9250"
#define BEEP_DEV_PATH       "/dev/beep"
#define ACCEL_LSB_PER_G     4096.0
#define CRASH_THRESH_G      3.0
#define JERK_DRIVE_THRESH_G 0.12

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static ecu_telemetry_t g_telemetry;
static pthread_t g_thread;
static volatile int g_running = 0;

static char g_sock_path[108] = "/run/battmon.sock";
static bool g_force_local = false;
static volatile bool g_force_demo = false;

/* Touch command state protected by g_lock */
static int g_active_sock_fd = -1;
static int g_manual_relay = -1; /* -1=auto, 0=forced OFF, 1=forced ON */
static bool g_req_clear_alerts = false;
static bool g_sync_events_from_global = false;

static uint64_t mono_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static void format_hhmmss(char *dst, size_t len)
{
	time_t now = time(NULL);
	struct tm tm_now;

	localtime_r(&now, &tm_now);
	snprintf(dst, len, "%02d:%02d:%02d", tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
}

void data_model_init(void)
{
	pthread_mutex_lock(&g_lock);
	memset(&g_telemetry, 0, sizeof(g_telemetry));
	g_telemetry.voltage_v = 12.62;
	g_telemetry.raw_voltage_v = 12.62;
	g_telemetry.current_a = -1.45;
	g_telemetry.power_w = 18.30;
	g_telemetry.soc = 82;
	g_telemetry.board_temp_c = 28.5;
	g_telemetry.accel_g = 1.00;
	snprintf(g_telemetry.motion, sizeof(g_telemetry.motion), "PARKED");
	snprintf(g_telemetry.status, sizeof(g_telemetry.status), "DISCHARGING");
	snprintf(g_telemetry.can_state, sizeof(g_telemetry.can_state), "STANDBY");
	g_telemetry.relay = 1;
	g_telemetry.src_mode = DATA_SRC_DEMO;
	pthread_mutex_unlock(&g_lock);
}

void data_model_get(ecu_telemetry_t *out)
{
	pthread_mutex_lock(&g_lock);
	*out = g_telemetry;
	pthread_mutex_unlock(&g_lock);
}

void data_model_set(const ecu_telemetry_t *in)
{
	pthread_mutex_lock(&g_lock);
	g_telemetry = *in;
	pthread_mutex_unlock(&g_lock);
}

void data_model_push_event(ecu_telemetry_t *st, const char *type, int32_t val)
{
	if (!st || !type)
		return;
	for (int i = MAX_RECENT_EVENTS - 1; i > 0; i--)
		st->recent_events[i] = st->recent_events[i - 1];

	format_hhmmss(st->recent_events[0].ts, sizeof(st->recent_events[0].ts));
	snprintf(st->recent_events[0].type, sizeof(st->recent_events[0].type), "%s", type);
	st->recent_events[0].val = val;
	if (st->recent_count < MAX_RECENT_EVENTS)
		st->recent_count++;
}

static void send_sock_json_locked(const char *json_line)
{
	if (g_active_sock_fd < 0 || !json_line)
		return;
	size_t len = strlen(json_line);
	ssize_t r = send(g_active_sock_fd, json_line, len, MSG_NOSIGNAL);
	(void)r;
}

void data_source_toggle_relay(void)
{
	pthread_mutex_lock(&g_lock);
	if (g_active_sock_fd >= 0) {
		const char *cmd = g_telemetry.relay ?
			"{\"cmd\": \"set_relay\", \"val\": \"off\"}\n" :
			"{\"cmd\": \"set_relay\", \"val\": \"on\"}\n";
		send_sock_json_locked(cmd);
	} else {
		int next = g_telemetry.relay ? 0 : 1;
		g_manual_relay = next;
		g_telemetry.relay = next;
		if (next == 0) {
			g_telemetry.current_a = 0.0;
			g_telemetry.power_w = 0.0;
			snprintf(g_telemetry.status, sizeof(g_telemetry.status), "CUTOFF");
			data_model_push_event(&g_telemetry, "MAN_OFF", 0);
		} else {
			snprintf(g_telemetry.status, sizeof(g_telemetry.status), "DISCHARGING");
			data_model_push_event(&g_telemetry, "MAN_ON", 1);
		}
		g_sync_events_from_global = true;
	}
	pthread_mutex_unlock(&g_lock);
}

void data_source_clear_alerts(void)
{
	pthread_mutex_lock(&g_lock);
	if (g_active_sock_fd >= 0) {
		send_sock_json_locked("{\"cmd\": \"clear_events\"}\n");
	} else {
		g_req_clear_alerts = true;
		g_manual_relay = -1;
		g_telemetry.relay = 1;
		g_telemetry.events = 0;
		g_telemetry.recent_count = 0;
		snprintf(g_telemetry.motion, sizeof(g_telemetry.motion), "PARKED");
		snprintf(g_telemetry.status, sizeof(g_telemetry.status), "NORMAL");
		data_model_push_event(&g_telemetry, "CLR", 0);
		g_sync_events_from_global = true;
	}
	pthread_mutex_unlock(&g_lock);
}

void data_source_toggle_demo(void)
{
	pthread_mutex_lock(&g_lock);
	g_force_demo = !g_force_demo;
	g_manual_relay = -1;
	data_model_push_event(&g_telemetry, g_force_demo ? "DEMO" : "LIVE", 0);
	g_sync_events_from_global = true;
	pthread_mutex_unlock(&g_lock);
}

/* ---------------- Lightweight JSON Line Parser ---------------- */

static const char *find_json_key(const char *json, const char *key)
{
	char pattern[64];

	snprintf(pattern, sizeof(pattern), "\"%s\"", key);
	const char *p = strstr(json, pattern);
	if (!p)
		return NULL;
	p += strlen(pattern);
	while (*p == ' ' || *p == '\t' || *p == ':')
		p++;
	return p;
}

static bool json_get_double(const char *json, const char *key, double *out)
{
	const char *p = find_json_key(json, key);

	if (!p)
		return false;
	char *end = NULL;
	double v = strtod(p, &end);
	if (end == p)
		return false;
	*out = v;
	return true;
}

static bool json_get_int(const char *json, const char *key, int *out)
{
	double v = 0;

	if (!json_get_double(json, key, &v))
		return false;
	*out = (int)llround(v);
	return true;
}

static bool json_get_string(const char *json, const char *key, char *out, size_t out_len)
{
	const char *p = find_json_key(json, key);

	if (!p || *p != '"')
		return false;
	p++;
	const char *q = strchr(p, '"');
	if (!q)
		return false;
	size_t n = (size_t)(q - p);
	if (n >= out_len)
		n = out_len - 1;
	memcpy(out, p, n);
	out[n] = '\0';
	return true;
}

static void parse_recent_events(const char *json, ecu_telemetry_t *st)
{
	const char *arr = find_json_key(json, "recent_events");

	if (!arr || *arr != '[')
		return;
	const char *end = strchr(arr, ']');
	if (!end)
		return;

	st->recent_count = 0;
	const char *cur = arr;
	while (cur < end && st->recent_count < MAX_RECENT_EVENTS) {
		const char *obj = strchr(cur, '{');
		if (!obj || obj >= end)
			break;
		const char *obj_end = strchr(obj, '}');
		if (!obj_end || obj_end > end)
			break;

		char sub[192];
		size_t n = (size_t)(obj_end - obj + 1);
		if (n >= sizeof(sub))
			n = sizeof(sub) - 1;
		memcpy(sub, obj, n);
		sub[n] = '\0';

		ecu_event_t *ev = &st->recent_events[st->recent_count];
		memset(ev, 0, sizeof(*ev));
		json_get_string(sub, "ts", ev->ts, sizeof(ev->ts));
		json_get_string(sub, "type", ev->type, sizeof(ev->type));
		int val = 0;
		json_get_int(sub, "val", &val);
		ev->val = val;
		if (ev->type[0] != '\0')
			st->recent_count++;

		cur = obj_end + 1;
	}
}

static void apply_socket_json(const char *line, ecu_telemetry_t *st, uint64_t start_ms)
{
	int iv = 0;
	double dv = 0;

	st->src_mode = DATA_SRC_SOCKET;
	st->uptime_sec = (uint32_t)((mono_ms() - start_ms) / 1000ULL);

	if (json_get_double(line, "voltage_v", &dv))
		st->voltage_v = dv;
	if (json_get_double(line, "raw_voltage_v", &dv))
		st->raw_voltage_v = dv;
	if (json_get_double(line, "current_a", &dv))
		st->current_a = dv;
	if (json_get_double(line, "power_w", &dv))
		st->power_w = dv;
	if (json_get_int(line, "soc", &iv))
		st->soc = iv;
	if (json_get_double(line, "board_temp_c", &dv))
		st->board_temp_c = dv;
	if (json_get_double(line, "accel_g", &dv))
		st->accel_g = dv;

	json_get_string(line, "motion", st->motion, sizeof(st->motion));
	json_get_string(line, "status", st->status, sizeof(st->status));
	json_get_string(line, "can_state", st->can_state, sizeof(st->can_state));

	if (json_get_int(line, "relay", &iv))
		st->relay = iv;
	if (json_get_int(line, "ign_on", &iv))
		st->ign_on = iv;
	if (json_get_int(line, "can_tx", &iv))
		st->can_tx = (uint32_t)iv;
	if (json_get_int(line, "can_rx", &iv))
		st->can_rx = (uint32_t)iv;
	if (json_get_int(line, "seq", &iv))
		st->seq = (uint32_t)iv;
	if (json_get_int(line, "irq_count", &iv))
		st->irq_count = (uint32_t)iv;
	if (json_get_int(line, "events", &iv))
		st->events = (uint32_t)iv;

	parse_recent_events(line, st);
}

static int connect_unix_socket(const char *path)
{
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);

	if (fd < 0)
		return -1;

	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", path);

	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* ---------------- Local Hardware (/dev/mpu9250 + /dev/beep) & Sim ---------------- */

static void beep_write_val(int beep_fd, uint8_t on)
{
	if (beep_fd >= 0) {
		ssize_t r = write(beep_fd, &on, 1);
		(void)r;
	}
}

typedef struct {
	int beep_fd;
	uint64_t next_step_ms;
	int step; /* 0=idle, 1..6=3 short beeps */
} beep_pattern_t;

static void beep_pattern_trigger(beep_pattern_t *bp)
{
	if (bp->beep_fd < 0 || bp->step != 0)
		return;
	bp->step = 1;
	bp->next_step_ms = 0;
}

static void beep_pattern_tick(beep_pattern_t *bp, uint64_t now_ms)
{
	if (bp->beep_fd < 0 || bp->step == 0)
		return;
	if (now_ms < bp->next_step_ms)
		return;

	uint8_t val = (bp->step % 2 == 1) ? 1 : 0;
	beep_write_val(bp->beep_fd, val);
	bp->next_step_ms = now_ms + 90ULL;
	bp->step++;
	if (bp->step > 6)
		bp->step = 0;
}

static void *data_source_thread(void *arg)
{
	(void)arg;
	uint64_t start_ms = mono_ms();
	uint64_t last_sock_try_ms = 0;
	uint64_t last_hw_try_ms = 0;
	uint64_t crash_until_ms = 0;
	uint64_t last_crash_beep_ms = 0;
	uint64_t last_motion_ms = 0;

	int sock_fd = -1;
	char rx_buf[2048];
	size_t rx_len = 0;

	int mpu_fd = -1;
	beep_pattern_t bp = { .beep_fd = -1, .next_step_ms = 0, .step = 0 };

	double prev_ax = 0, prev_ay = 0, prev_az = 1.0;
	bool first_imu = true;

	ecu_telemetry_t local_st;
	data_model_get(&local_st);
	data_model_push_event(&local_st, "BOOT", 1262);
	data_model_set(&local_st);

	while (g_running) {
		uint64_t now = mono_ms();

		pthread_mutex_lock(&g_lock);
		bool demo_mode = g_force_demo;
		int manual_relay = g_manual_relay;
		bool clear_req = g_req_clear_alerts;
		if (clear_req)
			g_req_clear_alerts = false;
		if (g_sync_events_from_global) {
			g_sync_events_from_global = false;
			local_st.recent_count = g_telemetry.recent_count;
			memcpy(local_st.recent_events, g_telemetry.recent_events,
			       sizeof(local_st.recent_events));
		}
		pthread_mutex_unlock(&g_lock);

		if (clear_req) {
			crash_until_ms = 0;
			bp.step = 0;
			beep_write_val(bp.beep_fd, 0);
		}

		/* 1. Try /run/battmon.sock first unless forced local/demo */
		if (!g_force_local && !demo_mode && sock_fd < 0 &&
		    (now - last_sock_try_ms >= 1000ULL)) {
			last_sock_try_ms = now;
			sock_fd = connect_unix_socket(g_sock_path);
			rx_len = 0;
			pthread_mutex_lock(&g_lock);
			g_active_sock_fd = sock_fd;
			pthread_mutex_unlock(&g_lock);
		}

		if (sock_fd >= 0) {
			struct pollfd pfd = { .fd = sock_fd, .events = POLLIN };
			int pr = poll(&pfd, 1, 100);
			if (pr > 0 && (pfd.revents & POLLIN)) {
				ssize_t n = recv(sock_fd, rx_buf + rx_len,
						 sizeof(rx_buf) - 1 - rx_len, 0);
				if (n <= 0) {
					close(sock_fd);
					sock_fd = -1;
					pthread_mutex_lock(&g_lock);
					g_active_sock_fd = -1;
					pthread_mutex_unlock(&g_lock);
				} else {
					rx_len += (size_t)n;
					rx_buf[rx_len] = '\0';
					char *nl;
					while ((nl = strchr(rx_buf, '\n')) != NULL) {
						*nl = '\0';
						if (rx_buf[0] == '{') {
							apply_socket_json(rx_buf, &local_st, start_ms);
							data_model_set(&local_st);
						}
						size_t rem = strlen(nl + 1);
						memmove(rx_buf, nl + 1, rem + 1);
						rx_len = rem;
					}
					if (rx_len >= sizeof(rx_buf) - 2)
						rx_len = 0;
				}
			} else if (pr < 0 && errno != EINTR) {
				close(sock_fd);
				sock_fd = -1;
				pthread_mutex_lock(&g_lock);
				g_active_sock_fd = -1;
				pthread_mutex_unlock(&g_lock);
			}
			continue;
		}

		/* 2. Fallback / Local Mode: open /dev/mpu9250 & /dev/beep if available */
		if (!demo_mode && (now - last_hw_try_ms >= 2000ULL)) {
			last_hw_try_ms = now;
			if (mpu_fd < 0) {
				mpu_fd = open(MPU9250_DEV_PATH, O_RDONLY);
				first_imu = true;
			}
			if (bp.beep_fd < 0) {
				bp.beep_fd = open(BEEP_DEV_PATH, O_WRONLY);
				if (bp.beep_fd >= 0)
					beep_write_val(bp.beep_fd, 0);
			}
		}

		beep_pattern_tick(&bp, now);

		local_st.imu_online = (mpu_fd >= 0);
		local_st.beep_online = (bp.beep_fd >= 0);
		local_st.uptime_sec = (uint32_t)((now - start_ms) / 1000ULL);
		local_st.seq++;

		/* Read real MPU9250 acceleration + board temperature */
		if (!demo_mode && mpu_fd >= 0) {
			int imu_data[4];
			ssize_t r = read(mpu_fd, imu_data, sizeof(imu_data));
			if (r == (ssize_t)sizeof(imu_data)) {
				double ax = imu_data[0] / ACCEL_LSB_PER_G;
				double ay = imu_data[1] / ACCEL_LSB_PER_G;
				double az = imu_data[2] / ACCEL_LSB_PER_G;
				double a_total = sqrt(ax * ax + ay * ay + az * az);
				double temp_c = imu_data[3] / 333.87 + 21.0;

				local_st.accel_g = a_total;
				local_st.board_temp_c = temp_c;

				double jerk = first_imu ? 0.0 :
					(fabs(ax - prev_ax) + fabs(ay - prev_ay) + fabs(az - prev_az));
				prev_ax = ax;
				prev_ay = ay;
				prev_az = az;
				first_imu = false;

				if (a_total > CRASH_THRESH_G) {
					crash_until_ms = now + 4000ULL;
					last_motion_ms = now;
					if (now - last_crash_beep_ms >= 1500ULL) {
						last_crash_beep_ms = now;
						beep_pattern_trigger(&bp);
						data_model_push_event(&local_st, "CRASH",
								      (int32_t)llround(a_total * 100.0));
					}
				} else if (jerk > JERK_DRIVE_THRESH_G) {
					last_motion_ms = now;
				}
			} else {
				close(mpu_fd);
				mpu_fd = -1;
				local_st.imu_online = false;
			}
		} else if (demo_mode || mpu_fd < 0) {
			double t = (double)(now - start_ms) / 1000.0;
			local_st.board_temp_c = 31.2 + 0.8 * sin(t * 0.15);
			local_st.accel_g = 1.00 + 0.03 * sin(t * 1.4);
		}

		/* Battery voltage/current simulation */
		double t_s = (double)(now - start_ms) / 1000.0;
		if (demo_mode) {
			double phase = fmod(t_s, 25.0);
			if (phase < 7.0) {
				local_st.voltage_v = 12.64 + 0.04 * sin(t_s * 1.5);
				local_st.current_a = -1.65 + 0.05 * cos(t_s * 1.2);
				local_st.relay = 1;
				local_st.soc = 82;
				snprintf(local_st.status, sizeof(local_st.status), "DISCHARGING");
			} else if (phase < 10.0) {
				local_st.voltage_v = 9.15 + 0.15 * sin(t_s * 5.0);
				local_st.current_a = -5.40;
				local_st.relay = 1;
				local_st.soc = 65;
				snprintf(local_st.status, sizeof(local_st.status), "WEAK");
				if (fabs(phase - 7.0) < 0.06)
					data_model_push_event(&local_st, "WEAK", 9150);
			} else if (phase < 18.0) {
				local_st.voltage_v = 11.65 + 0.03 * sin(t_s);
				local_st.current_a = 0.00;
				local_st.relay = 0;
				local_st.soc = 18;
				snprintf(local_st.status, sizeof(local_st.status), "CUTOFF");
				if (fabs(phase - 10.0) < 0.06)
					data_model_push_event(&local_st, "UNDER", 11650);
			} else {
				local_st.voltage_v = 13.85 + 0.05 * sin(t_s * 1.8);
				local_st.current_a = 2.40 + 0.08 * sin(t_s);
				local_st.relay = 1;
				local_st.soc = 92;
				local_st.ign_on = 1;
				snprintf(local_st.status, sizeof(local_st.status), "CHARGING");
				if (fabs(phase - 18.0) < 0.06)
					data_model_push_event(&local_st, "RECOVER", 13850);
			}
			if (phase < 18.0)
				local_st.ign_on = 0;
		} else {
			local_st.voltage_v = 12.60 + 0.04 * sin(t_s * 0.7) + 0.01 * cos(t_s * 2.1);
			if (now < crash_until_ms) {
				local_st.relay = 0;
				local_st.current_a = 0.00;
				snprintf(local_st.status, sizeof(local_st.status), "CUTOFF");
			} else if (manual_relay == 0) {
				local_st.relay = 0;
				local_st.current_a = 0.00;
				snprintf(local_st.status, sizeof(local_st.status), "CUTOFF");
			} else {
				local_st.relay = 1;
				local_st.current_a = -1.72 + 0.04 * sin(t_s * 1.1);
				snprintf(local_st.status, sizeof(local_st.status), "DISCHARGING");
			}
			local_st.soc = 80;
			local_st.ign_on = 0;
		}

		if (manual_relay >= 0 && demo_mode) {
			local_st.relay = manual_relay;
			if (manual_relay == 0) {
				local_st.current_a = 0.0;
				snprintf(local_st.status, sizeof(local_st.status), "CUTOFF");
			}
		}

		local_st.raw_voltage_v = local_st.voltage_v;
		local_st.power_w = fabs(local_st.voltage_v * local_st.current_a);

		if (now < crash_until_ms) {
			snprintf(local_st.motion, sizeof(local_st.motion), "CRASH");
		} else if (last_motion_ms && (now - last_motion_ms < 6000ULL)) {
			snprintf(local_st.motion, sizeof(local_st.motion), "DRIVING");
		} else {
			snprintf(local_st.motion, sizeof(local_st.motion), "PARKED");
		}

		local_st.src_mode = (!demo_mode && local_st.imu_online) ?
			DATA_SRC_LOCAL_IMU : DATA_SRC_DEMO;
		snprintf(local_st.can_state, sizeof(local_st.can_state), "WAIT-CAN");
		if (local_st.seq % 20 == 0)
			local_st.can_tx++;

		/* Preserve events pushed by UI thread if no new local event overwrote */
		pthread_mutex_lock(&g_lock);
		g_telemetry = local_st;
		pthread_mutex_unlock(&g_lock);

		usleep(50000);
	}

	pthread_mutex_lock(&g_lock);
	g_active_sock_fd = -1;
	pthread_mutex_unlock(&g_lock);

	if (sock_fd >= 0)
		close(sock_fd);
	if (mpu_fd >= 0)
		close(mpu_fd);
	if (bp.beep_fd >= 0) {
		beep_write_val(bp.beep_fd, 0);
		close(bp.beep_fd);
	}
	return NULL;
}

int data_source_start(const char *sock_path, bool force_local, bool force_demo)
{
	if (sock_path && sock_path[0])
		snprintf(g_sock_path, sizeof(g_sock_path), "%s", sock_path);
	g_force_local = force_local;
	g_force_demo = force_demo;
	g_running = 1;
	return pthread_create(&g_thread, NULL, data_source_thread, NULL);
}

void data_source_stop(void)
{
	if (!g_running)
		return;
	g_running = 0;
	pthread_join(g_thread, NULL);
}
