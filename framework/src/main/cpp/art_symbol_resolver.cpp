#include "art_symbol_resolver.h"
#include "elf_symbols.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstring>
#include <mutex>
namespace candle {
namespace {
struct ArtImage {
    uintptr_t bias = 0;
    std::string path;
    std::vector<std::pair<uintptr_t, uintptr_t>> ranges;
};
int Locate(dl_phdr_info* info, size_t, void* opaque) {
    if (!info->dlpi_name) return 0;
    const char* name = std::strrchr(info->dlpi_name, '/');
    if (std::strcmp(name ? name + 1 : info->dlpi_name, "libart.so")) return 0;
    auto& out = *static_cast<ArtImage*>(opaque);
    out.path = info->dlpi_name; out.bias = info->dlpi_addr;
    for (size_t i=0; i<info->dlpi_phnum; ++i) {
        const auto& p=info->dlpi_phdr[i];
        if (p.p_type == PT_LOAD && p.p_memsz && p.p_vaddr <= UINTPTR_MAX-out.bias &&
            p.p_memsz <= UINTPTR_MAX-out.bias-p.p_vaddr)
            out.ranges.emplace_back(out.bias+p.p_vaddr, out.bias+p.p_vaddr+p.p_memsz);
    }
    return 1;
}
class ArtCache {
public:
    ArtCache() {
        dl_iterate_phdr(Locate, &image_);
        if (image_.path.empty()) return;
        int fd=open(image_.path.c_str(), O_RDONLY|O_CLOEXEC);
        struct stat st{};
        if (fd<0) return;
        if (fstat(fd,&st) || st.st_size<64 || st.st_size>128*1024*1024) { close(fd); return; }
        const size_t size=st.st_size;
        auto* bytes=static_cast<uint8_t*>(mmap(nullptr,size,PROT_READ,MAP_PRIVATE,fd,0));
        close(fd);
        if (bytes==MAP_FAILED) return;
        valid_=symbols_.Load({bytes,size});
        munmap(bytes,size);
    }
    void* Resolve(std::string_view name, bool prefix) const {
        if (!valid_) return nullptr;
        const auto* symbol=symbols_.Find(name,prefix);
        if (!symbol) return nullptr;
        if (!symbol->absolute && symbol->value>UINTPTR_MAX-image_.bias) return nullptr;
        uintptr_t address=symbol->absolute ? symbol->value : image_.bias+symbol->value;
        for (auto [start,end]:image_.ranges) if (address>=start && address<end) return reinterpret_cast<void*>(address);
        return nullptr;
    }
    void Release() { symbols_ = ElfSymbols{}; image_.path.clear(); image_.ranges.clear(); valid_ = false; }
private:
    ArtImage image_;
    ElfSymbols symbols_;
    bool valid_=false;
};
// Constructed once in zygote. No file opens, decompress or locks on individual lookups.
ArtCache& Cache() { static ArtCache cache; return cache; }
}
void* ResolveArtSymbol(std::string_view name) { return Cache().Resolve(name,false); }
void* ResolveArtSymbolPrefix(std::string_view name) { return Cache().Resolve(name,true); }
void ReleaseArtSymbolCache() { Cache().Release(); }
}
