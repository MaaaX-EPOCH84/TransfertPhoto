#pragma once

// Un appareil simulé, à brancher et débrancher pendant un essai : ses
// fichiers vivent en mémoire, sans chemin local ni corbeille, comme sur un
// téléphone. La source tient l'appareil par un pointeur partagé, et sert
// encore après un débranchement.

#include "core/device.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace test_support {

struct FakeDevice {
    transfertphoto::DeviceInfo info;
    std::map<std::string, std::string> files; // contenu par chemin
    std::chrono::system_clock::time_point modified{};
    bool plugged = true;
    bool can_delete = true;
    std::error_code deletion_failure; // rendue par toute suppression
    std::vector<std::string> deleted;
    // Ce que les lectures ont coûté : par fichier, le nombre d'ouvertures et
    // d'octets rendus.
    std::map<std::string, int> opens;
    std::map<std::string, std::uint64_t> bytes;
    // Appelées avant chaque lecture et chaque suppression, pour débrancher
    // l'appareil au moment voulu.
    std::function<void(std::string_view path, std::uint64_t offset)> on_read;
    std::function<void(std::string_view path)> on_remove;
};

class FakeDeviceSource final : public transfertphoto::Source {
public:
    FakeDeviceSource(std::shared_ptr<FakeDevice> device, std::string name)
        : device_(std::move(device)), name_(std::move(name))
    {
    }

    std::string display_name() const override { return name_; }
    bool is_available() const override { return device_ && device_->plugged; }
    bool is_device() const override { return true; }

    transfertphoto::ScanResult scan(const std::function<void(const transfertphoto::SourceEntry&)>& on_entry,
                                    std::stop_token stop) override
    {
        if (!is_available())
            return {transfertphoto::ScanOutcome::source_unavailable, {}};
        for (const auto& [path, content] : device_->files) {
            if (stop.stop_requested())
                return {transfertphoto::ScanOutcome::interrupted, {}};
            on_entry({path, content.size(), device_->modified, false});
            if (!is_available())
                return {transfertphoto::ScanOutcome::source_unavailable, {}};
        }
        return {};
    }

    std::size_t read_range(std::string_view relative_path, std::uint64_t offset, std::span<std::byte> buffer,
                           std::error_code& error) override
    {
        return open_file(relative_path)->read(offset, buffer, error);
    }

    std::unique_ptr<transfertphoto::SourceFile> open_file(std::string_view relative_path) override
    {
        return std::make_unique<File>(*this, relative_path);
    }

private:
    class File final : public transfertphoto::SourceFile {
    public:
        File(FakeDeviceSource& owner, std::string_view path) : owner_(owner), path_(path) {}
        std::size_t read(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error) override
        {
            if (owner_.device_ && !opened_)
                ++owner_.device_->opens[path_];
            opened_ = true;
            const auto count = owner_.read_at(path_, offset, buffer, error);
            if (owner_.device_)
                owner_.device_->bytes[path_] += count;
            return count;
        }

    private:
        FakeDeviceSource& owner_;
        std::string path_;
        bool opened_ = false;
    };

    std::size_t read_at(std::string_view relative_path, std::uint64_t offset, std::span<std::byte> buffer,
                        std::error_code& error)
    {
        if (device_ && device_->on_read)
            device_->on_read(relative_path, offset);
        error = is_available() ? std::error_code() : std::make_error_code(std::errc::no_such_device);
        if (error)
            return 0;
        const auto found = device_->files.find(std::string(relative_path));
        if (found == device_->files.end()) {
            error = std::make_error_code(std::errc::no_such_file_or_directory);
            return 0;
        }
        const auto& content = found->second;
        if (offset >= content.size())
            return 0;
        const auto start = static_cast<std::size_t>(offset);
        const auto count = std::min(buffer.size(), content.size() - start);
        std::transform(content.begin() + static_cast<std::ptrdiff_t>(start),
                       content.begin() + static_cast<std::ptrdiff_t>(start + count), buffer.begin(),
                       [](char c) { return static_cast<std::byte>(c); });
        return count;
    }

public:
    std::error_code remove_permanently(std::string_view relative_path) override
    {
        if (device_ && device_->on_remove)
            device_->on_remove(relative_path);
        if (!is_available())
            return std::make_error_code(std::errc::no_such_device);
        if (!device_->can_delete)
            return std::make_error_code(std::errc::operation_not_supported);
        if (device_->deletion_failure)
            return device_->deletion_failure;
        if (device_->files.erase(std::string(relative_path)) == 0)
            return std::make_error_code(std::errc::no_such_file_or_directory);
        device_->deleted.emplace_back(relative_path);
        return {};
    }

private:
    std::shared_ptr<FakeDevice> device_;
    std::string name_;
};

// Les appareils connus du catalogue, branchés ou non.
class FakeCatalog final : public transfertphoto::DeviceCatalog {
public:
    std::vector<std::shared_ptr<FakeDevice>> devices;

    std::vector<transfertphoto::DeviceInfo> connected() override
    {
        std::vector<transfertphoto::DeviceInfo> found;
        for (const auto& device : devices)
            if (device->plugged)
                found.push_back(device->info);
        std::ranges::sort(found, {}, &transfertphoto::DeviceInfo::name);
        return found;
    }

    std::unique_ptr<transfertphoto::Source> open(const transfertphoto::DeviceInfo& device) override
    {
        const auto known = std::ranges::find_if(devices, [&](const auto& d) { return d->info.id == device.id; });
        return std::make_unique<FakeDeviceSource>(known == devices.end() ? nullptr : *known, device.name);
    }
};

} // namespace test_support
