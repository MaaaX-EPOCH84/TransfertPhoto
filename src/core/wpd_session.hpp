#pragma once

#include "core/object_source.hpp"

#include <memory>
#include <string>
#include <string_view>

struct IPortableDevice; // portabledeviceapi.h, que les autres fichiers n'ont pas à voir

namespace transfertphoto {

// Tient COM prêt pour tous les fils du programme, sans qu'ils aient à le
// demander, et le garde tant que je vis. Un fil qui veut son propre modèle (la
// corbeille, trash.cpp) peut encore le choisir. À détruire après les objets
// COM qu'il a servis.
class ComRuntime {
public:
    ComRuntime();
    ~ComRuntime();
    ComRuntime(const ComRuntime&) = delete;
    ComRuntime& operator=(const ComRuntime&) = delete;

private:
    void* cookie_ = nullptr;
};

// Une connexion WPD, l'interface de Windows pour les téléphones et les
// appareils photo. L'appareil doit être ouvert, et créé par PortableDeviceFTM :
// il sert à plusieurs fils. Nul s'il refuse de montrer son contenu.
[[nodiscard]] std::shared_ptr<DeviceSession> make_wpd_session(IPortableDevice& device);

[[nodiscard]] std::string to_utf8(std::wstring_view text);
[[nodiscard]] std::wstring to_wide(std::string_view text);

} // namespace transfertphoto
