/**
 * @file net_check.cpp
 * @brief Implementation of the network check: gateway ping, DNS lookup and TCP connection.
 */

#include "net_check.h"

#include "logger.h"
#include "ping/ping_sock.h"

#include <Arduino.h>
#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <lwip/ip_addr.h>

static constexpr uint32_t ping_count = 3;

static void on_ping_end(esp_ping_handle_t, void* semaphore)
{
  xSemaphoreGive(static_cast<SemaphoreHandle_t>(semaphore));
}

/**
 * @brief Sends echo requests to the address.
 * @return Number of replies, -1 if the ping could not be started.
 */
static int ping_replies(const IPAddress& target, uint32_t count)
{
  static SemaphoreHandle_t done = xSemaphoreCreateBinary();
  xSemaphoreTake(done, 0); // forget a late signal of an earlier session

  esp_ping_config_t config = ESP_PING_DEFAULT_CONFIG();
  ip_addr_t address;
  IP_ADDR4(&address, target[0], target[1], target[2], target[3]);
  config.target_addr = address;
  config.count = count;
  config.timeout_ms = 1000;
  config.interval_ms = 200;

  esp_ping_callbacks_t callbacks = {};
  callbacks.cb_args = done;
  callbacks.on_ping_end = on_ping_end;

  esp_ping_handle_t session;
  if (esp_ping_new_session(&config, &callbacks, &session) != ESP_OK)
    return -1;

  uint32_t replies = 0;
  esp_ping_start(session);
  if (xSemaphoreTake(done, pdMS_TO_TICKS(6000)) != pdTRUE)
    esp_ping_stop(session);
  esp_ping_get_profile(session, ESP_PING_PROF_REPLY, &replies, sizeof(replies));
  esp_ping_delete_session(session);
  return static_cast<int>(replies);
}

bool gateway_answers()
{
  return ping_replies(WiFi.gatewayIP(), 2) > 0;
}

bool check_network(const char* host)
{
  const IPAddress gateway = WiFi.gatewayIP();
  const int replies = ping_replies(gateway, ping_count);
  Logger::info("NET", "IP " + WiFi.localIP().toString() + ", gateway " + gateway.toString() + " ping " + String(replies) + "/" +
                          String(ping_count) + ", largest free block " + String(ESP.getMaxAllocHeap()));

  IPAddress address;
  uint32_t start = millis();
  const bool resolved = WiFi.hostByName(host, address) == 1;
  Logger::info("NET", "DNS " + String(host) + (resolved ? " -> " + address.toString() : String(" failed")) + " (" +
                          String(millis() - start) + " ms)");
  if (resolved)
  {
    WiFiClient client;
    start = millis();
    const bool connected = client.connect(address, 443, 3000);
    Logger::info("NET", "TCP " + String(host) + ":443 " + (connected ? "ok" : "failed") + " (" + String(millis() - start) + " ms)");
    client.stop();
  }
  return replies > 0;
}
