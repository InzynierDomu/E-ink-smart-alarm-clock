/**
 * @file net_check.h
 * @brief Finds the step at which network access fails: gateway, DNS or TCP connection.
 */

#pragma once

/**
 * @brief Pings the gateway, resolves a server name and opens a TCP connection to it, writing the result to the log.
 *        Blocks the caller for a few seconds.
 * @param host Server name to test (port 443).
 * @return true if the gateway answered at least one ping.
 */
bool check_network(const char* host);

/**
 * @brief Pings the gateway twice. Blocks the caller for up to about 2 seconds.
 * @return true if the gateway answered at least one ping.
 */
bool gateway_answers();
