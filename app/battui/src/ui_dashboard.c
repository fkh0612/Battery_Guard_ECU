#include "ui_dashboard.h"
#include "lvgl.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* 480x272 Dark Automotive ECU Palette */
#define COL_BG          lv_color_hex(0x0B0F17)
#define COL_BAR         lv_color_hex(0x101724)
#define COL_CARD        lv_color_hex(0x141B29)
#define COL_SUBCARD     lv_color_hex(0x0F1521)
#define COL_BORDER      lv_color_hex(0x233048)
#define COL_TRACK       lv_color_hex(0x1E293B)

#define COL_TEXT        lv_color_hex(0xE6EEF8)
#define COL_MUTED       lv_color_hex(0x7B8CA6)
#define COL_DIM         lv_color_hex(0x52647D)

#define COL_CYAN        lv_color_hex(0x00E5FF)
#define COL_GREEN       lv_color_hex(0x00E676)
#define COL_GREEN_BG    lv_color_hex(0x0D2C22)
#define COL_AMBER       lv_color_hex(0xFFB300)
#define COL_AMBER_BG    lv_color_hex(0x33250B)
#define COL_RED         lv_color_hex(0xFF3D57)
#define COL_RED_BG      lv_color_hex(0x38121B)
#define COL_BLUE_BG     lv_color_hex(0x12263F)

typedef struct {
	lv_obj_t *dot_alive;
	lv_obj_t *badge_ign;
	lv_obj_t *lbl_ign;
	lv_obj_t *badge_can;
	lv_obj_t *lbl_can;
	lv_obj_t *badge_status;
	lv_obj_t *lbl_status;

	/* Left card: SoC + Relay */
	lv_obj_t *arc_soc;
	lv_obj_t *lbl_soc;
	lv_obj_t *box_relay;
	lv_obj_t *lbl_relay;
	lv_obj_t *lbl_irq_vraw;

	/* Center card: V / I / P + Trend Chart */
	lv_obj_t *lbl_volt;
	lv_obj_t *lbl_curr;
	lv_obj_t *lbl_pwr;
	lv_obj_t *chart_v;
	lv_chart_series_t *ser_v;

	/* Right top card: MPU9250 Temp & Accel */
	lv_obj_t *badge_motion;
	lv_obj_t *lbl_motion;
	lv_obj_t *lbl_temp;
	lv_obj_t *lbl_accel;
	lv_obj_t *bar_accel;

	/* Right bottom card: Event Log */
	lv_obj_t *lbl_events[MAX_RECENT_EVENTS];

	/* Footer */
	lv_obj_t *btn_src;
	lv_obj_t *lbl_src;
	lv_obj_t *lbl_can_cnt;
	lv_obj_t *lbl_seq_up;

	/* Alert Banner */
	lv_obj_t *alert_banner;
	lv_obj_t *lbl_alert;

	uint32_t last_seq;
	uint32_t tick_phase;
} dash_widgets_t;

static dash_widgets_t g_ui;

static void on_relay_clicked(lv_event_t *e)
{
	(void)e;
	ecu_telemetry_t st;

	data_source_toggle_relay();
	data_model_get(&st);
	ui_dashboard_update(&st);
}

static void on_clear_clicked(lv_event_t *e)
{
	(void)e;
	ecu_telemetry_t st;

	data_source_clear_alerts();
	data_model_get(&st);
	ui_dashboard_update(&st);
}

static void on_src_clicked(lv_event_t *e)
{
	(void)e;
	ecu_telemetry_t st;

	data_source_toggle_demo();
	data_model_get(&st);
	ui_dashboard_update(&st);
}

static lv_obj_t *create_card(lv_obj_t *parent, int32_t x, int32_t y,
			     int32_t w, int32_t h, lv_color_t bg)
{
	lv_obj_t *obj = lv_obj_create(parent);

	lv_obj_remove_style_all(obj);
	lv_obj_set_pos(obj, x, y);
	lv_obj_set_size(obj, w, h);
	lv_obj_set_style_bg_color(obj, bg, 0);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(obj, COL_BORDER, 0);
	lv_obj_set_style_border_width(obj, 1, 0);
	lv_obj_set_style_radius(obj, 8, 0);
	lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
	return obj;
}

static lv_obj_t *create_badge(lv_obj_t *parent, int32_t x, int32_t y,
			      int32_t w, int32_t h, lv_color_t bg,
			      lv_color_t border, lv_obj_t **lbl_out)
{
	lv_obj_t *box = lv_obj_create(parent);

	lv_obj_remove_style_all(box);
	lv_obj_set_pos(box, x, y);
	lv_obj_set_size(box, w, h);
	lv_obj_set_style_bg_color(box, bg, 0);
	lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(box, border, 0);
	lv_obj_set_style_border_width(box, 1, 0);
	lv_obj_set_style_radius(box, 4, 0);
	lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

	lv_obj_t *lbl = lv_label_create(box);
	lv_obj_set_style_text_font(lbl, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(lbl, COL_TEXT, 0);
	lv_obj_center(lbl);
	*lbl_out = lbl;
	return box;
}

void ui_dashboard_create(void)
{
	memset(&g_ui, 0, sizeof(g_ui));
	lv_obj_t *scr = lv_screen_active();

	lv_obj_remove_style_all(scr);
	lv_obj_set_size(scr, 480, 272);
	lv_obj_set_style_bg_color(scr, COL_BG, 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
	lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

	/* ================= 1. TOP HEADER BAR (480x28) ================= */
	lv_obj_t *hdr = lv_obj_create(scr);
	lv_obj_remove_style_all(hdr);
	lv_obj_set_pos(hdr, 0, 0);
	lv_obj_set_size(hdr, 480, 28);
	lv_obj_set_style_bg_color(hdr, COL_BAR, 0);
	lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(hdr, COL_BORDER, 0);
	lv_obj_set_style_border_width(hdr, 1, 0);
	lv_obj_set_style_border_side(hdr, LV_BORDER_SIDE_BOTTOM, 0);
	lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);

	g_ui.dot_alive = lv_obj_create(hdr);
	lv_obj_remove_style_all(g_ui.dot_alive);
	lv_obj_set_pos(g_ui.dot_alive, 10, 10);
	lv_obj_set_size(g_ui.dot_alive, 8, 8);
	lv_obj_set_style_radius(g_ui.dot_alive, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_color(g_ui.dot_alive, COL_GREEN, 0);
	lv_obj_set_style_bg_opa(g_ui.dot_alive, LV_OPA_COVER, 0);

	lv_obj_t *lbl_title = lv_label_create(hdr);
	lv_label_set_text(lbl_title, "BATTERY GUARD ECU");
	lv_obj_set_style_text_font(lbl_title, &lv_font_montserrat_12, 0);
	lv_obj_set_style_text_color(lbl_title, COL_TEXT, 0);
	lv_obj_set_pos(lbl_title, 24, 7);

	g_ui.badge_ign = create_badge(hdr, 244, 5, 56, 18, COL_SUBCARD, COL_BORDER, &g_ui.lbl_ign);
	lv_label_set_text(g_ui.lbl_ign, "IGN OFF");

	g_ui.badge_can = create_badge(hdr, 306, 5, 72, 18, COL_BLUE_BG, COL_CYAN, &g_ui.lbl_can);
	lv_label_set_text(g_ui.lbl_can, "CAN FD");

	g_ui.badge_status = create_badge(hdr, 384, 5, 88, 18, COL_GREEN_BG, COL_GREEN, &g_ui.lbl_status);
	lv_label_set_text(g_ui.lbl_status, "NORMAL");

	/* ================= 2. LEFT COLUMN: SOC & RELAY (136x210) ================= */
	lv_obj_t *card_left = create_card(scr, 6, 32, 136, 210, COL_CARD);

	lv_obj_t *lbl_soc_hdr = lv_label_create(card_left);
	lv_label_set_text(lbl_soc_hdr, "STATE OF CHARGE");
	lv_obj_set_style_text_font(lbl_soc_hdr, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(lbl_soc_hdr, COL_MUTED, 0);
	lv_obj_align(lbl_soc_hdr, LV_ALIGN_TOP_MID, 0, 7);

	g_ui.arc_soc = lv_arc_create(card_left);
	lv_obj_set_size(g_ui.arc_soc, 100, 100);
	lv_obj_align(g_ui.arc_soc, LV_ALIGN_TOP_MID, 0, 26);
	lv_arc_set_rotation(g_ui.arc_soc, 135);
	lv_arc_set_bg_angles(g_ui.arc_soc, 0, 270);
	lv_arc_set_range(g_ui.arc_soc, 0, 100);
	lv_arc_set_value(g_ui.arc_soc, 82);
	lv_obj_remove_flag(g_ui.arc_soc, LV_OBJ_FLAG_CLICKABLE);

	lv_obj_set_style_arc_width(g_ui.arc_soc, 9, LV_PART_MAIN);
	lv_obj_set_style_arc_color(g_ui.arc_soc, COL_TRACK, LV_PART_MAIN);
	lv_obj_set_style_arc_width(g_ui.arc_soc, 9, LV_PART_INDICATOR);
	lv_obj_set_style_arc_color(g_ui.arc_soc, COL_GREEN, LV_PART_INDICATOR);
	lv_obj_set_style_bg_opa(g_ui.arc_soc, LV_OPA_TRANSP, LV_PART_KNOB);
	lv_obj_set_style_pad_all(g_ui.arc_soc, 0, LV_PART_KNOB);

	g_ui.lbl_soc = lv_label_create(g_ui.arc_soc);
	lv_label_set_text(g_ui.lbl_soc, "82%");
	lv_obj_set_style_text_font(g_ui.lbl_soc, &lv_font_montserrat_26, 0);
	lv_obj_set_style_text_color(g_ui.lbl_soc, COL_TEXT, 0);
	lv_obj_align(g_ui.lbl_soc, LV_ALIGN_CENTER, 0, -4);

	lv_obj_t *lbl_soc_sub = lv_label_create(g_ui.arc_soc);
	lv_label_set_text(lbl_soc_sub, "12V OCV");
	lv_obj_set_style_text_font(lbl_soc_sub, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(lbl_soc_sub, COL_DIM, 0);
	lv_obj_align(lbl_soc_sub, LV_ALIGN_BOTTOM_MID, 0, -6);

	g_ui.box_relay = lv_obj_create(card_left);
	lv_obj_remove_style_all(g_ui.box_relay);
	lv_obj_set_size(g_ui.box_relay, 118, 32);
	lv_obj_align(g_ui.box_relay, LV_ALIGN_TOP_MID, 0, 136);
	lv_obj_set_style_bg_color(g_ui.box_relay, COL_GREEN_BG, 0);
	lv_obj_set_style_bg_opa(g_ui.box_relay, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(g_ui.box_relay, COL_GREEN, 0);
	lv_obj_set_style_border_width(g_ui.box_relay, 1, 0);
	lv_obj_set_style_radius(g_ui.box_relay, 6, 0);
	lv_obj_set_style_bg_opa(g_ui.box_relay, LV_OPA_60, LV_STATE_PRESSED);
	lv_obj_remove_flag(g_ui.box_relay, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_add_flag(g_ui.box_relay, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(g_ui.box_relay, on_relay_clicked, LV_EVENT_CLICKED, NULL);

	g_ui.lbl_relay = lv_label_create(g_ui.box_relay);
	lv_label_set_text(g_ui.lbl_relay, "RELAY: ON");
	lv_obj_set_style_text_font(g_ui.lbl_relay, &lv_font_montserrat_12, 0);
	lv_obj_set_style_text_color(g_ui.lbl_relay, COL_GREEN, 0);
	lv_obj_center(g_ui.lbl_relay);

	g_ui.lbl_irq_vraw = lv_label_create(card_left);
	lv_label_set_text(g_ui.lbl_irq_vraw, "Vraw 12.62V  IRQ:0");
	lv_obj_set_style_text_font(g_ui.lbl_irq_vraw, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(g_ui.lbl_irq_vraw, COL_MUTED, 0);
	lv_obj_align(g_ui.lbl_irq_vraw, LV_ALIGN_BOTTOM_MID, 0, -10);

	/* ================= 3. CENTER COLUMN: V/I/P + CHART (184x210) ================= */
	lv_obj_t *card_mid = create_card(scr, 148, 32, 184, 210, COL_CARD);

	g_ui.lbl_volt = lv_label_create(card_mid);
	lv_label_set_text(g_ui.lbl_volt, "12.62 V");
	lv_obj_set_style_text_font(g_ui.lbl_volt, &lv_font_montserrat_30, 0);
	lv_obj_set_style_text_color(g_ui.lbl_volt, COL_CYAN, 0);
	lv_obj_align(g_ui.lbl_volt, LV_ALIGN_TOP_MID, 0, 5);

	lv_obj_t *strip = create_card(card_mid, 8, 44, 168, 38, COL_SUBCARD);
	lv_obj_set_style_radius(strip, 6, 0);

	lv_obj_t *lbl_c_tag = lv_label_create(strip);
	lv_label_set_text(lbl_c_tag, "CURR");
	lv_obj_set_style_text_font(lbl_c_tag, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(lbl_c_tag, COL_DIM, 0);
	lv_obj_set_pos(lbl_c_tag, 8, 3);

	g_ui.lbl_curr = lv_label_create(strip);
	lv_label_set_text(g_ui.lbl_curr, "-1.75 A");
	lv_obj_set_style_text_font(g_ui.lbl_curr, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(g_ui.lbl_curr, COL_TEXT, 0);
	lv_obj_set_pos(g_ui.lbl_curr, 8, 16);

	lv_obj_t *div_v = lv_obj_create(strip);
	lv_obj_remove_style_all(div_v);
	lv_obj_set_pos(div_v, 84, 6);
	lv_obj_set_size(div_v, 1, 26);
	lv_obj_set_style_bg_color(div_v, COL_BORDER, 0);
	lv_obj_set_style_bg_opa(div_v, LV_OPA_COVER, 0);

	lv_obj_t *lbl_p_tag = lv_label_create(strip);
	lv_label_set_text(lbl_p_tag, "POWER");
	lv_obj_set_style_text_font(lbl_p_tag, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(lbl_p_tag, COL_DIM, 0);
	lv_obj_set_pos(lbl_p_tag, 92, 3);

	g_ui.lbl_pwr = lv_label_create(strip);
	lv_label_set_text(g_ui.lbl_pwr, "22.1 W");
	lv_obj_set_style_text_font(g_ui.lbl_pwr, &lv_font_montserrat_14, 0);
	lv_obj_set_style_text_color(g_ui.lbl_pwr, COL_TEXT, 0);
	lv_obj_set_pos(g_ui.lbl_pwr, 92, 16);

	lv_obj_t *lbl_ch_title = lv_label_create(card_mid);
	lv_label_set_text(lbl_ch_title, "BUS VOLTAGE");
	lv_obj_set_style_text_font(lbl_ch_title, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(lbl_ch_title, COL_MUTED, 0);
	lv_obj_set_pos(lbl_ch_title, 9, 88);

	lv_obj_t *lbl_ch_rng = lv_label_create(card_mid);
	lv_label_set_text(lbl_ch_rng, "9-16V");
	lv_obj_set_style_text_font(lbl_ch_rng, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(lbl_ch_rng, COL_DIM, 0);
	lv_obj_set_pos(lbl_ch_rng, 144, 88);

	g_ui.chart_v = lv_chart_create(card_mid);
	lv_obj_set_pos(g_ui.chart_v, 8, 104);
	lv_obj_set_size(g_ui.chart_v, 168, 96);
	lv_chart_set_type(g_ui.chart_v, LV_CHART_TYPE_LINE);
	lv_chart_set_point_count(g_ui.chart_v, 40);
	lv_chart_set_range(g_ui.chart_v, LV_CHART_AXIS_PRIMARY_Y, 900, 1600);
	lv_chart_set_div_line_count(g_ui.chart_v, 3, 4);

	lv_obj_set_style_bg_color(g_ui.chart_v, COL_SUBCARD, LV_PART_MAIN);
	lv_obj_set_style_bg_opa(g_ui.chart_v, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_border_color(g_ui.chart_v, COL_BORDER, LV_PART_MAIN);
	lv_obj_set_style_border_width(g_ui.chart_v, 1, LV_PART_MAIN);
	lv_obj_set_style_line_color(g_ui.chart_v, COL_TRACK, LV_PART_MAIN);
	lv_obj_set_style_radius(g_ui.chart_v, 6, LV_PART_MAIN);
	lv_obj_set_style_pad_all(g_ui.chart_v, 4, LV_PART_MAIN);
	lv_obj_set_style_size(g_ui.chart_v, 0, 0, LV_PART_INDICATOR);
	lv_obj_set_style_line_width(g_ui.chart_v, 2, LV_PART_ITEMS);

	g_ui.ser_v = lv_chart_add_series(g_ui.chart_v, COL_CYAN, LV_CHART_AXIS_PRIMARY_Y);
	for (int i = 0; i < 40; i++)
		lv_chart_set_next_value(g_ui.chart_v, g_ui.ser_v, 1260);

	/* ================= 4. RIGHT TOP: MPU9250 IMU & TEMP (136x106) ================= */
	lv_obj_t *card_imu = create_card(scr, 338, 32, 136, 106, COL_CARD);

	lv_obj_t *lbl_imu_hdr = lv_label_create(card_imu);
	lv_label_set_text(lbl_imu_hdr, "IMU & TEMP");
	lv_obj_set_style_text_font(lbl_imu_hdr, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(lbl_imu_hdr, COL_MUTED, 0);
	lv_obj_set_pos(lbl_imu_hdr, 8, 8);

	g_ui.badge_motion = create_badge(card_imu, 74, 5, 54, 17, COL_SUBCARD, COL_BORDER, &g_ui.lbl_motion);
	lv_label_set_text(g_ui.lbl_motion, "PARKED");

	g_ui.lbl_temp = lv_label_create(card_imu);
	lv_label_set_text(g_ui.lbl_temp, "28.5 °C");
	lv_obj_set_style_text_font(g_ui.lbl_temp, &lv_font_montserrat_18, 0);
	lv_obj_set_style_text_color(g_ui.lbl_temp, COL_TEXT, 0);
	lv_obj_set_pos(g_ui.lbl_temp, 8, 28);

	g_ui.lbl_accel = lv_label_create(card_imu);
	lv_label_set_text(g_ui.lbl_accel, "|a| 1.00 g   (>3g TRIP)");
	lv_obj_set_style_text_font(g_ui.lbl_accel, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(g_ui.lbl_accel, COL_CYAN, 0);
	lv_obj_set_pos(g_ui.lbl_accel, 8, 56);

	g_ui.bar_accel = lv_bar_create(card_imu);
	lv_obj_set_pos(g_ui.bar_accel, 8, 76);
	lv_obj_set_size(g_ui.bar_accel, 120, 10);
	lv_bar_set_range(g_ui.bar_accel, 0, 400);
	lv_bar_set_value(g_ui.bar_accel, 100, LV_ANIM_OFF);
	lv_obj_set_style_bg_color(g_ui.bar_accel, COL_TRACK, LV_PART_MAIN);
	lv_obj_set_style_bg_opa(g_ui.bar_accel, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_radius(g_ui.bar_accel, 4, LV_PART_MAIN);
	lv_obj_set_style_bg_color(g_ui.bar_accel, COL_CYAN, LV_PART_INDICATOR);
	lv_obj_set_style_bg_opa(g_ui.bar_accel, LV_OPA_COVER, LV_PART_INDICATOR);
	lv_obj_set_style_radius(g_ui.bar_accel, 4, LV_PART_INDICATOR);

	/* ================= 5. RIGHT BOTTOM: EVENT LOG (136x98) ================= */
	lv_obj_t *card_ev = create_card(scr, 338, 144, 136, 98, COL_CARD);

	lv_obj_t *lbl_ev_hdr = lv_label_create(card_ev);
	lv_label_set_text(lbl_ev_hdr, "EVENT LOG");
	lv_obj_set_style_text_font(lbl_ev_hdr, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(lbl_ev_hdr, COL_MUTED, 0);
	lv_obj_set_pos(lbl_ev_hdr, 8, 7);

	lv_obj_t *lbl_clr = NULL;
	lv_obj_t *btn_clr = create_badge(card_ev, 94, 4, 34, 17, COL_SUBCARD, COL_BORDER, &lbl_clr);
	lv_label_set_text(lbl_clr, "CLR");
	lv_obj_set_style_text_color(lbl_clr, COL_CYAN, 0);
	lv_obj_set_style_bg_color(btn_clr, COL_BLUE_BG, LV_STATE_PRESSED);
	lv_obj_add_flag(btn_clr, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(btn_clr, on_clear_clicked, LV_EVENT_CLICKED, NULL);

	for (int i = 0; i < MAX_RECENT_EVENTS; i++) {
		g_ui.lbl_events[i] = lv_label_create(card_ev);
		lv_label_set_text(g_ui.lbl_events[i], "--");
		lv_obj_set_width(g_ui.lbl_events[i], 120);
		lv_label_set_long_mode(g_ui.lbl_events[i], LV_LABEL_LONG_CLIP);
		lv_obj_set_style_text_font(g_ui.lbl_events[i], &lv_font_montserrat_10, 0);
		lv_obj_set_style_text_color(g_ui.lbl_events[i], COL_DIM, 0);
		lv_obj_set_pos(g_ui.lbl_events[i], 8, 26 + i * 22);
	}

	/* ================= 6. FOOTER BAR (480x26) ================= */
	lv_obj_t *ftr = lv_obj_create(scr);
	lv_obj_remove_style_all(ftr);
	lv_obj_set_pos(ftr, 0, 246);
	lv_obj_set_size(ftr, 480, 26);
	lv_obj_set_style_bg_color(ftr, COL_BAR, 0);
	lv_obj_set_style_bg_opa(ftr, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(ftr, COL_BORDER, 0);
	lv_obj_set_style_border_width(ftr, 1, 0);
	lv_obj_set_style_border_side(ftr, LV_BORDER_SIDE_TOP, 0);
	lv_obj_remove_flag(ftr, LV_OBJ_FLAG_SCROLLABLE);

	g_ui.btn_src = create_badge(ftr, 6, 3, 136, 20, COL_SUBCARD, COL_BORDER, &g_ui.lbl_src);
	lv_label_set_text(g_ui.lbl_src, "SRC: INIT");
	lv_obj_set_style_text_color(g_ui.lbl_src, COL_CYAN, 0);
	lv_obj_set_style_bg_color(g_ui.btn_src, COL_BLUE_BG, LV_STATE_PRESSED);
	lv_obj_add_flag(g_ui.btn_src, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(g_ui.btn_src, on_src_clicked, LV_EVENT_CLICKED, NULL);

	g_ui.lbl_can_cnt = lv_label_create(ftr);
	lv_label_set_text(g_ui.lbl_can_cnt, "CAN TX:0  RX:0");
	lv_obj_set_style_text_font(g_ui.lbl_can_cnt, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(g_ui.lbl_can_cnt, COL_MUTED, 0);
	lv_obj_align(g_ui.lbl_can_cnt, LV_ALIGN_CENTER, 24, 0);

	g_ui.lbl_seq_up = lv_label_create(ftr);
	lv_label_set_text(g_ui.lbl_seq_up, "SEQ:0  00:00");
	lv_obj_set_style_text_font(g_ui.lbl_seq_up, &lv_font_montserrat_10, 0);
	lv_obj_set_style_text_color(g_ui.lbl_seq_up, COL_MUTED, 0);
	lv_obj_align(g_ui.lbl_seq_up, LV_ALIGN_RIGHT_MID, -10, 0);

	/* ================= 7. OVERLAY ALERT BANNER ================= */
	g_ui.alert_banner = lv_obj_create(scr);
	lv_obj_remove_style_all(g_ui.alert_banner);
	lv_obj_set_pos(g_ui.alert_banner, 8, 30);
	lv_obj_set_size(g_ui.alert_banner, 464, 24);
	lv_obj_set_style_bg_color(g_ui.alert_banner, COL_RED, 0);
	lv_obj_set_style_bg_opa(g_ui.alert_banner, LV_OPA_90, 0);
	lv_obj_set_style_border_color(g_ui.alert_banner, lv_color_white(), 0);
	lv_obj_set_style_border_width(g_ui.alert_banner, 1, 0);
	lv_obj_set_style_radius(g_ui.alert_banner, 5, 0);
	lv_obj_add_flag(g_ui.alert_banner, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(g_ui.alert_banner, on_clear_clicked, LV_EVENT_CLICKED, NULL);
	lv_obj_add_flag(g_ui.alert_banner, LV_OBJ_FLAG_HIDDEN);

	g_ui.lbl_alert = lv_label_create(g_ui.alert_banner);
	lv_label_set_text(g_ui.lbl_alert, "! CRASH DETECTED !");
	lv_obj_set_style_text_font(g_ui.lbl_alert, &lv_font_montserrat_12, 0);
	lv_obj_set_style_text_color(g_ui.lbl_alert, lv_color_white(), 0);
	lv_obj_center(g_ui.lbl_alert);
}

void ui_dashboard_update(const ecu_telemetry_t *st)
{
	char buf[64];

	g_ui.tick_phase++;
	/* Alive heartbeat blink */
	lv_obj_set_style_bg_color(g_ui.dot_alive,
				  (g_ui.tick_phase & 1) ? COL_GREEN : COL_CYAN, 0);

	/* 1. Top Badges */
	lv_label_set_text(g_ui.lbl_ign, st->ign_on ? "IGN ON" : "IGN OFF");
	lv_obj_set_style_border_color(g_ui.badge_ign,
				      st->ign_on ? COL_GREEN : COL_BORDER, 0);

	lv_label_set_text(g_ui.lbl_can,
			  (strcmp(st->can_state, "BUS-OFF") == 0) ? "BUS-OFF" : "CAN FD");
	if (strcmp(st->can_state, "BUS-OFF") == 0) {
		lv_obj_set_style_bg_color(g_ui.badge_can, COL_RED_BG, 0);
		lv_obj_set_style_border_color(g_ui.badge_can, COL_RED, 0);
	} else if (strcmp(st->can_state, "ERROR-ACTIVE") == 0) {
		lv_obj_set_style_bg_color(g_ui.badge_can, COL_GREEN_BG, 0);
		lv_obj_set_style_border_color(g_ui.badge_can, COL_GREEN, 0);
	} else {
		lv_obj_set_style_bg_color(g_ui.badge_can, COL_BLUE_BG, 0);
		lv_obj_set_style_border_color(g_ui.badge_can, COL_CYAN, 0);
	}

	lv_label_set_text(g_ui.lbl_status, st->status);
	lv_color_t st_col = COL_GREEN;
	lv_color_t st_bg = COL_GREEN_BG;
	if (strcmp(st->status, "CUTOFF") == 0 || strcmp(st->status, "FAULT") == 0) {
		st_col = COL_RED;
		st_bg = COL_RED_BG;
	} else if (strcmp(st->status, "WEAK") == 0 || strcmp(st->status, "DISCHARGING") == 0) {
		st_col = (strcmp(st->status, "WEAK") == 0) ? COL_AMBER : COL_CYAN;
		st_bg = (strcmp(st->status, "WEAK") == 0) ? COL_AMBER_BG : COL_BLUE_BG;
	}
	lv_obj_set_style_bg_color(g_ui.badge_status, st_bg, 0);
	lv_obj_set_style_border_color(g_ui.badge_status, st_col, 0);

	/* 2. SoC & Relay */
	int soc = st->soc;
	if (soc < 0)
		soc = 0;
	if (soc > 100)
		soc = 100;
	lv_arc_set_value(g_ui.arc_soc, soc);
	snprintf(buf, sizeof(buf), "%d%%", soc);
	lv_label_set_text(g_ui.lbl_soc, buf);

	lv_color_t soc_col = (soc <= 20) ? COL_RED : (soc <= 50 ? COL_AMBER : COL_GREEN);
	lv_obj_set_style_arc_color(g_ui.arc_soc, soc_col, LV_PART_INDICATOR);

	if (st->relay) {
		lv_label_set_text(g_ui.lbl_relay, "RELAY: ON");
		lv_obj_set_style_text_color(g_ui.lbl_relay, COL_GREEN, 0);
		lv_obj_set_style_bg_color(g_ui.box_relay, COL_GREEN_BG, 0);
		lv_obj_set_style_border_color(g_ui.box_relay, COL_GREEN, 0);
	} else {
		lv_label_set_text(g_ui.lbl_relay, "RELAY: CUTOFF");
		lv_obj_set_style_text_color(g_ui.lbl_relay, COL_RED, 0);
		lv_obj_set_style_bg_color(g_ui.box_relay, COL_RED_BG, 0);
		lv_obj_set_style_border_color(g_ui.box_relay, COL_RED, 0);
	}

	snprintf(buf, sizeof(buf), "Vraw %.2fV  IRQ:%u", st->raw_voltage_v, st->irq_count);
	lv_label_set_text(g_ui.lbl_irq_vraw, buf);

	/* 3. Voltage / Current / Power + Chart */
	snprintf(buf, sizeof(buf), "%.2f V", st->voltage_v);
	lv_label_set_text(g_ui.lbl_volt, buf);
	lv_color_t v_col = COL_CYAN;
	if (st->voltage_v < 11.8 || st->voltage_v > 15.0)
		v_col = COL_RED;
	else if (st->voltage_v < 12.1)
		v_col = COL_AMBER;
	lv_obj_set_style_text_color(g_ui.lbl_volt, v_col, 0);

	snprintf(buf, sizeof(buf), "%+.2f A", st->current_a);
	lv_label_set_text(g_ui.lbl_curr, buf);

	snprintf(buf, sizeof(buf), "%.1f W", st->power_w);
	lv_label_set_text(g_ui.lbl_pwr, buf);

	int32_t v_centi = (int32_t)llround(st->voltage_v * 100.0);
	if (v_centi < 900)
		v_centi = 900;
	if (v_centi > 1600)
		v_centi = 1600;
	lv_chart_set_next_value(g_ui.chart_v, g_ui.ser_v, v_centi);

	/* 4. MPU9250 IMU & Temp */
	lv_label_set_text(g_ui.lbl_motion, st->motion);
	bool is_crash = (strcmp(st->motion, "CRASH") == 0);
	if (is_crash) {
		lv_obj_set_style_bg_color(g_ui.badge_motion, COL_RED_BG, 0);
		lv_obj_set_style_border_color(g_ui.badge_motion, COL_RED, 0);
	} else if (strcmp(st->motion, "DRIVING") == 0) {
		lv_obj_set_style_bg_color(g_ui.badge_motion, COL_BLUE_BG, 0);
		lv_obj_set_style_border_color(g_ui.badge_motion, COL_CYAN, 0);
	} else {
		lv_obj_set_style_bg_color(g_ui.badge_motion, COL_SUBCARD, 0);
		lv_obj_set_style_border_color(g_ui.badge_motion, COL_BORDER, 0);
	}

	snprintf(buf, sizeof(buf), "%.1f °C", st->board_temp_c);
	lv_label_set_text(g_ui.lbl_temp, buf);
	lv_obj_set_style_text_color(g_ui.lbl_temp,
				    (st->board_temp_c >= 65.0) ? COL_RED : COL_TEXT, 0);

	snprintf(buf, sizeof(buf), "|a| %.2f g   (>3g TRIP)", st->accel_g);
	lv_label_set_text(g_ui.lbl_accel, buf);
	lv_obj_set_style_text_color(g_ui.lbl_accel,
				    (st->accel_g >= 3.0 || is_crash) ? COL_RED : COL_CYAN, 0);

	int32_t g_centi = (int32_t)llround(st->accel_g * 100.0);
	if (g_centi > 400)
		g_centi = 400;
	lv_bar_set_value(g_ui.bar_accel, g_centi, LV_ANIM_OFF);
	lv_obj_set_style_bg_color(g_ui.bar_accel,
				  (g_centi >= 300 || is_crash) ? COL_RED :
				  (g_centi >= 180 ? COL_AMBER : COL_CYAN),
				  LV_PART_INDICATOR);

	/* 5. Event Log */
	for (int i = 0; i < MAX_RECENT_EVENTS; i++) {
		if (i < st->recent_count) {
			const ecu_event_t *ev = &st->recent_events[i];
			snprintf(buf, sizeof(buf), "%s %s (%d)",
				 ev->ts[0] ? ev->ts : "--:--:--", ev->type, ev->val);
			lv_label_set_text(g_ui.lbl_events[i], buf);
			lv_color_t ecol = COL_TEXT;
			if (strcmp(ev->type, "CRASH") == 0 || strcmp(ev->type, "UNDER") == 0 ||
			    strcmp(ev->type, "OVER") == 0)
				ecol = COL_RED;
			else if (strcmp(ev->type, "WEAK") == 0)
				ecol = COL_AMBER;
			else if (strcmp(ev->type, "RECOVER") == 0)
				ecol = COL_GREEN;
			lv_obj_set_style_text_color(g_ui.lbl_events[i], ecol, 0);
		} else {
			lv_label_set_text(g_ui.lbl_events[i], "--");
			lv_obj_set_style_text_color(g_ui.lbl_events[i], COL_DIM, 0);
		}
	}

	/* 6. Footer */
	if (st->src_mode == DATA_SRC_SOCKET) {
		lv_label_set_text(g_ui.lbl_src, "SRC: BATTD SOCK");
		lv_obj_set_style_text_color(g_ui.lbl_src, COL_GREEN, 0);
	} else if (st->src_mode == DATA_SRC_LOCAL_IMU) {
		snprintf(buf, sizeof(buf), "SRC: MPU9250%s",
			 st->beep_online ? "+BEEP" : "");
		lv_label_set_text(g_ui.lbl_src, buf);
		lv_obj_set_style_text_color(g_ui.lbl_src, COL_CYAN, 0);
	} else {
		lv_label_set_text(g_ui.lbl_src, "SRC: DEMO SIM");
		lv_obj_set_style_text_color(g_ui.lbl_src, COL_AMBER, 0);
	}

	snprintf(buf, sizeof(buf), "CAN TX:%u  RX:%u", st->can_tx, st->can_rx);
	lv_label_set_text(g_ui.lbl_can_cnt, buf);

	snprintf(buf, sizeof(buf), "SEQ:%u  %02u:%02u",
		 st->seq, st->uptime_sec / 60U, st->uptime_sec % 60U);
	lv_label_set_text(g_ui.lbl_seq_up, buf);

	/* 7. Overlay Alert Banner */
	if (is_crash) {
		lv_label_set_text(g_ui.lbl_alert,
				  "! CRASH DETECTED (>3.0g) - LOAD CUTOFF & BEEP !");
		lv_obj_remove_flag(g_ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
	} else if (strcmp(st->status, "CUTOFF") == 0) {
		lv_label_set_text(g_ui.lbl_alert,
				  "! UNDERVOLTAGE PROTECTION ACTIVE - LOAD CUTOFF !");
		lv_obj_remove_flag(g_ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
	} else if (st->voltage_v > 15.0) {
		lv_label_set_text(g_ui.lbl_alert,
				  "! OVERVOLTAGE ALERT (>15.0V) !");
		lv_obj_remove_flag(g_ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_add_flag(g_ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
	}
}
