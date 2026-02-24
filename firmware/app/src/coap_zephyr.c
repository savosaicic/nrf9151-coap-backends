#include <zephyr/net/coap.h>
#include <zephyr/net/socket.h>
#include <zephyr/logging/log.h>
#include <zephyr/random/random.h>

#include "coap_backend.h"

LOG_MODULE_REGISTER(coap_zephyr, LOG_LEVEL_INF);

#define COAP_VERSION     1
#define COAP_MAX_MSG_LEN 1280
#define TOKEN_LEN        sizeof(uint16_t)

static int                     sock = -1;
static uint16_t                next_token;
static struct sockaddr_storage server_addr;
static uint8_t                 coap_buf[COAP_MAX_MSG_LEN];

static int zephyr_init()
{
  int                   err;
  struct addrinfo      *res;
  const struct addrinfo hints = {
    .ai_family   = AF_INET,
    .ai_socktype = SOCK_DGRAM,
  };
  char ipv4_addr[NET_IPV4_ADDR_LEN];

  /* Resolve Hostname */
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

  /* Open UDP socket */
  sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock < 0) {
    LOG_ERR("Failed to create UDP socket: %d", errno);
    return -errno;
  }

  err =
    connect(sock, (struct sockaddr *)&server_addr, sizeof(struct sockaddr_in));
  if (err < 0) {
    LOG_ERR("connect() failed: %d", errno);
    return -errno;
  }

  next_token = (uint16_t)sys_rand32_get();
  LOG_INF("CoAP client initialized");
  return 0;
}

static int zephyr_send(const uint8_t *payload)
{
  int                err;
  struct coap_packet request;
  const uint8_t      content_format = COAP_CONTENT_FORMAT_APP_JSON;

  next_token = (uint16_t)sys_rand32_get();

  err = coap_packet_init(&request, coap_buf, sizeof(coap_buf), COAP_VERSION,
                         COAP_TYPE_NON_CON, TOKEN_LEN, (uint8_t *)&next_token,
                         COAP_METHOD_POST, coap_next_id());
  if (err < 0) {
    LOG_ERR("Failed to init CoAP packet: %d", err);
    return err;
  }

  err = coap_packet_append_option(&request, COAP_OPTION_URI_PATH,
                                  (uint8_t *)CONFIG_COAP_TX_RESOURCE,
                                  strlen(CONFIG_COAP_TX_RESOURCE));
  if (err < 0) {
    LOG_ERR("Failed to append URI-Path option: %d", err);
    return err;
  }

  err = coap_packet_append_option(&request, COAP_OPTION_CONTENT_FORMAT,
                                  &content_format, sizeof(content_format));
  if (err < 0) {
    LOG_ERR("Failed to append Content-Format option: %d", err);
    return err;
  }

  err = coap_packet_append_payload_marker(&request);
  if (err < 0) {
    LOG_ERR("Failed to append payload marker: %d", err);
    return err;
  }

  err =
    coap_packet_append_payload(&request, (uint8_t *)payload, strlen(payload));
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

static int zephyr_recv()
{
  int received = recv(sock, coap_buf, sizeof(coap_buf), 0);

  if (received < 0) {
    LOG_ERR("recv() error: %d", errno);
    return -errno;
  }
  if (received == 0) {
    LOG_DBG("Empty datagram received");
    return 0;
  }

  struct coap_packet reply;
  int err = coap_packet_parse(&reply, coap_buf, received, NULL, 0);

  if (err < 0) {
    LOG_ERR("Malformed CoAP response: %d", err);
    return err;
  }

  /* Verify token */
  uint8_t  token[8];
  uint16_t token_len = coap_header_get_token(&reply, token);

  if (token_len != TOKEN_LEN || memcmp(&next_token, token, TOKEN_LEN) != 0) {
    LOG_WRN("Token mismatch: received 0x%02x%02x", token[1], token[0]);
    return 0;
  }

  /* Extract and log payload */
  uint16_t       payload_len;
  const uint8_t *payload = coap_packet_get_payload(&reply, &payload_len);
  char           temp_buf[128];

  if (payload_len > 0) {
    size_t copy_len = MIN(payload_len, sizeof(temp_buf) - 1);

    memcpy(temp_buf, payload, copy_len);
    temp_buf[copy_len] = '\0';
  } else {
    strcpy(temp_buf, "EMPTY");
  }

  uint8_t code   = coap_header_get_code(&reply);
  uint8_t class  = (code >> 5) & 0x07;
  uint8_t detail = code & 0x1F;

  LOG_INF("CoAP response: code=%d.%02d token=0x%02x%02x payload=\"%s\"", class,
          detail, token[1], token[0], temp_buf);

  return 0;
}

static void zephyr_cleanup()
{
  if (sock >= 0) {
    (void)close(sock);
    sock = -1;
  }
}

const coap_backend_t coap_backend_zephyr = {
  .init    = zephyr_init,
  .send    = zephyr_send,
  .recv    = zephyr_recv,
  .cleanup = zephyr_cleanup,
};
