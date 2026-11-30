// SPDX-License-Identifier: GPL-3.0-or-later
//
// Matching a search's words against names, for sources that search by
// looking through what they list (a media server that cannot search
// itself, a drive): every word, anywhere, in any case.
#ifndef BROWSE_MATCH_H
#define BROWSE_MATCH_H

#include <algorithm>
#include <string>
#include <vector>

namespace browse {

// Lower case for matching: ASCII, and the Latin-1 letters ("Å" is "å").
inline std::string FoldCase(const std::string& s) {
  std::string out = s;
  for (size_t i = 0; i < out.size(); i++) {
    const unsigned char c = (unsigned char)out[i];
    if (c >= 'A' && c <= 'Z') {
      out[i] = (char)(c - 'A' + 'a');
    } else if (c == 0xc3 && i + 1 < out.size()) {
      const unsigned char d = (unsigned char)out[i + 1];
      if (d >= 0x80 && d <= 0x9e && d != 0x97) // À..Þ but not ×
        out[i + 1] = (char)(d + 0x20);
      i++;
    }
  }
  return out;
}

// The words of 'query', case folded.
inline std::vector<std::string> SearchWords(const std::string& query) {
  std::vector<std::string> words;
  const std::string q = FoldCase(query);
  size_t at = 0;
  while (at < q.size()) {
    const size_t begin = q.find_first_not_of(" \t", at);
    if (begin == std::string::npos)
      break;
    const size_t end = std::min(q.find_first_of(" \t", begin), q.size());
    words.push_back(q.substr(begin, end - begin));
    at = end;
  }
  return words;
}

// Whether 'text' holds every one of 'words' (none: no match).
inline bool MatchesWords(const std::string& text, const std::vector<std::string>& words) {
  if (words.empty())
    return false;
  const std::string folded = FoldCase(text);
  for (const std::string& w : words)
    if (folded.find(w) == std::string::npos)
      return false;
  return true;
}

} // namespace browse

#endif
