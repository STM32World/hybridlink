/*
 * hybridlink application: ST-Link/V2-1 compatible, CMSIS-DAP or WCH-Link
 * compatible debug probe
 * (SWD + virtual COM port + SWO) on TinyUSB. The mode is a setting in the
 * configuration page (see settings.h) and is fixed for one boot.
 * SPDX-License-Identifier: MIT
 */
#include "tusb.h"
#include "hal.h"
#include "layout.h"
#include "settings.h"
#include "target_query.h"
#include "stlink.h"
#include "dap.h"
#include "jlink.h"
#if WCH
#include "wch.h"
#endif

void stlink_usb_task(void);
void dap_usb_task(void);
void jlink_usb_task(void);
#if WCH
void wch_usb_task(void);
#endif
void vcp_init(void);
void vcp_task(void);

static void restart(bool dfu)
{
    uint32_t t = hal_millis();
    while (hal_millis() - t < 50)
        tud_task();
    hal_usb_disconnect();
    hal_delay_ms(50);
    if (dfu)
        boot_request_dfu();
    hal_system_reset();
}

/* A USB bus reset the host did not send. A short dip of the probe's supply
 * (a target blade plugged in or pulled on a Streamline backplane) can look
 * like one to the USB macrocell while the hub sees no disconnect: the device
 * drops to address 0, and the host, still using the old address, gets no
 * answer (every request STALLs) until the port is reset by hand. After a real
 * bus reset the host sends its first SETUP within milliseconds, so a probe
 * that was configured, saw a bus reset (TinyUSB clears "connected" until the
 * next SETUP) and hears nothing for USB_LOST_MS restarts with a disconnect,
 * and the host enumerates it again. A suspended bus (host asleep) is left
 * alone. */
#define USB_LOST_MS 1000u

static void usb_guard(void)
{
    static bool was_mounted;
    static uint32_t lost_at;
    static bool lost;

    if (tud_mounted()) {
        was_mounted = true;
        lost = false;
        return;
    }
    if (tud_connected() || !was_mounted) {
        was_mounted = false;                /* the host is talking to us */
        lost = false;
        return;
    }
    if (tud_suspended()) {
        lost = false;
        return;
    }
    if (!lost) {
        lost = true;
        lost_at = hal_millis();
    } else if (hal_millis() - lost_at >= USB_LOST_MS) {
        restart(false);
    }
}

int main(void)
{
    hal_init();
    settings_init();
    enum probe_mode mode = settings_mode();
    bool dap = mode == MODE_DAP, jl = mode == MODE_JLINK;
#if WCH
    bool wch = mode == MODE_WCH;
#else
    const bool wch = false;                 /* WCH-Link mode not built in */
#endif
    if (dap)
        dap_init();
#if WCH
    else if (wch)
        wch_init();
#endif
    else if (jl)
        jlink_init();
    else
        stlink_init();
    vcp_init();
#ifdef SWD_CALIBRATE
    void swd_calibrate(void);
    swd_calibrate();
#endif
    hal_usb_init();
    tusb_rhport_init_t dev_init = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_AUTO };
    tusb_init(0, &dev_init);

    for (;;) {
        tud_task();
        if (dap)
            dap_usb_task();
#if WCH
        else if (wch)
            wch_usb_task();
#endif
        else if (jl)
            jlink_usb_task();
        else
            stlink_usb_task();
        vcp_task();
        settings_task();
        tq_task();
        usb_guard();
        enum settings_restart r = settings_restart_requested();
        if (r != RESTART_NONE)
            restart(r == RESTART_DFU);
        if (!dap && !wch && !jl && stlink_bootloader_requested())
            restart(true);
    }
}
