/*
 * USB MIDI input: does every message the host sends reach usb_getMidi()? (#151)
 *
 * The real receive path, usbd_cdc.c and usbd_cdc_if.c, with the USB peripheral
 * replaced. Like the peripheral, the stand-in delivers a packet only while the
 * endpoint is armed: that is the only way the firmware can make the host wait.
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include <stdio.h>
#include <string.h>
#include "usbd_cdc_if.h"
#include "Soundengine/USB/usb_manager.h"

USBD_HandleTypeDef hUsbDeviceFS;
static uint32_t rxSize;
static int armed;
static int failures;

/* ---- what usbd_cdc.c needs from the rest of the firmware ---- */
USBD_StatusTypeDef USBD_LL_PrepareReceive(USBD_HandleTypeDef *d, uint8_t ep, uint8_t *b, uint16_t n)
{ (void)d; (void)ep; (void)b; (void)n; armed = 1; return USBD_OK; }
uint32_t USBD_LL_GetRxDataSize(USBD_HandleTypeDef *d, uint8_t ep) { (void)d; (void)ep; return rxSize; }
USBD_StatusTypeDef USBD_LL_Transmit(USBD_HandleTypeDef *d, uint8_t ep, uint8_t *b, uint16_t n)
{ (void)d; (void)ep; (void)b; (void)n; return USBD_OK; }
USBD_StatusTypeDef USBD_LL_OpenEP(USBD_HandleTypeDef *d, uint8_t ep, uint8_t t, uint16_t n)
{ (void)d; (void)ep; (void)t; (void)n; return USBD_OK; }
USBD_StatusTypeDef USBD_LL_CloseEP(USBD_HandleTypeDef *d, uint8_t ep) { (void)d; (void)ep; return USBD_OK; }
USBD_StatusTypeDef USBD_CtlSendData(USBD_HandleTypeDef *d, uint8_t *b, uint16_t n)
{ (void)d; (void)b; (void)n; return USBD_OK; }
USBD_StatusTypeDef USBD_CtlPrepareRx(USBD_HandleTypeDef *d, uint8_t *b, uint16_t n)
{ (void)d; (void)b; (void)n; return USBD_OK; }
void USBD_CtlError(USBD_HandleTypeDef *d, USBD_SetupReqTypedef *r) { (void)d; (void)r; }
void sysex_rxBytesUsb(const uint8_t *b, uint8_t n) { (void)b; (void)n; }
uint32_t HAL_GetTick(void) { return 0; }

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) failures++;
}

static int sent, received, inOrder;

/* one USB packet of up to 16 messages, if the endpoint takes it */
static int deliver(int total)
{
	if (!armed || sent == total) return 0;
	uint8_t *buf = ((USBD_CDC_HandleTypeDef *)hUsbDeviceFS.pClassData)->RxBuffer;
	int n = 0;
	for (; n < 16 && sent < total; n++, sent++) {
		uint8_t *p = buf + 4 * n;
		p[0] = 0x0B; p[1] = 0xB0; p[2] = (uint8_t)(sent >> 7); p[3] = (uint8_t)(sent & 127);
	}
	rxSize = 4u * (uint32_t)n;
	armed = 0;
	USBD_CDC.DataOut(&hUsbDeviceFS, CDC_OUT_EP);
	return 1;
}

static int take(void)
{
	MidiMsg m;
	if (!usb_getMidi(&m)) return 0;
	if (((m.data1 << 7) | m.data2) != received) inOrder = 0;
	received++;
	return 1;
}

/* the host sends `total` messages; the main loop takes `perPacket` between two
   packets, and first is away for `stall` packets (an SD card write) */
static void burst(int total, int stall, int perPacket)
{
	char what[96];
	sent = received = 0; inOrder = 1;
	for (int i = 0; i < stall; i++) deliver(total);
	for (int idle = 0; idle < 3; ) {
		int busy = deliver(total);
		for (int i = 0; i < perPacket; i++) busy |= take();
		idle = busy ? 0 : idle + 1;
	}
	printf("     %d sent, %d accepted, %d received\n", total, sent, received);
	snprintf(what, sizeof what, "%d messages, loop away for %d packets, then %d taken per packet", total, stall, perPacket);
	check(what, received == total && inOrder);
}

int main(void)
{
	hUsbDeviceFS.dev_speed = USBD_SPEED_FULL;
	hUsbDeviceFS.pUserData = &USBD_Interface_fops_FS;
	USBD_CDC.Init(&hUsbDeviceFS, 0);
	hUsbDeviceFS.dev_state = USBD_STATE_CONFIGURED;

	burst(32, 2, 1);
	burst(63, 4, 1);
	burst(64, 4, 1);
	burst(128, 8, 1);
	burst(1000, 100, 1);
	burst(5000, 0, 3);

	/* unplugged with the ring full, plugged in again */
	sent = 0;
	while (deliver(1000)) { }
	USBD_CDC.DeInit(&hUsbDeviceFS, 0);
	USBD_CDC.Init(&hUsbDeviceFS, 0);
	check("after a reconnect the endpoint takes data", armed);
	while (take()) { }
	burst(200, 20, 1);

	printf("\n%s\n", failures ? "FAILURES" : "all checks passed");
	return failures != 0;
}
