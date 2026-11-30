// SPDX-License-Identifier: GPL-3.0-or-later
//
// Text as typed into a field, tidied.
#ifndef UI_TEXT_H
#define UI_TEXT_H

#include <string>

namespace ui {

// Without line breaks (Return can leave one in a field).
inline std::string OneLine(const std::string& raw) {
  std::string out;
  for (char c : raw)
    if (c != '\n' && c != '\r')
      out += c;
  return out;
}

// One line, without the spaces around it; "" for only spaces.
inline std::string Trimmed(const std::string& raw) {
  const std::string text = OneLine(raw);
  const size_t first = text.find_first_not_of(" \t");
  if (first == std::string::npos)
    return {};
  return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

} // namespace ui

#endif
