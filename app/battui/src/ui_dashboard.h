#ifndef BATTUI_UI_DASHBOARD_H
#define BATTUI_UI_DASHBOARD_H

#include "data_model.h"

void ui_dashboard_create(void);
void ui_dashboard_update(const ecu_telemetry_t *st);

#endif /* BATTUI_UI_DASHBOARD_H */
