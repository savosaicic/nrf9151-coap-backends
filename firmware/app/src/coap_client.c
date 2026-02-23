#include "coap3/coap.h"

#define COAP_SERVER_URI                                                                            \
	"coap://" CONFIG_COAP_SERVER_HOSTNAME                                                      \
	":" STRINGIFY(CONFIG_COAP_SERVER_PORT) "/" CONFIG_COAP_TX_RESOURCE

/* Dummy payload for testing */
#define SENSOR_PAYLOAD "{\"sensor_id\":\"dev-01\",\"temp\":22.5,\"humidity\":60.1}"

static coap_session_t *g_session = NULL;
static coap_uri_t g_uri;
static coap_address_t g_dst;

extern int quit;

static int resolve_address(coap_str_const_t *host, uint16_t port, coap_address_t *dst,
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

int coap_client_init_session(coap_context_t *ctx)
{
	int len;

	len = coap_split_uri((const uint8_t *)COAP_SERVER_URI, strlen(COAP_SERVER_URI), &g_uri);
	if (len != 0) {
		coap_log_warn("Failed to parse uri:%s\n", COAP_SERVER_URI);
		return 0;
	}

	len = resolve_address(&g_uri.host, g_uri.port, &g_dst, 1 << g_uri.scheme);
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

int coap_client_send(coap_context_t *ctx)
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
