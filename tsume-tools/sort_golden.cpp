#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>
int main() {
  std::uint32_t s = 334;
  std::vector<int> key(40);
  for (auto& k : key) { s = s * 1103515245u + 12345u; k = (s >> 16) % 4; }
  std::vector<int> idx(40);
  for (int i = 0; i < 40; ++i) idx[i] = i;
  std::sort(idx.begin(), idx.end(), [&](int a, int b) { return key[a] < key[b]; });
  for (int i : idx) std::printf("%d, ", i);
  std::printf("\n");
}
