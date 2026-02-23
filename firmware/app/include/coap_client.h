#ifndef COAP_CLIENT_H
#define COAP_CLIENT_H

/**
 * @file coap_client.h
 * @brief Thin CoAP client wrapper – session management and one-shot POST.
 *
 * This module is intentionally payload-agnostic: it accepts a pre-built
 * byte buffer and fires it as a CON POST to the configured server URI.
 */

#include <stddef.h>
#include <stdint.h>
#include "coap3/coap.h"

int coap_client_init_session(coap_context_t *ctx);
int coap_client_send(coap_context_t *ctx);

#endif /* COAP_CLIENT_H */
