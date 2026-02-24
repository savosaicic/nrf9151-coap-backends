#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/coap.h>
#include <zephyr/net/socket.h>
#include <zephyr/random/random.h>

#include <dk_buttons_and_leds.h>
#include <modem/lte_lc.h>
#include <modem/nrf_modem_lib.h>

LOG_MODULE_REGISTER(nrf9151_CoAP_Gateway, LOG_LEVEL_INF);

static K_SEM_DEFINE(send_sem, 0, 1);

#define COAP_VERSION     1
#define COAP_MAX_MSG_LEN 1280
#define TOKEN_LEN        sizeof(uint16_t)

/* Dummy payload for testing */
#define SENSOR_PAYLOAD "{\"sensor_id\":\"dev-01\",\"temp\":22.5,\"humidity\":60.1}"

static K_SEM_DEFINE(lte_connected_sem, 0, 1);

static uint8_t  coap_buf[COAP_MAX_MSG_LEN];
static uint16_t next_token;
static int      sock = -1;

static struct sockaddr_storage server_addr;

static void lte_handler(const struct lte_lc_evt *const evt)
{
  switch (evt->type) {
  case LTE_LC_EVT_NW_REG_STATUS:
    if (evt->nw_reg_status != LTE_LC_NW_REG_REGISTERED_HOME &&
        evt->nw_reg_status != LTE_LC_NW_REG_REGISTERED_ROAMING) {
      break;
    }
    LOG_INF("LTE registered: %s",
            evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_HOME ? "home network" : "roaming");
    k_sem_give(&lte_connected_sem);
    break;

  case LTE_LC_EVT_RRC_UPDATE:
    LOG_INF("RRC mode: %s", evt->rrc_mode == LTE_LC_RRC_MODE_CONNECTED ? "connected" : "idle");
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

static int server_resolve(void)
{
  int                   err;
  struct addrinfo      *res;
  const struct addrinfo hints = {
    .ai_family   = AF_INET,
    .ai_socktype = SOCK_DGRAM,
  };
  char ipv4_addr[NET_IPV4_ADDR_LEN];

  err = getaddrinfo(CONFIG_COAP_SERVER_HOSTNAME, NULL, &hints, &res);
  if (err != 0) {
    LOG_ERR("getaddrinfo failed: %d", err);
    return -EIO;
  }

  if (res == NULL) {
    LOG_ERR("No address found for host: %s", CONFIG_COAP_SERVER_HOSTNAME);
    return -ENOENT;
  }

  struct sockaddr_in *srv = (struct sockaddr_in *)&server_addr;

  srv->sin_family      = AF_INET;
  srv->sin_port        = htons(CONFIG_COAP_SERVER_PORT);
  srv->sin_addr.s_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;

  inet_ntop(AF_INET, &srv->sin_addr.s_addr, ipv4_addr, sizeof(ipv4_addr));
  LOG_INF("Server resolved: %s:%d", ipv4_addr, CONFIG_COAP_SERVER_PORT);

  freeaddrinfo(res);

  return 0;
}

static int client_init(void)
{
  int err;

  sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock < 0) {
    LOG_ERR("Failed to create UDP socket: %d", errno);
    return -errno;
  }

  err = connect(sock, (struct sockaddr *)&server_addr, sizeof(struct sockaddr_in));
  if (err < 0) {
    LOG_ERR("connect() failed: %d", errno);
    return -errno;
  }

  next_token = (uint16_t)sys_rand32_get();
  LOG_INF("CoAP client initialized");

  return 0;
}

static int client_post_send(void)
{
  int                err;
  struct coap_packet request;
  const uint8_t      content_format = COAP_CONTENT_FORMAT_APP_JSON;
  const char        *payload        = SENSOR_PAYLOAD;

  next_token = (uint16_t)sys_rand32_get();

  err = coap_packet_init(&request, coap_buf, sizeof(coap_buf), COAP_VERSION, COAP_TYPE_NON_CON,
                         TOKEN_LEN, (uint8_t *)&next_token, COAP_METHOD_POST, coap_next_id());
  if (err < 0) {
    LOG_ERR("Failed to init CoAP packet: %d", err);
    return err;
  }

  err =
    coap_packet_append_option(&request, COAP_OPTION_URI_PATH, (uint8_t *)CONFIG_COAP_TX_RESOURCE,
                              strlen(CONFIG_COAP_TX_RESOURCE));
  if (err < 0) {
    LOG_ERR("Failed to append URI-Path option: %d", err);
    return err;
  }

  err = coap_packet_append_option(&request, COAP_OPTION_CONTENT_FORMAT, &content_format,
                                  sizeof(content_format));
  if (err < 0) {
    LOG_ERR("Failed to append Content-Format option: %d", err);
    return err;
  }

  err = coap_packet_append_payload_marker(&request);
  if (err < 0) {
    LOG_ERR("Failed to append payload marker: %d", err);
    return err;
  }

  err = coap_packet_append_payload(&request, (uint8_t *)payload, strlen(payload));
  if (err < 0) {
    LOG_ERR("Failed to append payload: %d", err);
    return err;
  }

  err = send(sock, request.data, request.offset, 0);
  if (err < 0) {
    LOG_ERR("send() failed: %d", errno);
    return -errno;
  }

  LOG_INF("CoAP POST sent (token 0x%04x)", next_token);

  return 0;
}

static int client_handle_response(uint8_t *buf, int received)
{
  int                err;
  struct coap_packet reply;
  const uint8_t     *payload;
  uint8_t            token[8];
  uint16_t           token_len;
  uint16_t           payload_len;
  char               temp_buf[128];

  err = coap_packet_parse(&reply, buf, received, NULL, 0);
  if (err < 0) {
    LOG_ERR("Malformed CoAP response: %d", err);
    return err;
  }

  token_len = coap_header_get_token(&reply, token);
  if (token_len != TOKEN_LEN || memcmp(&next_token, token, TOKEN_LEN) != 0) {
    LOG_WRN("Token mismatch: received 0x%02x%02x", token[1], token[0]);
    return 0;
  }

  payload = coap_packet_get_payload(&reply, &payload_len);
  if (payload_len > 0) {
    size_t copy_len = MIN(payload_len, sizeof(temp_buf) - 1);

    memcpy(temp_buf, payload, copy_len);
    temp_buf[copy_len] = '\0';
  } else {
    strcpy(temp_buf, "EMPTY");
  }

  // Extract class and detail from return code
  uint8_t code   = coap_header_get_code(&reply);
  uint8_t class  = (code >> 5) & 0x07; // First digit
  uint8_t detail = code & 0x1F;        // Last two digits

  LOG_INF("CoAP response: code=%d.%02d token=0x%02x%02x payload=\"%s\"", class, detail, token[1],
          token[0], temp_buf);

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

  err = server_resolve();
  if (err) {
    LOG_ERR("Server resolve failed: %d", err);
    return err;
  }

  err = client_init();
  if (err) {
    LOG_ERR("Client init failed: %d", err);
    return err;
  }

  while (true) {
    /* Wait for button press */
    k_sem_take(&send_sem, K_FOREVER);

    LOG_INF("Button pressed, sending CoAP request...");
    err = client_post_send();
    if (err) {
      LOG_ERR("Fail sending CoAP request");
      continue;
    }

    int received = recv(sock, coap_buf, sizeof(coap_buf), 0);

    if (received < 0) {
      LOG_ERR("recv() error: %d", errno);
      break;
    }

    if (received == 0) {
      LOG_DBG("Empty datagram received");
      continue;
    }

    err = client_handle_response(coap_buf, received);
    if (err < 0) {
      LOG_ERR("Failed to handle response: %d", err);
      break;
    }
  }

  (void)close(sock);

  return 0;
}
