#include "schema.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace {

constexpr std::uint32_t pt_load = 1;
constexpr std::uint32_t pf_execute = 1;
constexpr std::uint32_t pf_write = 2;
constexpr std::uint32_t pf_read = 4;

struct elf_header {
    std::array<unsigned char, 16> ident{};
    std::uint16_t type{};
    std::uint16_t machine{};
    std::uint32_t version{};
    std::uint64_t entry{};
    std::uint64_t program_offset{};
    std::uint64_t section_offset{};
    std::uint32_t flags{};
    std::uint16_t header_size{};
    std::uint16_t program_size{};
    std::uint16_t program_count{};
    std::uint16_t section_size{};
    std::uint16_t section_count{};
    std::uint16_t section_names{};
};

struct program_header {
    std::uint32_t type{};
    std::uint32_t flags{};
    std::uint64_t offset{};
    std::uint64_t virtual_address{};
    std::uint64_t physical_address{};
    std::uint64_t file_size{};
    std::uint64_t memory_size{};
    std::uint64_t alignment{};
};

class file_memory final : public sladar::process_memory {
public:
    file_memory(std::vector<std::uint8_t> bytes, std::vector<sladar::memory_region> regions,
                std::vector<std::size_t> file_offsets, std::vector<std::size_t> file_sizes)
        : bytes_{std::move(bytes)},
          regions_{std::move(regions)},
          file_offsets_{std::move(file_offsets)},
          file_sizes_{std::move(file_sizes)} {
    }

    [[nodiscard]] bool read(std::uintptr_t address, void* output, std::size_t size) const noexcept override {
        if (size == 0) {
            return true;
        }
        for (std::size_t index = 0; index < regions_.size(); ++index) {
            const auto& region = regions_[index];
            if (!region.readable || !region.contains(address, size)) {
                continue;
            }
            const auto offset = address - region.start;
            const auto file_offset = file_offsets_[index] + offset;
            const auto backed = offset < file_sizes_[index] ? file_sizes_[index] - offset : 0;
            const auto copied = std::min(size, backed);
            if (copied != 0) {
                std::memcpy(output, bytes_.data() + file_offset, copied);
            }
            std::memset(static_cast<std::byte*>(output) + copied, 0, size - copied);
            return true;
        }
        return false;
    }

    [[nodiscard]] std::vector<sladar::memory_region> regions() const override {
        return regions_;
    }

private:
    std::vector<std::uint8_t> bytes_;
    std::vector<sladar::memory_region> regions_;
    std::vector<std::size_t> file_offsets_;
    std::vector<std::size_t> file_sizes_;
};

template <typename T>
bool read_at(const std::vector<std::uint8_t>& bytes, std::size_t offset, T& output) {
    if (offset > bytes.size() || sizeof(T) > bytes.size() - offset) {
        return false;
    }
    std::memcpy(&output, bytes.data() + offset, sizeof(output));
    return true;
}

std::shared_ptr<sladar::process_memory> load_elf(const std::string& path, std::string& error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        error = "cannot open module";
        return {};
    }
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    elf_header header{};
    constexpr std::array<unsigned char, 4> magic{0x7f, 'E', 'L', 'F'};
    if (!read_at(bytes, 0, header) || header.ident[0] != magic[0] || header.ident[1] != magic[1] ||
        header.ident[2] != magic[2] || header.ident[3] != magic[3] || header.ident[4] != 2 || header.ident[5] != 1 ||
        header.machine != 62 || header.program_size != sizeof(program_header) || header.program_count == 0 ||
        header.program_offset > bytes.size() ||
        static_cast<std::size_t>(header.program_count) * sizeof(program_header) >
            bytes.size() - static_cast<std::size_t>(header.program_offset)) {
        error = "module is not a supported little-endian x86-64 ELF";
        return {};
    }

    std::vector<sladar::memory_region> regions;
    std::vector<std::size_t> file_offsets;
    std::vector<std::size_t> file_sizes;
    for (std::uint16_t index = 0; index < header.program_count; ++index) {
        program_header program{};
        const auto offset = static_cast<std::size_t>(header.program_offset) + index * sizeof(program);
        if (!read_at(bytes, offset, program)) {
            error = "module has a truncated program header";
            return {};
        }
        if (program.type != pt_load || program.memory_size == 0) {
            continue;
        }
        if (program.file_size > program.memory_size || program.offset > bytes.size() ||
            program.file_size > bytes.size() - static_cast<std::size_t>(program.offset) ||
            program.virtual_address > UINTPTR_MAX - program.memory_size) {
            error = "module has an invalid load segment";
            return {};
        }
        if (program.offset + program.file_size > bytes.size()) {
            error = "module has a truncated load segment";
            return {};
        }
        regions.push_back(sladar::memory_region{
            .start = static_cast<std::uintptr_t>(program.virtual_address),
            .end = static_cast<std::uintptr_t>(program.virtual_address + program.memory_size),
            .readable = (program.flags & pf_read) != 0,
            .writable = (program.flags & pf_write) != 0,
            .executable = (program.flags & pf_execute) != 0,
            .path = path,
        });
        file_offsets.push_back(static_cast<std::size_t>(program.offset));
        file_sizes.push_back(static_cast<std::size_t>(program.file_size));
    }
    if (regions.empty()) {
        error = "module has no loadable regions";
        return {};
    }
    return std::make_shared<file_memory>(std::move(bytes), std::move(regions), std::move(file_offsets),
                                         std::move(file_sizes));
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: sladar_verify /path/to/libclient.so\n";
        return 2;
    }
    std::string error;
    auto memory = load_elf(argv[1], error);
    if (!memory) {
        std::cerr << error << '\n';
        return 1;
    }
    sladar::radar_bindings bindings;
    sladar::schema_resolver resolver(memory, argv[1]);
    if (!resolver.resolve(bindings, error)) {
        std::cerr << error << '\n';
        return 1;
    }
    std::cout << std::hex << "entity_system=0x" << bindings.entity_system << " local_controller=0x"
              << bindings.local_controller << " entity_list=0x" << bindings.entity_list << " identity_size=0x"
              << bindings.identity_size << " pawn_handle=0x" << bindings.pawn_handle << " player_name=0x"
              << bindings.player_name << " health=0x" << bindings.health << " life_state=0x" << bindings.life_state
              << " team=0x" << bindings.team << " armor=0x" << bindings.armor << " scene_node=0x" << bindings.scene_node
              << " origin=0x" << bindings.origin << " eye_angles=0x" << bindings.eye_angles << " weapon_services=0x"
              << bindings.weapon_services << " active_weapon=0x" << bindings.active_weapon << " owner=0x"
              << bindings.owner << " designer_name=0x" << bindings.designer_name << " spotted_state=0x"
              << bindings.spotted_state << " spotted=0x" << bindings.spotted << " competitive_color=0x"
              << bindings.competitive_color << " smoke_active=0x" << bindings.smoke_active
              << " smoke_detonation_position=0x" << bindings.smoke_detonation_position << " incendiary=0x"
              << bindings.incendiary << '\n';
    std::cout << "Static radar binding verification passed; engine code was not loaded or executed.\n";
}
