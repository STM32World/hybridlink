/*
 * Detects a USB bus reset the host did not send.
 * SPDX-License-Identifier: MIT
 */
#ifndef USB_GUARD_H
#define USB_GUARD_H

#include <stdbool.h>

/* call from the main loop; true once the probe should restart with a
 * disconnect so the host enumerates it again (see usb_guard.c) */
bool usb_guard_lost(void);

#endif
