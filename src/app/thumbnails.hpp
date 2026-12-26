#pragma once

#include "core/inventory.hpp"
#include "core/media_format.hpp"
#include "core/source.hpp"

#include <wx/image.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace transfertphoto::app {

// Le grand côté d'une vignette, en pixels.
inline constexpr int thumbnail_side = 160;

// Tourne ou retourne une image selon son orientation EXIF (1 à 8).
[[nodiscard]] wxImage oriented(const wxImage& image, unsigned orientation);

// Les photos qui se décodent ici : JPEG, PNG, GIF et TIFF par wxWidgets,
// WebP par libwebp, HEIF par libheif.
[[nodiscard]] bool is_decodable_still(MediaFormat format) noexcept;

// Une photo d'un de ces formats lue et décodée en entier, la transparence
// posée sur du blanc, tournée selon son orientation EXIF et réduite pour
// tenir dans max_side. D'un GIF animé, la première image. Un HEIF est tourné
// par libheif selon ses propres propriétés, et orientation n'y joue pas. Une
// image vide si elle ne se lit pas.
[[nodiscard]] wxImage load_still(Source& source, const MediaItem& item, unsigned orientation, int max_side);

// Ce qui se montre en grand : les photos qui se décodent ici, les RAW par
// leur aperçu intégré, et les vidéos par une de leurs images.
[[nodiscard]] bool has_large_view(MediaFormat format) noexcept;

// Une photo pour la vue en grand, tournée et réduite pour tenir dans
// max_side : décodée en entier, pour un RAW son plus grand aperçu JPEG
// intégré, pour une vidéo l'image de sa vignette. Une image vide si rien ne
// se lit, ou si le RAW n'a pas d'aperçu.
[[nodiscard]] wxImage load_large_view(Source& source, const MediaItem& item, int max_side);

// La vignette d'une photo ou d'une vidéo, en JPEG, tournée et réduite :
// pour une photo, la vignette intégrée quand elle existe (pour un RAW, son
// plus petit aperçu d'au moins 120 pixels ; pour un HEIF, sa plus petite
// vignette d'au moins 120 pixels), sinon la photo décodée à taille
// réduite ; pour une vidéo, son .thm s'il en a un, sinon l'image-clé qui
// suit 3 s. Vide pour un RAW sans aperçu, qui n'est pas développé, ou si
// rien ne se lit.
// Gardées compressées, des milliers de vignettes tiennent en mémoire.
[[nodiscard]] std::vector<std::uint8_t> make_thumbnail(Source& source, const MediaItem& item);

// Une vignette, et l'empreinte visuelle d'une photo calculée sur la même
// image, à sa taille de vignette, sans la décoder une seconde fois.
struct Thumbnail {
    std::vector<std::uint8_t> jpeg;
    // Rien pour une vidéo, ni pour une photo dont rien ne s'est lu.
    std::optional<std::uint64_t> fingerprint;
};

// make_thumbnail(), et l'empreinte en plus.
[[nodiscard]] Thumbnail make_thumbnail_and_fingerprint(Source& source, const MediaItem& item);

// Prépare les vignettes dans un fil à part, de priorité basse, sans jamais
// ralentir la fenêtre ; en pause pendant un transfert, qui passe avant.
class ThumbnailLoader {
public:
    using Ready = std::function<void(std::size_t index, Thumbnail thumbnail)>;

    // ready est appelé depuis le fil de travail : à lui de repasser au fil de
    // la fenêtre (CallAfter). Avec on_waiting, une source débranchée est
    // attendue (PatientSource), sinon ses vignettes manquent.
    ThumbnailLoader(Source& source, const Inventory& inventory, Ready ready,
                    std::function<void(bool waiting)> on_waiting = {});
    ~ThumbnailLoader();
    ThumbnailLoader(const ThumbnailLoader&) = delete;
    ThumbnailLoader& operator=(const ThumbnailLoader&) = delete;

    void pause(bool paused);

    // Après pause(true) : attend que la vignette en cours soit finie, son
    // fichier refermé, quelques secondes au plus. À appeler du fil du
    // transfert : sous Windows, un fichier ouvert ne va pas à la corbeille, et
    // un appareil ne sert bien qu'un lecteur à la fois.
    void wait_idle(std::stop_token stop);

private:
    void run(std::stop_token stop);

    Source& source_;
    const Inventory& inventory_;
    Ready ready_;
    std::function<void(bool)> on_waiting_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    bool paused_ = false;
    bool busy_ = false;
    std::jthread worker_;
};

// Abaisse la priorité du fil appelant, pour que le travail de fond laisse la
// main à la fenêtre et au transfert.
void lower_current_thread_priority() noexcept;

} // namespace transfertphoto::app
