#include "coap3/coap.h"
#include "coap3/coap_pdu.h"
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

#define COAP_SERVER_URI                                                                            \
	"coap://" CONFIG_COAP_SERVER_HOSTNAME                                                      \
	":" STRINGIFY(CONFIG_COAP_SERVER_PORT) "/" CONFIG_COAP_TX_RESOURCE

/* Dummy payload for testing */
#define SENSOR_PAYLOAD "{\"sensor_id\":\"dev-01\",\"temp\":22.5,\"humidity\":60.1}"

/* Set to 1 by the response handler to exit the io loop */
static int quit;

static coap_session_t *g_session = NULL;
static coap_uri_t g_uri;
static coap_address_t g_dst;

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

int resolve_address(coap_str_const_t *host, uint16_t port, coap_address_t *dst,
		    int scheme_hint_bits)
{
	int ret = 0;
	coap_addr_info_t *addr_info;

	addr_info = coap_resolve_address_info(host, port, port, port, port, AF_UNSPEC,
					      scheme_hint_bits, COAP_RESOLVE_TYPE_REMOTE);
	if (addr_info) {
		ret = 1;
		*dst = addr_info->addr;
	}

	coap_free_address_info(addr_info);
	return ret;
}

static coap_response_t response_handler(coap_session_t *session, const coap_pdu_t *sent,
					const coap_pdu_t *received, const coap_mid_t id)
{
	const uint8_t *data;
	size_t len, offset, total;

	ARG_UNUSED(session);
	ARG_UNUSED(sent);
	ARG_UNUSED(id);

	if (coap_get_data_large(received, &len, &data, &offset, &total)) {
		/* Print whatever payload arrived */
		printf("Response (%zu/%zu bytes): %*.*s", len + offset, total, (int)len, (int)len,
		       (const char *)data);
		if (len + offset == total) {
			printf("\n");
			quit = 1; /* signal the io loop to stop */
		}
	}
	return COAP_RESPONSE_OK;
}

static int coap_client_init_session(coap_context_t *ctx)
{
	int len;

	len = coap_split_uri((const uint8_t *)COAP_SERVER_URI, strlen(COAP_SERVER_URI), &g_uri);
	if (len != 0) {
		coap_log_warn("Failed to parse uri\n");
		return 0;
	}

	len = resolve_address(&g_uri.host, g_uri.port, &g_dst, 1 << g_uri.scheme);
	// len = resolve_address(&g_uri.host, g_uri.port, &g_dst, 1 << g_uri.scheme);
	if (len <= 0) {
		coap_log_warn("Failed to resolve address\n");
		return 0;
	}

	g_session = coap_new_client_session3(ctx, NULL, &g_dst, COAP_PROTO_UDP, NULL, NULL, NULL);
	if (!g_session) {
		coap_log_warn("Failed to create session\n");
		return 0;
	}

	coap_register_response_handler(ctx, response_handler);
	return 1;
}

static int coap_client_send(coap_context_t *ctx)
{
	coap_pdu_t *pdu = NULL;
	coap_optlist_t *optlist = NULL;
	unsigned char buf[100];
	int len;

	pdu = coap_pdu_init(COAP_MESSAGE_CON, COAP_REQUEST_CODE_POST,
			    coap_new_message_id(g_session), coap_session_max_pdu_size(g_session));
	if (!pdu) {
		coap_log_warn("Failed to create PDU\n");
		goto fail;
	}

	len = coap_uri_into_options(&g_uri, &g_dst, &optlist, 1, buf, sizeof(buf));
	if (len) {
		coap_log_warn("Failed to create options\n");
		goto fail;
	}

	if (optlist && coap_add_optlist_pdu(pdu, &optlist) != 1) {
		coap_log_warn("Failed to add options to PDU\n");
		goto fail;
	}

	uint8_t fmt_buf[2];
	size_t fmt_len =
		coap_encode_var_safe(fmt_buf, sizeof(fmt_buf), COAP_MEDIATYPE_APPLICATION_JSON);
	coap_add_option(pdu, COAP_OPTION_CONTENT_FORMAT, fmt_len, fmt_buf);

	const char *body = SENSOR_PAYLOAD;
	coap_add_data(pdu, strlen(body), body);

	if (coap_send(g_session, pdu) == COAP_INVALID_MID) {
		coap_log_warn("Failed to send PDU\n");
		goto fail;
	}

	coap_delete_optlist(optlist);
	return 1;

fail:
	coap_delete_optlist(optlist);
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
