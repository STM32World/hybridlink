/*
 * ST-Link/V2-1 on a Nucleo-64 board (MB1136), STM32F103CB @ 8 MHz HSE.
 *
 * Same pins as the Jolt Connect (boards/jolt_connect/board.h), plus two
 * signals the Nucleo uses and the Jolt / Streamline Connect leave unconnected:
 *
 *   PA8   MCO: the probe's 8 MHz HSE clock for the target (HSE bypass)
 *   PB15  target 5 V switch (P-MOSFET T2, gate pulled up to U5V by R28):
 *         open drain, low = target powered
 *
 * A separate image (make BOARD=nucleo64): see "Hybridlink on Nucleo-64 boards"
 * in README.md for why. Design from GitHub issue 6 (tested by its author
 * on MB1136 rev C, NUCLEO-F411RE); not tested on a Nucleo by the maintainers.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef NUCLEO64_BOARD_H
#define NUCLEO64_BOARD_H

#include "../jolt_connect/board.h"

#undef  BOARD_NAME
#define BOARD_NAME          "Nucleo-64 ST-Link/V2-1"

#define BOARD_MCO_HSE       1               /* 8 MHz HSE out on PA8 */

#define PWR_EN_PORT         GPIOB_BASE      /* target 5 V, active low */
#define PWR_EN_PIN          15

#endif
