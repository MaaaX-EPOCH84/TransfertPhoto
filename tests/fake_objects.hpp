#pragma once

// Un appareil à objets simulé, comme WPD en montre : des identifiants, qui
// changent à chaque branchement, et des mémoires qui contiennent des dossiers.

#include "core/object_source.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace test_support {

// Ce qu'un iPhone réglé sur « Automatique » donne à la place d'une photo.
struct FakeConversion {
    std::string name;
    std::string content;
    std::optional<std::uint64_t> announced; // la taille annoncée, si elle est fausse
};

struct FakeObject {
    std::string path; // celui du vrai appareil, qui peut être en double
    std::string name;
    bool folder = false;
    bool hidden = false;
    bool sized = true;
    std::string content;
    std::size_t parent = 0; // rang dans la liste ; 0 pour une mémoire
    std::error_code failure; // à la lecture, ou au parcours pour un dossier
    std::optional<FakeConversion> conversion;
};

class FakeObjectDevice {
public:
    // Le rang 0 est l'appareil lui-même.
    std::vector<std::optional<FakeObject>> objects{FakeObject{{}, "appareil", true, false, true, {}, 0, {}, {}}};
    std::chrono::system_clock::time_point modified{std::chrono::seconds(1'720'000'000)};
    bool plugged = true;
    bool locked = false; // les mémoires se montrent, vides
    bool preparing = false; // il dresse encore la liste de ses photos
    bool can_delete = true;
    bool apple = false;     // peut convertir, quel que soit son réglage
    bool automatic = false; // et le fait
    int plugs = 1;    // combien de fois il a été branché
    int sessions = 0; // connexions ouvertes
    int questions = 0;
    std::vector<std::string> deleted;
    std::function<void(const std::string& path)> on_read;
    std::function<void(const std::string& path)> on_child; // avant de le donner

    // Ajoute un objet sous un autre, et rend son rang.
    std::size_t add(std::size_t parent, FakeObject object)
    {
        object.parent = parent;
        object.path = parent == 0 ? object.name : objects[parent]->path + '/' + object.name;
        objects.push_back(std::move(object));
        return objects.size() - 1;
    }
    std::size_t folder(std::size_t parent, std::string name)
    {
        FakeObject object;
        object.name = std::move(name);
        object.folder = true;
        return add(parent, std::move(object));
    }
    std::size_t file(std::size_t parent, std::string name, std::string content)
    {
        FakeObject object;
        object.name = std::move(name);
        object.content = std::move(content);
        return add(parent, std::move(object));
    }

    // Ce qu'il donne à lire, converti ou non.
    [[nodiscard]] const std::string& sent(const FakeObject& object) const
    {
        return automatic && object.conversion ? object.conversion->content : object.content;
    }

    void unplug() { plugged = false; }
    void plug()
    {
        plugged = true;
        ++plugs;
    }

    // L'identifiant d'un objet dépend du branchement : après un autre, le même
    // désigne l'objet suivant.
    [[nodiscard]] std::string id(std::size_t rank) const { return "o" + std::to_string(rank + shift()); }
    [[nodiscard]] std::optional<std::size_t> rank(std::string_view id) const
    {
        const auto number = static_cast<std::size_t>(std::stoul(std::string(id.substr(1))));
        if (number < shift() || number - shift() >= objects.size() || !objects[number - shift()])
            return std::nullopt;
        return number - shift();
    }

private:
    [[nodiscard]] std::size_t shift() const { return static_cast<std::size_t>(plugs); }
};

class FakeObjectSession final : public transfertphoto::DeviceSession,
                                public std::enable_shared_from_this<FakeObjectSession> {
public:
    explicit FakeObjectSession(std::shared_ptr<FakeObjectDevice> device)
        : device_(std::move(device)), plug_(device_->plugs)
    {
    }

    void children(std::string_view id, const std::function<bool(transfertphoto::DeviceObject)>& on_object,
                  std::error_code& error) override
    {
        const auto parent = id.empty() ? std::optional<std::size_t>(0) : reach(id, error);
        if (id.empty())
            error = state();
        if (error || !parent)
            return;
        if (const auto failure = device_->objects[*parent]->failure) {
            error = failure;
            return;
        }
        if (device_->locked && *parent != 0)
            return;
        // La liste peut s'allonger ou l'appareil partir pendant le parcours.
        for (std::size_t i = 1; i < device_->objects.size(); ++i) {
            if (!device_->objects[i] || device_->objects[i]->parent != *parent)
                continue;
            if (device_->on_child)
                device_->on_child(device_->objects[i]->path);
            if (error = state(); error)
                return;
            if (!on_object(told(i)))
                return;
        }
    }

    std::optional<transfertphoto::DeviceObject> describe(std::string_view id, std::error_code& error) override
    {
        const auto rank = reach(id, error);
        return rank ? std::optional(told(*rank)) : std::nullopt;
    }

    std::unique_ptr<transfertphoto::SourceFile> open(std::string_view id) override
    {
        return std::make_unique<File>(shared_from_this(), id);
    }

    std::error_code remove(std::string_view id) override
    {
        std::error_code error;
        const auto rank = reach(id, error);
        if (!rank)
            return error;
        if (!device_->can_delete)
            return std::make_error_code(std::errc::operation_not_supported);
        device_->deleted.push_back(device_->objects[*rank]->path);
        device_->objects[*rank].reset();
        return {};
    }

private:
    class File final : public transfertphoto::SourceFile {
    public:
        File(std::shared_ptr<FakeObjectSession> session, std::string_view id) : session_(std::move(session)), id_(id) {}
        std::size_t read(std::uint64_t offset, std::span<std::byte> buffer, std::error_code& error) override
        {
            auto& device = *session_->device_;
            if (const auto before = session_->reach(id_, error); before && device.on_read)
                device.on_read(device.objects[*before]->path);
            const auto rank = session_->reach(id_, error);
            if (!rank)
                return 0;
            const auto& object = *device.objects[*rank];
            if (error = object.failure; error)
                return 0;
            const auto& content = device.sent(object);
            if (offset >= content.size())
                return 0;
            const auto start = static_cast<std::size_t>(offset);
            const auto count = std::min(buffer.size(), content.size() - start);
            for (std::size_t i = 0; i < count; ++i)
                buffer[i] = static_cast<std::byte>(content[start + i]);
            return count;
        }

    private:
        std::shared_ptr<FakeObjectSession> session_;
        std::string id_;
    };

    // Débranchée, une connexion rend n'importe quelle erreur : ici, une panne
    // ordinaire, que la source doit savoir reconnaître.
    [[nodiscard]] std::error_code state() const
    {
        ++device_->questions;
        return device_->plugged && device_->plugs == plug_ ? std::error_code()
                                                           : std::make_error_code(std::errc::io_error);
    }
    std::optional<std::size_t> reach(std::string_view id, std::error_code& error) const
    {
        if (error = state(); error)
            return std::nullopt;
        const auto rank = device_->rank(id);
        if (!rank)
            error = std::make_error_code(std::errc::no_such_file_or_directory);
        return rank;
    }
    [[nodiscard]] transfertphoto::DeviceObject told(std::size_t rank) const
    {
        const auto& object = *device_->objects[rank];
        transfertphoto::DeviceObject result;
        result.id = device_->id(rank);
        result.name = object.name;
        result.folder = object.folder;
        result.hidden = object.hidden;
        if (object.sized && !object.folder)
            result.size = device_->sent(object).size();
        if (device_->automatic && object.conversion) {
            result.name = object.conversion->name;
            result.size = object.conversion->announced.value_or(object.conversion->content.size());
        }
        result.modified = device_->modified;
        return result;
    }

    std::shared_ptr<FakeObjectDevice> device_;
    int plug_;
};

class FakeObjectConnector final : public transfertphoto::DeviceConnector {
public:
    explicit FakeObjectConnector(std::shared_ptr<FakeObjectDevice> device) : device_(std::move(device)) {}
    bool is_present() const override { return device_->plugged; }
    bool is_preparing() const override { return device_->preparing; }
    bool may_convert_photos() const override { return device_->apple; }
    std::shared_ptr<transfertphoto::DeviceSession> connect() override
    {
        if (!device_->plugged || device_->preparing)
            return nullptr;
        ++device_->sessions;
        return std::make_shared<FakeObjectSession>(device_);
    }

private:
    std::shared_ptr<FakeObjectDevice> device_;
};

} // namespace test_support
