#include "coap3/coap.h"
#include "coap_config.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/net_core.h>
#include <zephyr/net/socket.h>

#include <dk_buttons_and_leds.h>
#include <modem/lte_lc.h>
#include <modem/nrf_modem_lib.h>

LOG_MODULE_REGISTER(nrf9151_CoAP_Gateway, LOG_LEVEL_INF);

static K_SEM_DEFINE(lte_connected_sem, 0, 1);
static K_SEM_DEFINE(send_sem, 0, 1);

/* Set to 1 by the response handler to exit the io loop */
int quit;

static void lte_handler(const struct lte_lc_evt *const evt)
{
	switch (evt->type) {
	case LTE_LC_EVT_NW_REG_STATUS:
		if (evt->nw_reg_status != LTE_LC_NW_REG_REGISTERED_HOME &&
		    evt->nw_reg_status != LTE_LC_NW_REG_REGISTERED_ROAMING) {
			break;
		}
		LOG_INF("LTE registered: %s", evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_HOME
						      ? "home network"
						      : "roaming");
		k_sem_give(&lte_connected_sem);
		break;

	case LTE_LC_EVT_RRC_UPDATE:
		LOG_INF("RRC mode: %s",
			evt->rrc_mode == LTE_LC_RRC_MODE_CONNECTED ? "connected" : "idle");
		break;

	default:
		break;
	}
}

static int modem_configure(void)
{
	int err;

	LOG_INF("Initializing modem library");
	err = nrf_modem_lib_init();
	if (err) {
		LOG_ERR("Failed to initialize modem library: %d", err);
		return err;
	}

	LOG_INF("Connecting to LTE network");
	err = lte_lc_connect_async(lte_handler);
	if (err) {
		LOG_ERR("lte_lc_connect_async failed: %d", err);
		return err;
	}

	k_sem_take(&lte_connected_sem, K_FOREVER);
	LOG_INF("Connected to LTE network");
	dk_set_led_on(DK_LED2);

	return 0;
}

static void button_handler(uint32_t button_state, uint32_t has_changed)
{
	if ((has_changed & DK_BTN1_MSK) && (button_state & DK_BTN1_MSK)) {
		k_sem_give(&send_sem);
	}
}

int main(void)
{
	int err;

	if (dk_leds_init() != 0) {
		LOG_ERR("Failed to initialize LEDs");
	}

	if (dk_buttons_init(button_handler) != 0) {
		LOG_ERR("Failed to initialize buttons");
		return -EIO;
	}

	err = modem_configure();
	if (err) {
		LOG_ERR("Modem configuration failed: %d", err);
		return err;
	}

	coap_startup();
	coap_set_log_level(COAP_LOG_WARN);

	coap_context_t *ctx = coap_new_context(NULL);
	if (!ctx) {
		LOG_ERR("Failed to create CoAP context");
		goto finish;
	}
	coap_context_set_block_mode(ctx, COAP_BLOCK_USE_LIBCOAP);

	if (!coap_client_init_session(ctx)) {
		LOG_ERR("Failed to initialize CoAP session");
		goto finish;
	}

	LOG_INF("Press button 1 to send a CoAP request");

	while (true) {
		/* Wait for button press */
		k_sem_take(&send_sem, K_FOREVER);

		LOG_INF("Button pressed, sending CoAP request...");
		quit = 0; /* reset for next response */

		if (!coap_client_send(ctx)) {
			LOG_ERR("Failed to send CoAP request");
			continue;
		}

		/* Drive I/O until response arrives or 5 s timeout */
		int64_t deadline = k_uptime_get() + 5000;
		while (quit == 0 && k_uptime_get() < deadline) {
			coap_io_process(ctx, 500);
		}

		if (quit == 0) {
			LOG_WRN("No response received within timeout");
		}
	}

finish:
	coap_free_context(ctx);
	coap_cleanup();
	return 0;
}
