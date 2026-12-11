/*
 * hybridlink bootloader installer for STM32F1 probes.
 *
 * A small application, linked at the application address (0x08004000),
 * that replaces whatever bootloader the probe has with the hybridlink
 * bootloader embedded in it. It is uploaded through the probe's existing
 * bootloader (for ST's bootloader: tools/hybridlink install), so a probe
 * can be converted over USB only.
 *
 *   1. if the bootloader area already holds the embedded bootloader, skip
 *   2. if the bootloader area is read or write protected (ST's bootloader
 *      on the cheap ST-Link/V2 clones), keep the old bootloader and add a
 *      power-on hook to it (st_boot_hook.S) so it starts the hybridlink
 *      application at power-up; the last flash page (where ST's bootloader
 *      keeps its "application valid" marker) is erased so the old
 *      bootloader stays in update mode and takes the application next.
 *      If the old bootloader is not one the hook knows, refuse the same way
 *   3. otherwise write the bootloader page by page, verifying each page
 *   4. ask the hybridlink bootloader to stay in DFU (RAM mailbox) and reset
 *
 * The hybridlink bootloader then waits for the application, which replaces
 * this installer. Until it does, the installer only repeats step 1 and 4,
 * so a probe that is unplugged in between comes back in DFU mode.
 *
 * The configuration page (0x08003C00) is left as it is.
 *
 * Between erasing the first bootloader page and writing the last one (well
 * under a second) the probe has no working bootloader; losing power then
 * needs an SWD reflash.
 *
 * Runs with interrupts disabled and the clock the old bootloader left.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "stm32f1.h"
#include "board.h"
#include "layout.h"

#define FLASH_WRPR      REG32(FLASH_R_BASE + 0x20)
#define OBR_RDPRT       (1u << 1)
#define PAGE            1024u

extern const uint8_t boot_image[], boot_image_end[];
extern const uint8_t st_boot_hook[], st_boot_hook_ret[], st_boot_hook_end[];
extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;

/* ---- flash ------------------------------------------------------------- */

static void unlock(void)
{
    if (FLASH_CR & FLASH_CR_LOCK) {
        FLASH_KEYR = 0x45670123u;
        FLASH_KEYR = 0xCDEF89ABu;
    }
}

static bool wait(void)
{
    while (FLASH_SR & FLASH_SR_BSY) { }
    uint32_t sr = FLASH_SR;
    FLASH_SR = FLASH_SR_EOP | FLASH_SR_PGERR | FLASH_SR_WRPRTERR;
    return !(sr & (FLASH_SR_PGERR | FLASH_SR_WRPRTERR));
}

static bool erase(uint32_t addr)
{
    unlock();
    FLASH_CR = FLASH_CR_PER;
    FLASH_AR = addr;
    FLASH_CR = FLASH_CR_PER | FLASH_CR_STRT;
    bool ok = wait();
    FLASH_CR = FLASH_CR_LOCK;
    return ok;
}

static bool program(uint32_t addr, const uint8_t *s, uint32_t len)
{
    bool ok = true;
    unlock();
    FLASH_CR = FLASH_CR_PG;
    for (uint32_t i = 0; ok && i < len; i += 2) {
        uint16_t hw = s[i] | ((i + 1 < len ? s[i + 1] : 0xFF) << 8);
        volatile uint16_t *d = (volatile uint16_t *)(addr + i);
        *d = hw;
        ok = wait();
    }
    FLASH_CR = FLASH_CR_LOCK;
    return ok;
}

/* can this page be programmed? Programs a halfword with the value it
 * already has, 0xFFFF (erased) or 0x0000 (the F1 always allows programming
 * zero): no bit changes either way, but a write protected page reports
 * WRPRTERR. False when the page has no such halfword to test. */
static bool page_writable(uint32_t addr)
{
    for (uint32_t i = 0; i < PAGE; i += 2) {
        volatile uint16_t *d = (volatile uint16_t *)(addr + i);
        uint16_t v = *d;
        if (v != 0xFFFFu && v != 0)
            continue;
        unlock();
        FLASH_CR = FLASH_CR_PG;
        *d = v;
        bool ok = wait();
        FLASH_CR = FLASH_CR_LOCK;
        return ok;
    }
    return false;
}

static bool page_matches(uint32_t addr, const uint8_t *s, uint32_t len)
{
    const uint8_t *f = (const uint8_t *)addr;
    for (uint32_t i = 0; i < PAGE; i++)
        if (f[i] != (i < len ? s[i] : 0xFF))
            return false;
    return true;
}

static bool write_page(uint32_t addr, const uint8_t *s, uint32_t len)
{
    for (int tries = 0; tries < 3; tries++) {
        if (page_matches(addr, s, len))
            return true;
        if (erase(addr))
            program(addr, s, len);
    }
    return page_matches(addr, s, len);
}

/* ---- status LED ---------------------------------------------------------- */

static void led(bool on)
{
    RCC_APB2ENR |= 1u << 2;                         /* IOPA (LED port) */
    if (on)
        GPIO_BRR(LED_PORT) = 1u << LED_PIN;
    else
        GPIO_BSRR(LED_PORT) = 1u << LED_PIN;
    gpio_mode(LED_PORT, LED_PIN, GPIO_OUT_PP_2);
}

static void spin(uint32_t n)
{
    for (volatile uint32_t i = 0; i < n; i++) { }
}

static void __attribute__((noreturn)) reset(void)
{
    __asm volatile ("dsb");
    SCB_AIRCR = 0x05FA0004u;
    for (;;) { }
}

/* invalidate this installer for the old bootloader */
static void invalidate(void)
{
    uint32_t last = FLASH_BASE_ADDR + FLASH_SIZE_KB * 1024u - PAGE;
    if (FLASH_SIZE_KB >= 64 && FLASH_SIZE_KB <= 512)
        erase(last);
}

static void __attribute__((noreturn)) fail(void)
{
    invalidate();
    for (int i = 0; i < 40; i++) {
        led(i & 1);
        spin(100000);
    }
    reset();
}

/* ---- power-on hook for a protected old bootloader ------------------------ */
/*
 * Read protection write-protects only the first 4 KiB; ST's bootloaders
 * keep their reset handler and most of their code above that. The hook
 * goes into page 14 (0x08003800, blank in the bootloaders seen), and a
 * B.W to it replaces two NOPs at the start of the old bootloader's start-up
 * code: at its reset handler, or where a short entry stub
 * (ldr r0,=init; blx r0; ldr r0,=main; bx r0) continues. Nothing else of the
 * old bootloader changes; the hook continues after the replaced NOPs.
 */
#define HOOK_ADDR       0x08003800u
#define T_NOP           0x46C0u

static uint16_t hw(uint32_t a)
{
    return *(const volatile uint16_t *)a;
}

static void encode_bw(uint32_t from, uint32_t to, uint16_t out[2])
{
    int32_t off = (int32_t)(to - (from + 4u));
    uint32_t s = ((uint32_t)off >> 24) & 1u;
    uint32_t i1 = ((uint32_t)off >> 23) & 1u, i2 = ((uint32_t)off >> 22) & 1u;
    uint32_t j1 = (~(i1 ^ s)) & 1u, j2 = (~(i2 ^ s)) & 1u;
    out[0] = (uint16_t)(0xF000u | (s << 10) | (((uint32_t)off >> 12) & 0x3FFu));
    out[1] = (uint16_t)(0x9000u | (j1 << 13) | (j2 << 11) | (((uint32_t)off >> 1) & 0x7FFu));
}

/* two NOPs to replace, or our B.W from an earlier install */
static bool hook_slot(uint32_t a)
{
    if (a < BOOT_BASE + 4u * PAGE || a + 4u > HOOK_ADDR || a % PAGE > PAGE - 4u)
        return false;
    uint16_t bw[2];
    encode_bw(a, HOOK_ADDR, bw);
    return (hw(a) == T_NOP && hw(a + 2) == T_NOP) ||
           (hw(a) == bw[0] && hw(a + 2) == bw[1]);
}

static uint32_t find_hook_slot(void)
{
    uint32_t e = *(const volatile uint32_t *)(BOOT_BASE + 4u);
    if (!(e & 1u))
        return 0;
    e &= ~1u;
    if (hook_slot(e))
        return e;
    if (e >= BOOT_BASE + 4u * PAGE && e + 16u <= HOOK_ADDR &&
        hw(e) == 0x4801u && hw(e + 2) == 0x4780u &&
        hw(e + 4) == 0x4801u && hw(e + 6) == 0x4700u) {
        uint32_t t = *(const volatile uint32_t *)(e + 12u);
        if ((t & 1u) && hook_slot(t & ~1u))
            return t & ~1u;
    }
    return 0;
}

static bool hook_old_bootloader(void)
{
    uint32_t slot = find_hook_slot();
    uint32_t len = (uint32_t)(st_boot_hook_end - st_boot_hook);
    static uint8_t buf[PAGE];
    if (!slot || len > PAGE)
        return false;

    memcpy(buf, st_boot_hook, len);
    uint32_t ret = (slot + 4u) | 1u;
    memcpy(buf + (st_boot_hook_ret - st_boot_hook), &ret, 4);
    if (memcmp((const void *)HOOK_ADDR, buf, len) != 0) {
        const uint8_t *f = (const uint8_t *)HOOK_ADDR;
        for (uint32_t i = 0; i < PAGE; i++)
            if (f[i] != 0xFF)
                return false;                   /* the page is in use */
        if (!program(HOOK_ADDR, buf, len) ||
            memcmp((const void *)HOOK_ADDR, buf, len) != 0)
            return false;
    }

    uint16_t bw[2];
    encode_bw(slot, HOOK_ADDR, bw);
    if (hw(slot) == bw[0] && hw(slot + 2) == bw[1])
        return true;
    uint32_t page = slot & ~(PAGE - 1u);
    memcpy(buf, (const void *)page, PAGE);
    memcpy(buf + (slot - page), bw, 4);
    return write_page(page, buf, PAGE);
}

/* ---- installer ----------------------------------------------------------- */

static bool image_ok(uint32_t len)
{
    const uint32_t *v = (const uint32_t *)boot_image;
    return len >= 256 && len <= CFG_BASE - BOOT_BASE &&
           v[0] > RAM_BASE_ADDR && v[0] <= RAM_END_ADDR &&
           (v[1] & 1u) && v[1] > BOOT_BASE && v[1] < BOOT_BASE + len;
}

static void install(void)
{
    uint32_t len = (uint32_t)(boot_image_end - boot_image);
    if (!image_ok(len))
        fail();

    bool same = true;
    for (uint32_t off = 0; off < len; off += PAGE)
        same = same && page_matches(BOOT_BASE + off, boot_image + off,
                                    len - off < PAGE ? len - off : PAGE);
    if (same)
        return;

    /* WRPR bits 0..3 cover 0x08000000..0x08003FFF in 4 KiB steps. On ST's
     * F103 read protection also write-protects the first 4 KiB (pages 0..3)
     * against any code; some F103 clones (used on cheap ST-Link/V2 copies)
     * may not, so with read protection set try those pages instead */
    bool prot = (FLASH_WRPR & 0xFu) != 0xFu;
    if (!prot && (FLASH_OBR & OBR_RDPRT))
        for (uint32_t off = 0; off < 4 * PAGE; off += PAGE)
            if (!page_writable(BOOT_BASE + off))
                prot = true;
    if (prot) {
        /* the old bootloader stays; with the hook it starts hybridlink at
         * power-up. Either way it takes the application next */
        if ((FLASH_WRPR & 0xEu) != 0xEu || !hook_old_bootloader())
            fail();
        invalidate();
        reset();
    }

    led(true);
    /* the vector table page last, so a cut short install is less likely
     * to leave a bootloader that starts and crashes */
    for (uint32_t off = PAGE; off < len; off += PAGE)
        if (!write_page(BOOT_BASE + off, boot_image + off,
                        len - off < PAGE ? len - off : PAGE))
            fail();
    for (uint32_t off = (len + PAGE - 1) & ~(PAGE - 1); off < CFG_BASE - BOOT_BASE; off += PAGE)
        if (!write_page(BOOT_BASE + off, boot_image, 0))
            fail();
    if (!write_page(BOOT_BASE, boot_image, len < PAGE ? len : PAGE))
        fail();
    led(false);
}

int main(void)
{
    install();
    boot_request_dfu();
    reset();
}

/* ---- start-up ------------------------------------------------------------ */

void Reset_Handler(void)
{
    __asm volatile ("cpsid i");
    SYST_CSR = 0;
    for (int i = 0; i < 3; i++) {
        NVIC_ICER(i) = 0xFFFFFFFFu;
        NVIC_ICPR(i) = 0xFFFFFFFFu;
    }
    SCB_VTOR = FLASH_BASE_ADDR + BOOT_SIZE;
    uint32_t *s = &_sidata, *d = &_sdata;
    while (d < &_edata)
        *d++ = *s++;
    for (d = &_sbss; d < &_ebss; )
        *d++ = 0;
    main();
}

static void Default_Handler(void)
{
    reset();
}

__attribute__((section(".isr_vector"), used))
static void (*const vectors[16])(void) = {
    (void (*)(void))&_estack, Reset_Handler,
    Default_Handler, Default_Handler, Default_Handler, Default_Handler, Default_Handler,
    0, 0, 0, 0,
    Default_Handler, Default_Handler, 0, Default_Handler, Default_Handler,
};
