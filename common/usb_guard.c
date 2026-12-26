/*
 * A USB bus reset the host did not send.
 *
 * A short dip of the probe's supply (a target blade plugged in or pulled on
 * a Streamline backplane) can look like a bus reset to the USB macrocell
 * while the hub sees no disconnect: the device drops to address 0, and the
 * host, still using the old address, gets no answer (every request STALLs)
 * until the port is reset by hand.
 *
 * After a real bus reset the host sends its first SETUP within milliseconds.
 * So a device that was configured, saw a bus reset (TinyUSB clears
 * "connected" until the next SETUP) and hears nothing for USB_LOST_MS is
 * reported as lost; the caller restarts with a disconnect and the host
 * enumerates it again. A suspended bus (host asleep) is left alone.
 *
 * SPDX-License-Identifier: MIT
 */
#include "tusb.h"
#include "hal.h"
#include "usb_guard.h"

#define USB_LOST_MS 1000u

bool usb_guard_lost(void)
{
    static bool was_mounted, lost;
    static uint32_t lost_at;

    if (tud_mounted()) {
        was_mounted = true;
        lost = false;
        return false;
    }
    if (tud_connected() || !was_mounted) {
        was_mounted = false;                /* the host is talking to us */
        lost = false;
        return false;
    }
    if (tud_suspended()) {
        lost = false;
        return false;
    }
    if (!lost) {
        lost = true;
        lost_at = hal_millis();
        return false;
    }
    return hal_millis() - lost_at >= USB_LOST_MS;
}
