#pragma once

#include "host_driver.h"

extern host_driver_t rf_host_driver;

void clear_report_buffer(void);
void clear_report_buffer_and_queue(void);
