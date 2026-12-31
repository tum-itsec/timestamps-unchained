#include "libopenrtt.h"

#include <stdatomic.h>
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_idf_version.h"
#include "esp_rom_lldesc.h"
#include "esp_rom_sys.h"

#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(6, 1, 1)
#error "The ESP32-S3 backend requires ESP-IDF 6.1.1 because it uses the private Wi-Fi ABI"
#endif

// Private libpp ABI. Only the first field of wDevCtrl and the TX queue 0
// instance is needed. Offsets below are bytes, not word indices.
typedef unsigned (*rx_handler_t)(unsigned, unsigned, unsigned);
extern rx_handler_t *pp_wdev_funcs;
extern lldesc_t *wDevCtrl;
extern unsigned wDev_ProcessRxSucData(unsigned, unsigned, unsigned);
extern unsigned hal_mac_get_txq_state(unsigned);
extern bool hal_mac_tx_is_cbw40(unsigned slot);
extern const uint8_t *chm_get_current_channel(void);
extern void hal_mac_get_txq_pmd(unsigned, uint32_t *);
extern uint8_t *our_instances_ptr;
extern void __real_lmacProcessTxComplete(void);

_Static_assert(sizeof(wifi_pkt_rx_ctrl_t) == 48, "unexpected S3 RX descriptor");
static _Atomic(rx_cb_t) rx_callback;
static _Atomic(tx_cb_t) tx_callback;

// 640 MHz ticks, each 3125/2 ps. The hardware microsecond field wraps at 2^32.
static inline uint64_t to_ps(int64_t ticks)
{
	// A frame just after counter wrap can have a pre-wrap departure/arrival.
	if (ticks < 0)
		ticks += (1LL << 32) * 640;
	return ((uint64_t)ticks * 3125) / 2;
}

static unsigned IRAM_ATTR on_rx(unsigned a, unsigned b, unsigned c)
{
	rx_cb_t callback = atomic_load(&rx_callback);
	if (callback) {
		// Match wDev_record_ftm_data_local: the fine correction arrives late.
		esp_rom_delay_us(50);
		const volatile uint8_t *raw = wDevCtrl->buf;
		uint32_t us = *(const volatile uint32_t *)(raw + 12);
		unsigned fine = raw[11] & 0x7f;
		unsigned correction = (*(const volatile uint32_t *)(raw + 28) >> 20) & 0x7ff;
		if (correction >= 0x400)
			correction = 0x800 - correction;
		int64_t ticks = (int64_t)us * 640 + fine * 8 + correction - 0x3400;
		callback(to_ps(ticks), (wifi_promiscuous_pkt_t *)raw);
	}
	return wDev_ProcessRxSucData(a, b, c);
}

void set_rx_cb(rx_cb_t callback)
{
	rx_handler_t *slot = &pp_wdev_funcs[0x1f4 / sizeof(rx_handler_t)];
	if (*slot != wDev_ProcessRxSucData && *slot != on_rx)
		ESP_ERROR_CHECK(ESP_ERR_INVALID_STATE);
	atomic_store(&rx_callback, callback);
	*slot = callback ? on_rx : wDev_ProcessRxSucData;
}

// Follow the FTM responder's T1 convention. A 20 MHz frame can also be
// transmitted on a 40 MHz channel, so the configured bandwidth isn't enough.
static unsigned tx_offset_ticks(void)
{
	const uint8_t *channel = chm_get_current_channel();
	bool wide_frame = hal_mac_tx_is_cbw40(0);
	bool wide_channel = channel[1] != WIFI_SECOND_CHAN_NONE;
	// ESP IDF 6.1.1 selects the U/D tables by primary channel, not by
	// secondary channel direction. DIS means no station associated to the AP.
	extern int cnx_is_any_node_connected(void);
	bool connected = cnx_is_any_node_connected();
	bool upper = channel[0] < 11;
#define RESP_TICKS(mode) do { \
	extern uint32_t est_PHY_RESP_FTM_COMP_##mode##U_MHZ, est_PHY_RESP_FTM_COMP_##mode##D_MHZ; \
	extern uint32_t est_PHY_RESP_FTM_COMP_##mode##U_MHZ_DIS, est_PHY_RESP_FTM_COMP_##mode##D_MHZ_DIS; \
	if (connected) \
		return upper ? est_PHY_RESP_FTM_COMP_##mode##U_MHZ : est_PHY_RESP_FTM_COMP_##mode##D_MHZ; \
	return upper ? est_PHY_RESP_FTM_COMP_##mode##U_MHZ_DIS : est_PHY_RESP_FTM_COMP_##mode##D_MHZ_DIS; \
} while (0)
	if (wide_frame)
		RESP_TICKS(40_40);
	if (wide_channel)
		RESP_TICKS(20_40);
	RESP_TICKS(20_20);
#undef RESP_TICKS
}

static void IRAM_ATTR report_tx(tx_cb_t callback)
{
	// Only attribute a latched timestamp to an unambiguous queue 0 success.
	if (hal_mac_get_txq_state(2) != 1)
		return;
	const uint8_t *queue = our_instances_ptr;
	if (queue[0x12] != 1 || queue[0x1d] < 3)
		return;
	uint32_t status;
	hal_mac_get_txq_pmd(0, &status);
	if (status & 0xf000)
		return;

	const uint8_t *entry = *(const uint8_t *const *)queue;
	const uint32_t *meta = *(const uint32_t *const *)(entry + 0x2c);
	if ((meta[1] >> 4) & 0xf) // lmac_record_txtime selects a different slot
		return;
	const lldesc_t *desc = *(const lldesc_t *const *)(entry + 4);
	unsigned prefix = (meta[0] & (1U << 18)) ? 8 : 0;
	// On-air length includes the four-byte FCS appended by hardware.
	unsigned length = desc->length;
	const unsigned fcs = 4;
	if (!desc->eof || length <= prefix + fcs)
		return;

	uint32_t us = *(volatile uint32_t *)0x60034338;
	unsigned fine = *(volatile uint32_t *)0x6003433c & 0x7f;
	int64_t ticks = (int64_t)us * 640 + fine * 8 + tx_offset_ticks() - 0x1400;
	callback(to_ps(ticks), (uint8_t *)desc->buf + prefix, length - prefix - fcs);
}

void IRAM_ATTR __wrap_lmacProcessTxComplete(void)
{
	tx_cb_t callback = atomic_load(&tx_callback);
	if (callback)
		report_tx(callback);
	__real_lmacProcessTxComplete();
}

void set_tx_cb(tx_cb_t callback)
{
	atomic_store(&tx_callback, callback);
}
