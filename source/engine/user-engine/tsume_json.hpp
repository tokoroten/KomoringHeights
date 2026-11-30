/**
 * @file tsume_json.hpp
 *
 * TSUME fork: a tiny JSON reader/writer for the batch mode (one flat object per line).
 * Values are kept as raw JSON text; helpers decode strings, integers and arrays of strings.
 */
#ifndef KOMORI_TSUME_JSON_HPP_
#define KOMORI_TSUME_JSON_HPP_

#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace komori {
namespace tjson {
inline void SkipWs(const std::string& s, std::size_t& i) {
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) {
    ++i;
  }
}

/// s[i] が '"' のとき、文字列の終わりの次の位置を返す。失敗なら npos。
inline std::size_t SkipString(const std::string& s, std::size_t i) {
  ++i;
  while (i < s.size()) {
    if (s[i] == '\\') {
      i += 2;
    } else if (s[i] == '"') {
      return i + 1;
    } else {
      ++i;
    }
  }
  return std::string::npos;
}

/// s[i] から始まる 1 つの値の終わりの次の位置を返す。失敗なら npos。
inline std::size_t SkipValue(const std::string& s, std::size_t i) {
  if (i >= s.size()) {
    return std::string::npos;
  }
  if (s[i] == '"') {
    return SkipString(s, i);
  }
  if (s[i] == '{' || s[i] == '[') {
    int depth = 0;
    while (i < s.size()) {
      const char c = s[i];
      if (c == '"') {
        i = SkipString(s, i);
        if (i == std::string::npos) {
          return i;
        }
        continue;
      }
      if (c == '{' || c == '[') {
        ++depth;
      } else if (c == '}' || c == ']') {
        if (--depth == 0) {
          return i + 1;
        }
      }
      ++i;
    }
    return std::string::npos;
  }
  while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && s[i] != ' ' && s[i] != '\t' && s[i] != '\r' &&
         s[i] != '\n') {
    ++i;
  }
  return i;
}

inline std::optional<std::string> DecodeString(const std::string& raw);

/// 引用符で囲まない値（数・true・false・null）として正しいか
inline bool IsScalar(const std::string& v) {
  if (v == "true" || v == "false" || v == "null") {
    return true;
  }
  std::size_t i = 0;
  const auto digits = [&]() {
    const auto start = i;
    while (i < v.size() && v[i] >= '0' && v[i] <= '9') {
      ++i;
    }
    return i > start;
  };
  if (i < v.size() && v[i] == '-') {
    ++i;
  }
  if (i < v.size() && v[i] == '0') {
    ++i;
  } else if (!digits()) {
    return false;
  }
  if (i < v.size() && v[i] == '.') {
    ++i;
    if (!digits()) {
      return false;
    }
  }
  if (i < v.size() && (v[i] == 'e' || v[i] == 'E')) {
    ++i;
    if (i < v.size() && (v[i] == '+' || v[i] == '-')) {
      ++i;
    }
    if (!digits()) {
      return false;
    }
  }
  return i == v.size();
}

/// 1 行の JSON オブジェクトを、キー（復号したもの）→ 値の生の文字列に分ける。失敗なら false。
/// キーの重複、復号できないキー、数・true・false・null でない裸の値は失敗とする。
inline bool ParseObject(const std::string& s, std::map<std::string, std::string>& out) {
  std::size_t i = 0;
  SkipWs(s, i);
  if (i >= s.size() || s[i] != '{') {
    return false;
  }
  ++i;
  SkipWs(s, i);
  if (i < s.size() && s[i] == '}') {
    return true;
  }
  while (i < s.size()) {
    SkipWs(s, i);
    if (i >= s.size() || s[i] != '"') {
      return false;
    }
    const auto kend = SkipString(s, i);
    if (kend == std::string::npos) {
      return false;
    }
    const auto key_opt = DecodeString(s.substr(i, kend - i));
    if (!key_opt || out.count(*key_opt)) {
      return false;
    }
    const std::string key = *key_opt;
    i = kend;
    SkipWs(s, i);
    if (i >= s.size() || s[i] != ':') {
      return false;
    }
    ++i;
    SkipWs(s, i);
    const auto vend = SkipValue(s, i);
    if (vend == std::string::npos || vend == i) {
      return false;
    }
    const std::string value = s.substr(i, vend - i);
    if (value.front() != '"' && value.front() != '{' && value.front() != '[' && !IsScalar(value)) {
      return false;
    }
    if (value.front() == '"' && !DecodeString(value)) {
      return false;
    }
    out[key] = value;
    i = vend;
    SkipWs(s, i);
    if (i < s.size() && s[i] == ',') {
      ++i;
      continue;
    }
    if (i < s.size() && s[i] == '}') {
      return true;
    }
    return false;
  }
  return false;
}

/// 生の JSON 文字列（"..."）を復号する。\uXXXX は ASCII だけ受け付ける。
inline std::optional<std::string> DecodeString(const std::string& raw) {
  if (raw.size() < 2 || raw.front() != '"' || raw.back() != '"') {
    return std::nullopt;
  }
  std::string out;
  for (std::size_t i = 1; i + 1 < raw.size(); ++i) {
    char c = raw[i];
    if (c != '\\') {
      out.push_back(c);
      continue;
    }
    if (++i + 1 > raw.size() - 1) {
      return std::nullopt;
    }
    c = raw[i];
    switch (c) {
      case '"':
      case '\\':
      case '/':
        out.push_back(c);
        break;
      case 'n':
        out.push_back('\n');
        break;
      case 't':
        out.push_back('\t');
        break;
      case 'r':
        out.push_back('\r');
        break;
      case 'b':
        out.push_back('\b');
        break;
      case 'f':
        out.push_back('\f');
        break;
      case 'u': {
        if (i + 4 >= raw.size()) {
          return std::nullopt;
        }
        unsigned long code = 0;
        for (std::size_t k = i + 1; k <= i + 4; ++k) {
          const char h = raw[k];
          int d = -1;
          if (h >= '0' && h <= '9') {
            d = h - '0';
          } else if (h >= 'a' && h <= 'f') {
            d = h - 'a' + 10;
          } else if (h >= 'A' && h <= 'F') {
            d = h - 'A' + 10;
          }
          if (d < 0) {
            return std::nullopt;
          }
          code = code * 16 + static_cast<unsigned long>(d);
        }
        if (code >= 0x80) {
          return std::nullopt;
        }
        out.push_back(static_cast<char>(code));
        i += 4;
        break;
      }
      default:
        return std::nullopt;
    }
  }
  return out;
}

inline std::optional<std::uint64_t> DecodeUint(const std::string& raw) {
  if (raw.empty()) {
    return std::nullopt;
  }
  std::uint64_t v = 0;
  for (const char c : raw) {
    if (c < '0' || c > '9') {
      return std::nullopt;
    }
    const auto d = static_cast<std::uint64_t>(c - '0');
    if (v > (std::numeric_limits<std::uint64_t>::max() - d) / 10) {
      return std::nullopt;  // 桁あふれ
    }
    v = v * 10 + d;
  }
  return v;
}

inline std::optional<std::vector<std::string>> DecodeStringArray(const std::string& raw) {
  std::vector<std::string> out;
  std::size_t i = 0;
  SkipWs(raw, i);
  if (i >= raw.size() || raw[i] != '[') {
    return std::nullopt;
  }
  ++i;
  SkipWs(raw, i);
  if (i < raw.size() && raw[i] == ']') {
    return out;
  }
  while (i < raw.size()) {
    SkipWs(raw, i);
    if (i >= raw.size() || raw[i] != '"') {
      return std::nullopt;
    }
    const auto end = SkipString(raw, i);
    if (end == std::string::npos) {
      return std::nullopt;
    }
    auto str = DecodeString(raw.substr(i, end - i));
    if (!str) {
      return std::nullopt;
    }
    out.push_back(*str);
    i = end;
    SkipWs(raw, i);
    if (i < raw.size() && raw[i] == ',') {
      ++i;
      continue;
    }
    if (i < raw.size() && raw[i] == ']') {
      return out;
    }
    return std::nullopt;
  }
  return std::nullopt;
}

inline std::string Quote(const std::string& s) {
  std::string out = "\"";
  for (const char c : s) {
    switch (c) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (static_cast<unsigned char>(c) < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(static_cast<unsigned char>(c)));
          out += buf;
        } else {
          out.push_back(c);
        }
    }
  }
  out.push_back('"');
  return out;
}
}  // namespace tjson
}  // namespace komori

#endif  // KOMORI_TSUME_JSON_HPP_
