#include "trampoline_pool.h"
#include "arm64_stub.h"
#include <atomic>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>
namespace candle {
namespace {
constexpr size_t kCapacity=4096, kStubSize=32;
uint8_t* code_pool=nullptr;
uintptr_t* methods=nullptr;
uint32_t entry_instruction=0;
std::atomic<size_t> used{0};
pid_t zygote_pid=0;
static_assert(std::atomic<size_t>::is_always_lock_free);
bool Prepare(uint32_t entry) {
    if (getpid()!=zygote_pid || !zygote_pid) return false;
    const size_t pagesize=static_cast<size_t>(sysconf(_SC_PAGESIZE));
    const size_t code_size=(kCapacity*kStubSize+pagesize-1)&~(pagesize-1);
    const size_t data_size=(kCapacity*sizeof(uintptr_t)+pagesize-1)&~(pagesize-1);
    auto* slots=static_cast<uintptr_t*>(mmap(nullptr,data_size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0));
    if (slots==MAP_FAILED) return false;
    auto* code=static_cast<uint8_t*>(mmap(nullptr,code_size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0));
    if (code==MAP_FAILED) { munmap(slots,data_size); return false; }
    for (size_t i=0;i<kCapacity;++i) {
        auto stub=BuildArm64Stub(reinterpret_cast<uintptr_t>(slots+i),entry);
        std::memcpy(code+i*kStubSize,stub.data(),stub.size());
    }
    __builtin___clear_cache(reinterpret_cast<char*>(code),reinterpret_cast<char*>(code+code_size));
    if (mprotect(code,code_size,PROT_READ|PROT_EXEC)) {
        munmap(code,code_size); munmap(slots,data_size); return false;
    }
    methods=slots; code_pool=code; entry_instruction=entry;
    return true;
}
}
void SetZygotePid() { zygote_pid=getpid(); }
void* AllocateTrampoline(std::span<const uint8_t> data) {
    // Fail closed if LSPlant's ARM64 trampoline ABI changes; never use its shared memfd fallback.
    if (data.size()!=20) return nullptr;
    uint32_t load=0,entry=0,branch=0;
    uintptr_t method=0;
    std::memcpy(&load,data.data(),4); std::memcpy(&entry,data.data()+4,4);
    std::memcpy(&branch,data.data()+8,4); std::memcpy(&method,data.data()+12,8);
    if (load!=0x58000060 || (entry&0xffe00fff)!=0xf8400010 || branch!=0xd61f0200 || !method) return nullptr;
    if (!code_pool && !Prepare(entry)) return nullptr;
    if (entry!=entry_instruction) return nullptr;
    size_t slot=used.load(std::memory_order_relaxed);
    do { if (slot>=kCapacity) return nullptr; }
    while (!used.compare_exchange_weak(slot,slot+1,std::memory_order_relaxed));
    // Each child's slots and allocation counter become private on fork, while code stays shared RX.
    std::atomic_ref<uintptr_t>(methods[slot]).store(method,std::memory_order_release);
    return code_pool+slot*kStubSize;
}
// Never reuse a published stub: an in-flight call may still hold its entry address after unhook.
void RetireTrampoline(void*) {}
}
