/*
Copyright 2024 @ jincao1

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#pragma once

#include <stdbool.h>
#include <stdint.h>

// False means the stream overflowed and will send all-up reports before accepting more input on the wire.
bool rf_reports_submit(bool ready, uint8_t cmd, const uint8_t *payload, uint8_t length);
void rf_reports_task(uint32_t inactivity);
void rf_reports_delay_repair(void);
void clear_report_buffer(void);
void clear_report_buffer_and_queue(void);
