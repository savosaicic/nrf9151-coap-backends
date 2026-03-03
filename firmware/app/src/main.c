#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <dk_buttons_and_leds.h>
#include <modem/lte_lc.h>
#include <modem/nrf_modem_lib.h>

#include "coap_backend.h"

LOG_MODULE_REGISTER(nrf9151_CoAP_Backends, LOG_LEVEL_INF);

#if defined(CONFIG_USE_LIBCOAP)
static const coap_backend_t *backend = &coap_backend_libcoap;
#elif defined(CONFIG_COAP)
static const coap_backend_t *backend = &coap_backend_zephyr;
#else
#error "Missing definition of coap library"
#endif

static K_SEM_DEFINE(send_sem, 0, 1);

#define COAP_VERSION     1
#define COAP_MAX_MSG_LEN 1280
#define TOKEN_LEN        sizeof(uint16_t)

/* Dummy payload for testing */
#define SENSOR_PAYLOAD                                                         \
  "{\"sensor_id\":\"dev-01\",\"temp\":22.5,\"humidity\":60.1}"

static K_SEM_DEFINE(lte_connected_sem, 0, 1);

static void lte_handler(const struct lte_lc_evt *const evt)
{
  switch (evt->type) {
  case LTE_LC_EVT_NW_REG_STATUS:
    if (evt->nw_reg_status != LTE_LC_NW_REG_REGISTERED_HOME &&
        evt->nw_reg_status != LTE_LC_NW_REG_REGISTERED_ROAMING) {
      break;
    }
    LOG_INF("LTE registered: %s",
      evt->nw_reg_status == LTE_LC_NW_REG_REGISTERED_HOME
      ? "home network"
      : "roaming");
    k_sem_give(&lte_connected_sem);
    break;

  case LTE_LC_EVT_RRC_UPDATE:
    LOG_INF("RRC mode: %s", evt->rrc_mode == LTE_LC_RRC_MODE_CONNECTED
      ? "connected"
      : "idle");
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
    return err;
  }

  err = backend->init();
  if (err) {
    LOG_ERR("CoAP backend init failed");
    return err;
  }

  LOG_INF("Press button 1 to send a CoAP POST");
  while (true) {
    /* Wait for button press */
    k_sem_take(&send_sem, K_FOREVER);
    LOG_INF("Button pressed, sending CoAP request...");

    err = backend->send(SENSOR_PAYLOAD);
    if (err) {
      LOG_ERR("Fail sending CoAP request");
      continue;
    }

    err = backend->recv();
    if (err) {
      LOG_ERR("Receive error, stopping");
      break;
    }
  }

  backend->cleanup();
  return 0;
}
