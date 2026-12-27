#include "memory.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <limits>
#include <span>
#include <string_view>
#include <system_error>

#if defined(__linux__)
#include <dirent.h>
#include <elf.h>
#include <cstring>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

namespace sladar {
namespace {

#if defined(__linux__)

void skip_space(std::string_view text, std::size_t& cursor) noexcept {
    while (cursor < text.size() && text[cursor] == ' ') {
        ++cursor;
    }
}

void skip_token(std::string_view text, std::size_t& cursor) noexcept {
    skip_space(text, cursor);
    while (cursor < text.size() && text[cursor] != ' ') {
        ++cursor;
    }
}

bool parse_mapping(std::string_view line, memory_region& output) {
    memory_region parsed;
    const auto end_address = std::from_chars(line.data(), line.data() + line.size(), parsed.start, 16);
    if (end_address.ec != std::errc{} || end_address.ptr == line.data() + line.size() || *end_address.ptr != '-') {
        return false;
    }
    const auto end = std::from_chars(end_address.ptr + 1, line.data() + line.size(), parsed.end, 16);
    if (end.ec != std::errc{} || end.ptr == line.data() + line.size() || *end.ptr != ' ' ||
        parsed.end <= parsed.start) {
        return false;
    }

    const auto* const permissions = end.ptr + 1;
    const auto remaining = static_cast<std::size_t>(line.data() + line.size() - permissions);
    if (remaining < 5 || permissions[4] != ' ') {
        return false;
    }
    parsed.readable = permissions[0] == 'r';
    parsed.writable = permissions[1] == 'w';
    parsed.executable = permissions[2] == 'x';

    std::size_t cursor = static_cast<std::size_t>(permissions + 4 - line.data());
    parsed.private_mapping = permissions[3] == 'p';
    skip_space(line, cursor);
    const auto offset = std::from_chars(line.data() + cursor, line.data() + line.size(), parsed.file_offset, 16);
    if (offset.ec != std::errc{} || offset.ptr == line.data() + line.size() || *offset.ptr != ' ') {
        return false;
    }
    cursor = static_cast<std::size_t>(offset.ptr - line.data());
    skip_token(line, cursor);  // Device.
    skip_space(line, cursor);
    const auto inode_start = cursor;
    skip_token(line, cursor);  // Inode.
    const bool no_inode = line.substr(inode_start, cursor - inode_start) == "0";
    skip_space(line, cursor);
    if (cursor < line.size()) {
        parsed.path.assign(line.substr(cursor));
    }

    parsed.anonymous =
        no_inode && parsed.file_offset == 0 && (parsed.path.empty() || parsed.path == "[anon: glibc: .bss]");
    output = std::move(parsed);
    return true;
}

// The loader backs full zero-fill pages with anonymous VMAs. Attribute only the
// contiguous portion of those VMAs covered by a writable, file-anchored PT_LOAD.
void append_zero_fill(const process_memory& memory, const std::vector<memory_region>& mappings,
                      std::vector<memory_region>& module) {
    const auto page_size = ::sysconf(_SC_PAGESIZE);
    if (page_size <= 0) {
        return;
    }
    const auto page = static_cast<std::uintptr_t>(page_size);
    const auto header = std::find_if(module.begin(), module.end(),
                                     [](const auto& region) { return region.readable && region.file_offset == 0; });
    if (header == module.end() ||
        std::count_if(module.begin(), module.end(), [](const auto& region) { return region.file_offset == 0; }) != 1) {
        return;
    }

    Elf64_Ehdr elf{};
    constexpr std::size_t max_program_headers = 128;
    std::array<Elf64_Phdr, max_program_headers> programs{};
    if (!header->contains(header->start, sizeof(elf)) || !memory.read(header->start, elf) ||
        std::memcmp(elf.e_ident, ELFMAG, SELFMAG) != 0 || elf.e_ident[EI_CLASS] != ELFCLASS64 ||
        elf.e_ident[EI_DATA] != ELFDATA2LSB || elf.e_machine != EM_X86_64 || elf.e_type != ET_DYN ||
        elf.e_phentsize != sizeof(Elf64_Phdr) || elf.e_phnum == 0 || elf.e_phnum > programs.size() ||
        elf.e_phoff > header->end - header->start) {
        return;
    }
    const auto table = header->start + elf.e_phoff;
    const auto table_size = elf.e_phnum * sizeof(Elf64_Phdr);
    if (!header->contains(table, table_size) || !memory.read(table, programs.data(), table_size)) {
        return;
    }

    const auto segments = std::span{programs}.first(elf.e_phnum);
    const auto origin = std::find_if(segments.begin(), segments.end(), [page](const auto& segment) {
        return segment.p_type == PT_LOAD && segment.p_offset == 0 && segment.p_vaddr % page == 0 &&
               segment.p_filesz >= sizeof(Elf64_Ehdr);
    });
    if (origin == segments.end() || origin->p_vaddr > header->start) {
        return;
    }
    const auto base = header->start - origin->p_vaddr;
    std::vector<memory_region> tails;
    for (const auto& segment : segments) {
        if (segment.p_type != PT_LOAD || (segment.p_flags & (PF_R | PF_W | PF_X)) != (PF_R | PF_W) ||
            segment.p_filesz == 0 || segment.p_filesz >= segment.p_memsz ||
            segment.p_vaddr % page != segment.p_offset % page || segment.p_vaddr > UINTPTR_MAX - base ||
            segment.p_memsz > UINTPTR_MAX - base - segment.p_vaddr ||
            segment.p_filesz > UINT64_MAX - segment.p_offset) {
            continue;
        }
        const auto end = base + segment.p_vaddr + segment.p_memsz;
        const auto last_file_byte = base + segment.p_vaddr + segment.p_filesz - 1;
        const auto padding = page - last_file_byte % page;
        if (padding > UINTPTR_MAX - last_file_byte) {
            continue;
        }
        const auto last_file_offset = segment.p_offset + segment.p_filesz - 1;
        auto start = last_file_byte + padding;
        const auto anchor = std::find_if(module.begin(), module.end(), [&](const auto& region) {
            return region.end == start && region.contains(last_file_byte) && region.readable && region.writable &&
                   !region.executable && region.private_mapping && region.file_offset <= last_file_offset &&
                   last_file_byte - region.start == last_file_offset - region.file_offset;
        });
        if (anchor == module.end()) {
            continue;
        }
        for (const auto& region : mappings) {
            if (region.start != start || start >= end || !region.anonymous || !region.private_mapping ||
                !region.readable || !region.writable || region.executable) {
                continue;
            }
            auto tail = region;
            tail.end = std::min(end, region.end);
            start = tail.end;
            tails.push_back(std::move(tail));
        }
    }
    module.insert(module.end(), tails.begin(), tails.end());
}

class linux_process_memory final : public process_memory {
public:
    explicit linux_process_memory(std::uint32_t pid) noexcept : pid_{pid} {
    }

    [[nodiscard]] bool read(std::uintptr_t address, void* output, std::size_t size) const noexcept override {
        if (size == 0) {
            return true;
        }
        if (output == nullptr || size > static_cast<std::size_t>(std::numeric_limits<ssize_t>::max())) {
            return false;
        }

        iovec local{output, size};
        iovec remote{reinterpret_cast<void*>(address), size};
        const auto result = ::process_vm_readv(static_cast<pid_t>(pid_), &local, 1, &remote, 1, 0);
        return result >= 0 && static_cast<std::size_t>(result) == size;
    }

    [[nodiscard]] std::vector<memory_region> regions() const override {
        std::vector<memory_region> output;
        std::ifstream maps{"/proc/" + std::to_string(pid_) + "/maps"};
        if (!maps) {
            return output;
        }

        std::string line;
        while (std::getline(maps, line)) {
            memory_region region;
            if (parse_mapping(line, region)) {
                output.push_back(std::move(region));
            }
        }
        return output;
    }

    [[nodiscard]] std::vector<memory_region> module_regions(std::string_view path) const override {
        const auto mappings = regions();
        auto module = mappings;
        std::erase_if(module, [path](const auto& region) { return region.path != path; });
        append_zero_fill(*this, mappings, module);
        return module;
    }

private:
    std::uint32_t pid_{};
};

bool decimal_pid(std::string_view text, std::uint32_t& pid) noexcept {
    if (text.empty()) {
        return false;
    }
    std::uint32_t value{};
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || value == 0) {
        return false;
    }
    pid = value;
    return true;
}

#endif

}  // namespace

bool memory_region::contains(std::uintptr_t address, std::size_t size) const noexcept {
    if (end < start || address < start || address > end) {
        return false;
    }
    return size <= end - address;
}

std::vector<memory_region> process_memory::module_regions(std::string_view path) const {
    auto module = regions();
    std::erase_if(module, [path](const auto& region) { return region.path != path; });
    return module;
}

std::string process_memory::string(std::uintptr_t address, std::size_t maximum) const {
    constexpr std::size_t absolute_maximum = 4096;
    constexpr std::size_t chunk_capacity = 64;
    maximum = std::min(maximum, absolute_maximum);
    if (address == 0 || maximum == 0) {
        return {};
    }

    std::string output;
    output.reserve(std::min(maximum, std::size_t{256}));
    std::array<char, chunk_capacity> buffer{};
    std::size_t total = 0;
    while (total < maximum) {
        const auto chunk = std::min(buffer.size(), maximum - total);
        if (!read(address + total, buffer.data(), chunk)) {
            return {};
        }
        for (std::size_t index = 0; index < chunk; ++index) {
            if (buffer[index] == '\0') {
                return output;
            }
            output.push_back(buffer[index]);
        }
        total += chunk;
    }

    // A truncated name is not a valid name. Callers can choose a larger bound.
    return {};
}

std::vector<std::uint8_t> process_memory::bytes(std::uintptr_t address, std::size_t size) const {
    constexpr std::size_t absolute_maximum = 512U * 1024U * 1024U;
    if (size == 0 || size > absolute_maximum) {
        return {};
    }
    std::vector<std::uint8_t> output(size);
    if (!read(address, output.data(), output.size())) {
        return {};
    }
    return output;
}

std::unique_ptr<process_memory> attach_process(std::uint32_t pid, std::string& error) {
#if defined(__linux__)
    if (pid == 0 || pid > static_cast<std::uint32_t>(std::numeric_limits<pid_t>::max())) {
        error = "Invalid process id";
        return {};
    }
    auto memory = std::make_unique<linux_process_memory>(pid);
    if (memory->regions().empty()) {
        error = "Cannot read /proc/" + std::to_string(pid) +
                "/maps: " + std::generic_category().message(errno == 0 ? EACCES : errno);
        return {};
    }
    error.clear();
    return memory;
#else
    (void)pid;
    error = "Process attachment is supported only on Linux";
    return {};
#endif
}

std::optional<process_identity> identify_process(std::uint32_t pid, std::string_view expected_name) {
#if defined(__linux__)
    std::ifstream stat{"/proc/" + std::to_string(pid) + "/stat"};
    std::string line;
    if (!std::getline(stat, line)) {
        return std::nullopt;
    }
    const auto begin_name = line.find('(');
    const auto end_name = line.rfind(')');
    if (begin_name == std::string::npos || end_name == std::string::npos || end_name <= begin_name ||
        std::string_view{line}.substr(begin_name + 1, end_name - begin_name - 1) != expected_name ||
        line.size() - end_name < 4 || line[end_name + 2] == 'Z' || line[end_name + 2] == 'X') {
        return std::nullopt;
    }
    // The name can contain spaces and parentheses. Start at field 3, after its final delimiter.
    const std::string_view fields{line};
    std::size_t cursor = end_name + 2;
    for (int field = 3; field < 22; ++field) {
        skip_token(fields, cursor);
        skip_space(fields, cursor);
    }
    const auto start = cursor;
    skip_token(fields, cursor);
    std::uint64_t start_ticks{};
    const auto end = fields.data() + cursor;
    const auto parsed = std::from_chars(fields.data() + start, end, start_ticks);
    if (parsed.ec == std::errc{} && parsed.ptr == end) {
        return process_identity{pid, start_ticks};
    }
#else
    (void)pid;
    (void)expected_name;
#endif
    return std::nullopt;
}

std::vector<process_identity> find_processes(std::string_view executable_name) {
#if defined(__linux__)
    if (executable_name.empty() || executable_name.size() > 4096) {
        return {};
    }
    DIR* directory = ::opendir("/proc");
    if (directory == nullptr) {
        return {};
    }

    std::vector<process_identity> result;
    while (const dirent* entry = ::readdir(directory)) {
        std::uint32_t pid{};
        if (!decimal_pid(entry->d_name, pid)) {
            continue;
        }
        const auto path = std::string{"/proc/"} + entry->d_name + "/comm";
        std::array<char, 4096> buffer{};
        FILE* file = std::fopen(path.c_str(), "rb");
        if (file == nullptr) {
            continue;
        }
        const auto length = std::fread(buffer.data(), 1, buffer.size(), file);
        const bool failed = std::ferror(file) != 0;
        std::fclose(file);
        if (failed || length == 0) {
            continue;
        }
        std::string_view name{buffer.data(), length};
        if (!name.empty() && name.back() == '\n') {
            name.remove_suffix(1);
        }
        if (name == executable_name) {
            if (const auto identity = identify_process(pid, executable_name)) {
                result.push_back(*identity);
            }
        }
    }
    ::closedir(directory);
    std::ranges::sort(result, {}, &process_identity::pid);
    return result;
#else
    (void)executable_name;
    return {};
#endif
}

}  // namespace sladar
