#include "data_model.h"
#include "ui_dashboard.h"
#include "lvgl.h"
#include "src/drivers/display/fb/lv_linux_fbdev.h"
#include "src/drivers/evdev/lv_evdev.h"

#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static volatile sig_atomic_t g_quit = 0;

static void on_signal(int sig)
{
	(void)sig;
	g_quit = 1;
}

static void ui_refresh_cb(lv_timer_t *timer)
{
	(void)timer;
	ecu_telemetry_t st;

	data_model_get(&st);
	ui_dashboard_update(&st);
}

static void print_usage(const char *prog)
{
	printf("Usage: %s [-d /dev/fb0] [-t /dev/input/event0] [-s /run/battmon.sock] [--local] [--demo]\n"
	       "  -d, --fbdev  Framebuffer device (default: /dev/fb0)\n"
	       "  -t, --touch  Touch evdev input device (default: /dev/input/event0)\n"
	       "  -s, --sock   battd Unix socket path (default: /run/battmon.sock)\n"
	       "  -l, --local  Read /dev/mpu9250 + /dev/beep directly with simulated battery\n"
	       "  -m, --demo   Run cycling ECU fault demo simulation\n", prog);
}

int main(int argc, char *argv[])
{
	const char *fbdev = "/dev/fb0";
	const char *touch_dev = "/dev/input/event0";
	const char *sock_path = "/run/battmon.sock";
	bool force_local = false;
	bool force_demo = false;

	static const struct option long_opts[] = {
		{ "fbdev", required_argument, NULL, 'd' },
		{ "touch", required_argument, NULL, 't' },
		{ "sock",  required_argument, NULL, 's' },
		{ "local", no_argument,       NULL, 'l' },
		{ "demo",  no_argument,       NULL, 'm' },
		{ "help",  no_argument,       NULL, 'h' },
		{ NULL, 0, NULL, 0 }
	};

	int opt;
	while ((opt = getopt_long(argc, argv, "d:t:s:lmh", long_opts, NULL)) != -1) {
		switch (opt) {
		case 'd': fbdev = optarg; break;
		case 't': touch_dev = optarg; break;
		case 's': sock_path = optarg; break;
		case 'l': force_local = true; break;
		case 'm': force_demo = true; break;
		case 'h':
		default:
			print_usage(argv[0]);
			return (opt == 'h') ? 0 : 1;
		}
	}

	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	data_model_init();

	lv_init();
	lv_display_t *disp = lv_linux_fbdev_create();
	if (!disp) {
		fprintf(stderr, "Failed to create LVGL fbdev display\n");
		return 1;
	}
	lv_linux_fbdev_set_file(disp, fbdev);

	if (touch_dev && access(touch_dev, R_OK) == 0) {
		lv_indev_t *indev = lv_evdev_create(LV_INDEV_TYPE_POINTER, touch_dev);
		if (!indev)
			fprintf(stderr, "Warning: failed to bind evdev touch %s\n", touch_dev);
		else
			printf("Touch input enabled on %s\n", touch_dev);
	} else {
		fprintf(stderr, "Info: touch device %s not found, running display-only\n",
			touch_dev ? touch_dev : "(null)");
	}

	ui_dashboard_create();

	if (data_source_start(sock_path, force_local, force_demo) != 0) {
		fprintf(stderr, "Failed to start telemetry thread\n");
		return 1;
	}

	lv_timer_create(ui_refresh_cb, 100, NULL); /* 10Hz UI update */

	while (!g_quit) {
		uint32_t sleep_ms = lv_timer_handler();
		if (sleep_ms > 33)
			sleep_ms = 33;
		if (sleep_ms < 5)
			sleep_ms = 5;
		usleep(sleep_ms * 1000U);
	}

	data_source_stop();
	lv_deinit();
	return 0;
}
