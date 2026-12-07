#pragma once

#include <string_view>

namespace candle {
void* ResolveArtSymbol(std::string_view name);
void* ResolveArtSymbolPrefix(std::string_view prefix);
void ReleaseArtSymbolCache();
}  // namespace candle
