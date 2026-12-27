#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sladar {

struct memory_region {
    std::uintptr_t start{};
    std::uintptr_t end{};
    bool readable{};
    bool writable{};
    bool executable{};
    std::string path;
    std::uint64_t file_offset{};
    bool private_mapping{};
    bool anonymous{};

    [[nodiscard]] bool contains(std::uintptr_t address, std::size_t size = 1) const noexcept;
};

class process_memory {
public:
    virtual ~process_memory() = default;
    [[nodiscard]] virtual bool read(std::uintptr_t address, void* output, std::size_t size) const noexcept = 0;
    [[nodiscard]] virtual std::vector<memory_region> regions() const = 0;

    [[nodiscard]] virtual std::vector<memory_region> module_regions(std::string_view path) const;

    template <typename T>
    [[nodiscard]] bool read(std::uintptr_t address, T& output) const noexcept {
        return read(address, &output, sizeof(output));
    }

    template <typename T>
    [[nodiscard]] T value(std::uintptr_t address, T fallback = {}) const noexcept {
        T output{};
        return read(address, output) ? output : fallback;
    }

    [[nodiscard]] std::string string(std::uintptr_t address, std::size_t maximum = 128) const;
    [[nodiscard]] std::vector<std::uint8_t> bytes(std::uintptr_t address, std::size_t size) const;
};

[[nodiscard]] std::unique_ptr<process_memory> attach_process(std::uint32_t pid, std::string& error);

struct process_identity {
    std::uint32_t pid{};
    std::uint64_t start_ticks{};
    bool operator==(const process_identity&) const = default;
};

[[nodiscard]] std::optional<process_identity> identify_process(std::uint32_t pid, std::string_view expected_name);
[[nodiscard]] std::vector<process_identity> find_processes(std::string_view executable_name);

}  // namespace sladar
