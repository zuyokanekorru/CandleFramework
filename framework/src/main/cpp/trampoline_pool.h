#pragma once
#include <cstdint>
#include <span>
namespace candle {
void* AllocateTrampoline(std::span<const uint8_t> code);
void RetireTrampoline(void* memory);
void SetZygotePid();
}
