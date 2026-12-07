#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace candle {
struct ElfSymbol { std::string name; uint64_t value; bool absolute; };
// Owns names; no references to unmapped files. Rejects malformed and ambiguous symbols.
class ElfSymbols {
public:
    bool Load(std::span<const uint8_t> file);
    const ElfSymbol* Find(std::string_view name, bool prefix) const;
    size_t size() const { return symbols_.size(); }
private:
    bool Read(std::span<const uint8_t> file, bool mini);
    std::vector<ElfSymbol> symbols_;
    size_t name_bytes_ = 0;
};
bool DecodeMiniDebug(std::span<const uint8_t> input, std::vector<uint8_t>& output);
}
