cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(nrf9151_coap_backends)

target_include_directories(app PRIVATE include)

target_sources(app PRIVATE src/main.c)

# CoAP backend — only the selected implementation is compiled
if(CONFIG_USE_LIBCOAP)
  target_sources(app PRIVATE src/coap_libcoap.c)
else()
  target_sources(app PRIVATE src/coap_zephyr.c)
endif()
