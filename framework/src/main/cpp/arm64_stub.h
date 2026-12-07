#pragma once
#include <array>
#include <cstdint>
#include <cstring>
namespace candle {
inline std::array<uint8_t, 32> BuildArm64Stub(uintptr_t slot, uint32_t entry) {
    // BTI c; LDR x16, literal; LDAR x0,[x16]; LDUR x16,[x0,#entry]; BR x16; NOP; slot address.
    const uint32_t words[]={0xd503245f,0x580000b0,0xc8dffe00,entry,0xd61f0200,0xd503201f};
    std::array<uint8_t,32> code{};
    std::memcpy(code.data(),words,sizeof(words));std::memcpy(code.data()+24,&slot,8);
    return code;
}
}
