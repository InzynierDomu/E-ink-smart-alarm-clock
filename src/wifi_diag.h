/**
 * @file wifi_diag.h
 * @brief Turns the data collected after a failed Wi-Fi connection into a hint for the user.
 */

#pragma once
#include <stdint.h>

namespace wifi_diag
{
/// Result of looking for the configured SSID in a network scan.
enum class Network_match
{
  scan_failed,
  not_found,
  similar_name, ///< only differs by letter case or surrounding spaces
  found
};

constexpr int weak_signal_dbm = -80; ///< Below this RSSI a failed login may be caused by the signal itself.

/**
 * @brief Picks a human readable hint for a failed connection.
 * @param reason ESP-IDF disconnect reason of the last attempt, 0 if no disconnect event was received.
 * @param match Whether the configured network was visible in the scan.
 * @param rssi Signal strength of the configured network, valid only when match is found.
 * @return Static UTF-8 text (no user data in it, safe to put into HTML).
 */
inline const char* failure_hint(uint8_t reason, Network_match match, int rssi)
{
  if (match == Network_match::not_found)
    return "Nie widać sieci o tej nazwie. Sprawdź nazwę, pasmo 2,4 GHz i zasięg.";
  if (match == Network_match::similar_name)
    return "Widać sieć o podobnej nazwie. Sprawdź wielkość liter i spacje w nazwie.";

  switch (reason)
  {
    case 2:   // AUTH_EXPIRE
    case 15:  // 4WAY_HANDSHAKE_TIMEOUT
    case 202: // AUTH_FAIL
    case 204: // HANDSHAKE_TIMEOUT
      if (match == Network_match::found && rssi < weak_signal_dbm)
        return "Logowanie nieudane przy słabym sygnale. Zbliż budzik do routera i sprawdź hasło.";
      return "Logowanie odrzucone. Prawdopodobnie złe hasło (możliwe też: WPA3 lub filtr MAC).";
    case 200: // BEACON_TIMEOUT
      return "Sygnał sieci zanika. Zbliż budzik do routera.";
    case 201: // NO_AP_FOUND
      if (match == Network_match::found)
        return "Sieć jest widoczna, ale nie udało się z nią połączyć. Sprawdź tryb zabezpieczeń routera (WPA2).";
      return "Nie znaleziono sieci. Sprawdź nazwę, pasmo 2,4 GHz i zasięg.";
    case 0:
      if (match == Network_match::found)
        return "Router nie odpowiedział w czasie. Możliwy brak adresu IP (DHCP) lub słaby sygnał.";
      break;
    default:
      break;
  }
  return "Nieznana przyczyna. Pobierz log i prześlij go do analizy.";
}
} // namespace wifi_diag
