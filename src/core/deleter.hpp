#pragma once

#include "core/source.hpp"
#include "core/trash.hpp"

#include <filesystem>
#include <functional>
#include <string_view>
#include <system_error>

namespace transfertphoto {

// Ce qui supprime un fichier : la corbeille, ou la suppression définitive.
// Le ménage et le transfert passent par lui, que les essais remplacent pour
// ne jamais toucher à la vraie corbeille.
class Deleter {
public:
    Deleter() = default;
    Deleter(const Deleter&) = delete;
    Deleter& operator=(const Deleter&) = delete;
    virtual ~Deleter() = default;

    [[nodiscard]] virtual TrashResult trash(const std::filesystem::path& file) = 0;
    [[nodiscard]] virtual std::error_code remove(const std::filesystem::path& file) = 0;
};

// La corbeille et la suppression définitive du système.
class SystemDeleter final : public Deleter {
public:
    [[nodiscard]] TrashResult trash(const std::filesystem::path& file) override { return move_to_trash(file); }
    [[nodiscard]] std::error_code remove(const std::filesystem::path& file) override
    {
        return delete_permanently(file);
    }
};

// Ce qu'est devenu un fichier qu'on devait supprimer.
enum class DeletionOutcome {
    trashed,
    deleted,       // définitivement, après la double confirmation
    no_trash,      // volume sans corbeille et suppression définitive non confirmée : gardé
    unsupported,   // la source ne permet pas de supprimer (certains appareils) : gardé
    failed,        // la corbeille ou la suppression a échoué : gardé
    unconfirmed,   // la source s'est absentée, et ce n'est peut-être plus le même fichier : gardé
};

// Supprime un fichier par la corbeille, ou définitivement si son volume n'en
// a pas et que la suppression définitive a été confirmée.
[[nodiscard]] DeletionOutcome delete_file(Deleter& deleter, const std::filesystem::path& file,
                                          bool permanent_deletion_confirmed, std::error_code& error);

// Supprime un fichier d'une source. Un dossier de cette machine passe par le
// deleter, comme ci-dessus. Un appareil, qui n'a ni chemin local ni corbeille,
// supprime lui-même, définitivement, et seulement si c'est confirmé.
//
// Si l'appareil part pendant la suppression puis revient (PatientSource), le
// fichier a pu partir avec lui ; s'il est toujours là, still_the_same dit s'il
// faut encore le supprimer : ce n'est pas forcément la même carte. Sans cette
// fonction, il est gardé.
[[nodiscard]] DeletionOutcome delete_from_source(Deleter& deleter, Source& source, std::string_view relative_path,
                                                 bool permanent_deletion_confirmed, std::error_code& error,
                                                 const std::function<bool()>& still_the_same = {});

} // namespace transfertphoto
