#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace sladar::raster_image {

struct dimensions {
    std::uint32_t width{};
    std::uint32_t height{};

    [[nodiscard]] bool valid() const {
        return width > 0 && height > 0 && width <= 4096 && height <= 4096;
    }

    bool operator==(const dimensions&) const = default;
};

inline std::uint32_t integer(std::string_view data, unsigned size, bool little_endian) {
    std::uint32_t result{};
    for (unsigned i = 0; i < size; ++i) {
        const auto byte = static_cast<unsigned char>(data[little_endian ? size - i - 1 : i]);
        result = (result << 8) | byte;
    }
    return result;
}

inline std::uint32_t png_crc(std::string_view bytes) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> entries{};
        for (std::uint32_t i = 0; i < entries.size(); ++i) {
            auto crc = i;
            for (unsigned bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0U);
            entries[i] = crc;
        }
        return entries;
    }();
    std::uint32_t crc = 0xffffffffU;
    for (unsigned char byte : bytes)
        crc = table[(crc ^ byte) & 0xff] ^ (crc >> 8);
    return ~crc;
}

inline bool png(std::string_view bytes) {
    if (!bytes.starts_with("\x89PNG\r\n\x1a\n"))
        return false;
    bytes.remove_prefix(8);
    bool header = false;
    bool pixels = false;
    while (bytes.size() >= 12) {
        const auto size = integer(bytes, 4, false);
        if (size > bytes.size() - 12)
            return false;
        const auto type = bytes.substr(4, 4);
        const auto data = bytes.substr(8, size);
        if (png_crc(bytes.substr(4, 4U + size)) != integer(bytes.substr(8U + size), 4, false))
            return false;
        bytes.remove_prefix(12U + size);
        if (!header) {
            if (type != "IHDR" || size != 13 ||
                !dimensions{integer(data, 4, false), integer(data.substr(4), 4, false)}.valid())
                return false;
            const auto depth = static_cast<unsigned char>(data[8]);
            const auto color = static_cast<unsigned char>(data[9]);
            const bool allowed_depth = depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
            if (!allowed_depth || (color != 0 && color != 2 && color != 3 && color != 4 && color != 6) ||
                (depth < 8 && color != 0 && color != 3) || (depth == 16 && color == 3) || data[10] != 0 ||
                data[11] != 0 || static_cast<unsigned char>(data[12]) > 1)
                return false;
            header = true;
        } else if (type == "IHDR" || type == "acTL") {
            return false;
        } else if (type == "IDAT") {
            pixels = pixels || size > 0;
        } else if (type == "IEND") {
            return pixels && size == 0 && bytes.empty();
        }
    }
    return false;
}

inline bool jpeg(std::string_view bytes) {
    if (!bytes.starts_with("\xff\xd8"))
        return false;
    bytes.remove_prefix(2);
    bool frame = false;
    bool scan = false;
    bool entropy = false;
    while (!bytes.empty()) {
        if (entropy) {
            const auto marker = bytes.find('\xff');
            if (marker == bytes.npos)
                return false;
            bytes.remove_prefix(marker);
        }
        if (!bytes.starts_with('\xff'))
            return false;
        const auto next = bytes.find_first_not_of('\xff');
        if (next == bytes.npos)
            return false;
        const auto marker = static_cast<unsigned char>(bytes[next]);
        bytes.remove_prefix(next + 1);
        if (entropy && (marker == 0 || (marker >= 0xd0 && marker <= 0xd7)))
            continue;
        entropy = false;
        if (marker == 0xd9)
            return frame && scan && bytes.empty();
        if (marker == 0 || marker == 0xd8 || (marker >= 0xd0 && marker <= 0xd7) || bytes.size() < 2)
            return false;
        const auto size = integer(bytes, 2, false);
        if (size < 2 || size > bytes.size())
            return false;
        const auto data = bytes.substr(2, size - 2);
        bytes.remove_prefix(size);
        if (marker >= 0xc0 && marker <= 0xc3) {
            if (frame || data.size() < 6)
                return false;
            const auto components = static_cast<unsigned char>(data[5]);
            if (!components || data.size() != 6U + 3U * components ||
                !dimensions{integer(data.substr(3), 2, false), integer(data.substr(1), 2, false)}.valid())
                return false;
            frame = true;
        } else if (marker == 0xda) {
            if (!frame || data.empty())
                return false;
            const auto components = static_cast<unsigned char>(data[0]);
            if (!components || data.size() != 4U + 2U * components)
                return false;
            scan = entropy = true;
        }
    }
    return false;
}

inline bool webp(std::string_view bytes) {
    if (bytes.size() < 12 || !bytes.starts_with("RIFF") || bytes.substr(8, 4) != "WEBP" ||
        integer(bytes.substr(4), 4, true) != bytes.size() - 8)
        return false;
    bytes.remove_prefix(12);
    std::optional<dimensions> canvas;
    std::optional<dimensions> frame;
    bool first = true;
    while (bytes.size() >= 8) {
        const auto type = bytes.substr(0, 4);
        const auto size = integer(bytes.substr(4), 4, true);
        bytes.remove_prefix(8);
        const auto padded = static_cast<std::size_t>(size) + (size & 1U);
        if (padded > bytes.size())
            return false;
        const auto data = bytes.substr(0, size);
        bytes.remove_prefix(padded);
        if (type == "VP8X") {
            if (!first || size != 10 || (data[0] & 2))
                return false;
            canvas = dimensions{1 + integer(data.substr(4), 3, true), 1 + integer(data.substr(7), 3, true)};
            if (!canvas->valid())
                return false;
        } else if (type == "VP8 ") {
            if (frame || size <= 10 || (data[0] & 1) || data.substr(3, 3) != "\x9d\x01\x2a")
                return false;
            frame = dimensions{integer(data.substr(6), 2, true) & 0x3fffU, integer(data.substr(8), 2, true) & 0x3fffU};
        } else if (type == "VP8L") {
            if (frame || size <= 5 || data[0] != '\x2f')
                return false;
            const auto packed = integer(data.substr(1), 4, true);
            if (packed >> 29)
                return false;
            frame = dimensions{1 + (packed & 0x3fffU), 1 + ((packed >> 14) & 0x3fffU)};
        } else if (type == "ANIM" || type == "ANMF") {
            return false;
        }
        first = false;
    }
    return bytes.empty() && frame && frame->valid() && (!canvas || *canvas == *frame);
}

inline bool validate(std::string_view bytes, std::string_view mime) {
    if (mime == "image/png")
        return png(bytes);
    if (mime == "image/jpeg")
        return jpeg(bytes);
    return mime == "image/webp" && webp(bytes);
}

}  // namespace sladar::raster_image
