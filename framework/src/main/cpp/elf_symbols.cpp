#include "elf_symbols.h"
#include <algorithm>
#include <cstring>
#include <elf.h>
#include <mutex>
extern "C" {
#include "xz.h"
}
namespace candle {
namespace {
bool Bounds(size_t size, uint64_t offset, uint64_t length) {
    return offset <= size && length <= size - offset;
}
template<class T> bool ReadAt(std::span<const uint8_t> file, uint64_t at, T& value) {
    if (!Bounds(file.size(), at, sizeof(T))) return false;
    std::memcpy(&value, file.data() + at, sizeof(T));
    return true;
}
bool StringAt(std::span<const uint8_t> strings, size_t offset, std::string_view& result) {
    if (offset >= strings.size()) return false;
    const char* start = reinterpret_cast<const char*>(strings.data() + offset);
    const void* end = std::memchr(start, 0, strings.size() - offset);
    if (!end) return false;
    result = {start, static_cast<size_t>(static_cast<const char*>(end) - start)};
    return true;
}
}
bool DecodeMiniDebug(std::span<const uint8_t> input, std::vector<uint8_t>& output) {
    output.clear();
    if (input.size() > 16 * 1024 * 1024 || input.size() < 24) return false;
    static std::once_flag crc;
    std::call_once(crc, [] { xz_crc32_init(); xz_crc64_init(); });
    // SINGLE mode uses the bounded output as its dictionary; no header-controlled allocation.
    auto* dec = xz_dec_init(XZ_SINGLE, 0);
    if (!dec) return false;
    bool success = false;
    for (size_t capacity = 1024 * 1024; capacity <= 32 * 1024 * 1024; capacity *= 2) {
        output.resize(capacity);
        xz_buf buf{};
        buf.in = input.data(); buf.in_size = input.size();
        buf.out = output.data(); buf.out_size = output.size();
        xz_dec_reset(dec);
        const auto status = xz_dec_run(dec, &buf);
        if (status == XZ_STREAM_END && buf.in_pos == input.size()) {
            output.resize(buf.out_pos); success = true; break;
        }
        if (status != XZ_BUF_ERROR) break;
    }
    xz_dec_end(dec);
    if (!success) output.clear();
    return success;
}
bool ElfSymbols::Load(std::span<const uint8_t> file) {
    symbols_.clear(); name_bytes_ = 0;
    if (!Read(file, false)) { symbols_.clear(); return false; }
    std::sort(symbols_.begin(), symbols_.end(), [](const auto& a, const auto& b) {
        if (a.name != b.name) return a.name < b.name;
        return a.value < b.value;
    });
    symbols_.erase(std::unique(symbols_.begin(), symbols_.end(), [](const auto& a, const auto& b) {
        return a.name == b.name && a.value == b.value && a.absolute == b.absolute;
    }), symbols_.end());
    return !symbols_.empty();
}
bool ElfSymbols::Read(std::span<const uint8_t> file, bool mini) {
    Elf64_Ehdr header{};
    if (!ReadAt(file, 0, header) || std::memcmp(header.e_ident, ELFMAG, SELFMAG) ||
        header.e_ident[EI_CLASS] != ELFCLASS64 || header.e_ident[EI_DATA] != ELFDATA2LSB ||
        header.e_ident[EI_VERSION] != EV_CURRENT || header.e_version != EV_CURRENT ||
        header.e_machine != EM_AARCH64 || (header.e_type != ET_DYN && header.e_type != ET_EXEC) ||
        header.e_ehsize != sizeof(header) ||
        header.e_shentsize != sizeof(Elf64_Shdr) || !header.e_shnum ||
        !Bounds(file.size(), header.e_shoff, uint64_t(header.e_shnum) * sizeof(Elf64_Shdr))) return false;
    std::vector<Elf64_Shdr> sections(header.e_shnum);
    std::memcpy(sections.data(), file.data() + header.e_shoff, sections.size() * sizeof(Elf64_Shdr));
    std::span<const uint8_t> names{};
    if (header.e_shstrndx != SHN_UNDEF) {
        if (header.e_shstrndx >= sections.size()) return false;
        const auto& s = sections[header.e_shstrndx];
        if (s.sh_type != SHT_STRTAB || !Bounds(file.size(), s.sh_offset, s.sh_size)) return false;
        names = file.subspan(s.sh_offset, s.sh_size);
    }
    bool seen_debug = false;
    for (const auto& table : sections) {
        if (table.sh_type == SHT_SYMTAB || table.sh_type == SHT_DYNSYM) {
            if (table.sh_entsize != sizeof(Elf64_Sym) || table.sh_size % sizeof(Elf64_Sym) ||
                table.sh_link >= sections.size() || !Bounds(file.size(), table.sh_offset, table.sh_size) ||
                table.sh_size / sizeof(Elf64_Sym) > 1000000) return false;
            const auto& str = sections[table.sh_link];
            if (str.sh_type != SHT_STRTAB || !Bounds(file.size(), str.sh_offset, str.sh_size)) return false;
            const auto strings = file.subspan(str.sh_offset, str.sh_size);
            for (uint64_t at = table.sh_offset; at < table.sh_offset + table.sh_size; at += sizeof(Elf64_Sym)) {
                Elf64_Sym sym{}; ReadAt(file, at, sym);
                auto type = ELF64_ST_TYPE(sym.st_info);
                if (!sym.st_value || sym.st_shndx == SHN_UNDEF ||
                    (type != STT_FUNC && type != STT_OBJECT && type != STT_NOTYPE)) continue;
                if (sym.st_shndx != SHN_ABS && sym.st_shndx >= sections.size()) return false;
                std::string_view name;
                if (!StringAt(strings, sym.st_name, name)) return false;
                if (name.size() > 16384 || symbols_.size() >= 200000 || name.size() > 32*1024*1024-name_bytes_) return false;
                name_bytes_ += name.size();
                if (!name.empty()) symbols_.push_back({std::string(name), sym.st_value, sym.st_shndx == SHN_ABS});
            }
        }
        if (!mini && !names.empty()) {
            std::string_view name;
            if (!StringAt(names, table.sh_name, name)) return false;
            if (name == ".gnu_debugdata") {
                if (seen_debug) return false;
                seen_debug = true;
                if (!Bounds(file.size(), table.sh_offset, table.sh_size)) return false;
                std::vector<uint8_t> decoded;
                if (!DecodeMiniDebug(file.subspan(table.sh_offset, table.sh_size), decoded) || !Read(decoded, true)) return false;
            }
        }
    }
    return true;
}
const ElfSymbol* ElfSymbols::Find(std::string_view needle, bool prefix) const {
    if (needle.empty() || needle.find('\0') != std::string_view::npos) return nullptr;
    auto it = std::lower_bound(symbols_.begin(), symbols_.end(), needle,
        [](const auto& a, auto b) { return a.name < b; });
    const ElfSymbol* result = nullptr;
    for (; it != symbols_.end(); ++it) {
        const bool match = prefix ? std::string_view(it->name).starts_with(needle) : it->name == needle;
        if (!match) break;
        if (result && (result->value != it->value || result->absolute != it->absolute)) return nullptr;
        result = &*it;
    }
    return result;
}
}
