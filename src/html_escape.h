/**
 * @file html_escape.h
 * @brief Escaping of values placed into the configuration page.
 */

#pragma once
#include <string>

/**
 * @brief Escapes a value so that it can be placed inside a quoted HTML attribute.
 *        The browser decodes it, so the form sends the original value back.
 * @param text Zero terminated value.
 */
inline std::string escape_html(const char* text)
{
  std::string out;
  for (const char* c = text; *c != '\0'; ++c)
  {
    switch (*c)
    {
      case '&':
        out += "&amp;";
        break;
      case '<':
        out += "&lt;";
        break;
      case '>':
        out += "&gt;";
        break;
      case '"':
        out += "&quot;";
        break;
      case '\'':
        out += "&#39;";
        break;
      default:
        out += *c;
    }
  }
  return out;
}
