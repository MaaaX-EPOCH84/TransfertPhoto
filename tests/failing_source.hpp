#pragma once

// Une source qui lâche au-delà d'un certain octet : téléphone débranché,
// carte arrachée.

#include "core/source.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace test_support {

class FailingSource final : public transfertphoto::Source {
public:
    FailingSource(std::vector<std::uint8_t> bytes, std::uint64_t limit) : bytes_(std::move(bytes)), limit_(limit) {}

    std::string display_name() const override { return "lâche"; }
    bool is_available() const override { return true; }
    transfertphoto::ScanResult scan(const std::function<void(const transfertphoto::SourceEntry&)>&,
                                    std::stop_token) override
    {
        return {};
    }
    std::size_t read_range(std::string_view, std::uint64_t offset, std::span<std::byte> buffer,
                           std::error_code& error) override
    {
        if (offset + buffer.size() > limit_) {
            error = std::make_error_code(std::errc::io_error);
            return 0;
        }
        error.clear();
        if (offset >= bytes_.size())
            return 0;
        const auto count = std::min<std::size_t>(buffer.size(), bytes_.size() - static_cast<std::size_t>(offset));
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(offset), count,
                    reinterpret_cast<std::uint8_t*>(buffer.data()));
        return count;
    }

private:
    std::vector<std::uint8_t> bytes_;
    std::uint64_t limit_;
};

} // namespace test_support
