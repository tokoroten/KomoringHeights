/**
 * @file certificate.hpp
 *
 * TSUME fork: certificates of KomoringHeights' answers, in the format of TSUME's checker
 * (`tools/tsume-solver/src/cdfpn/unbounded.rs`, section "Certificates", `verify_certificate`).
 *
 * The game of the certificates: the attacker's checks and the defender's legal replies (all promotions and
 * non-promotions, pawn-drop mate excluded), each list in USI order (byte order of the USI spelling); positions are
 * compared whole (board, both hands, side to move), never by hash. A certificate is `<tag>.<body>`, the body the
 * list of move indices as LEB128 varints in base64url without padding.
 *
 * - `nm2` (no mate at any length): a closed set S of attack positions. From a defence root, first the index of the
 *   reply that enters S; from an attack root, the root is in S. Then, for the members in the order they are first
 *   reached (breadth first), for each check in order, the index of one reply whose position is in S.
 * - `m1` (mate): a proof walked depth first. At an attack position not yet proved, the index of its check; at the
 *   defence position after it, every legal reply in order (no reply: mate). A position reached again is proved
 *   already; one still on the walk is refused.
 *
 * The builders below read KomoringHeights' transposition table for hints only. What they emit is checked by TSUME's
 * own checker, which trusts nothing but the rules of moves.
 */
#ifndef KOMORI_CERTIFICATE_HPP_
#define KOMORI_CERTIFICATE_HPP_

#include <cstdint>
#include <string>
#include <vector>

namespace komori {
/// 証明書を作った結果
struct CertificateResult {
  std::string kind;         ///< "nm2" / "m1" / ""（作らなかった）
  bool built{false};        ///< 証明書ができたか
  std::string certificate;  ///< `<tag>.<base64url>`
  std::uint64_t positions{0};  ///< 証明書の局面の数（nm2: S の大きさ、m1: 証明した攻め方の局面の数）
  std::uint64_t choices{0};    ///< 添字の数
  std::uint64_t bytes{0};      ///< 添字の varint のバイト数
  std::uint64_t steps{0};      ///< 組み立ての歩数（展開した攻め方の局面の数、やり直しを含む）
  std::uint64_t search_nodes{0};  ///< 組み立て中に追加で探索したノード数（m1 の補いの探索）
  std::uint32_t max_depth{0};     ///< 組み立てで達した最大の手数（根から）
  std::string reason;             ///< できなかった理由
  std::string method;             ///< nm2 の組み立て方（"dfs" / "bfs"）
};

/// LEB128 varint + base64url（パディングなし）で `<tag>.<body>` を作る
inline std::string EncodeCertificate(const std::string& tag, const std::vector<std::uint32_t>& choices,
                                     std::uint64_t& n_bytes) {
  static constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::vector<std::uint8_t> bytes;
  bytes.reserve(choices.size());
  for (auto v : choices) {
    while (true) {
      const auto low = static_cast<std::uint8_t>(v & 0x7f);
      v >>= 7;
      if (v == 0) {
        bytes.push_back(low);
        break;
      }
      bytes.push_back(low | 0x80);
    }
  }
  n_bytes = bytes.size();
  std::string out = tag + ".";
  out.reserve(tag.size() + 1 + bytes.size() * 4 / 3 + 4);
  for (std::size_t i = 0; i < bytes.size(); i += 3) {
    const std::size_t len = std::min<std::size_t>(3, bytes.size() - i);
    std::uint32_t n = 0;
    for (std::size_t j = 0; j < len; ++j) {
      n |= static_cast<std::uint32_t>(bytes[i + j]) << (16 - 8 * j);
    }
    for (std::size_t j = 0; j <= len; ++j) {
      out.push_back(kB64[(n >> (18 - 6 * j)) & 63]);
    }
  }
  return out;
}
/// TSUME fork (debug): nm2 / m1 の証明書を自分の手生成で読み、検査器と同じ規則で確かめた結果と中身を文字にする。
/// 攻め方は、根の手番が王手されていれば相手、そうでなければ手番。verbose なら局面と手を並べる。
std::string DescribeCertificate(const std::string& sfen, const std::string& certificate, bool verbose);
}  // namespace komori

#endif  // KOMORI_CERTIFICATE_HPP_
