#include "core/series.hpp"

#include "core/visual_fingerprint.hpp"

#include <algorithm>
#include <map>
#include <string>

namespace transfertphoto {
namespace {

constexpr char to_lower_ascii(char c) noexcept
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// Le dossier tel quel et le nom sans son extension, en minuscules : deux
// fichiers de même clé ne diffèrent que par l'extension.
std::string pair_key(std::string_view relative_path)
{
    const auto slash = relative_path.rfind('/');
    const auto folder = slash == std::string_view::npos ? std::string_view{} : relative_path.substr(0, slash + 1);
    auto name = slash == std::string_view::npos ? relative_path : relative_path.substr(slash + 1);
    if (const auto dot = name.rfind('.'); dot != std::string_view::npos)
        name = name.substr(0, dot);

    std::string key(folder);
    for (const char c : name)
        key += to_lower_ascii(c);
    return key;
}

struct Pair {
    std::optional<std::size_t> photo;
    std::optional<std::size_t> raw;
};

} // namespace

std::vector<PhotoSeries> find_series(std::span<const SeriesCandidate> candidates, unsigned threshold)
{
    std::vector<std::size_t> photos;
    for (std::size_t i = 0; i < candidates.size(); ++i)
        if (kind_of(candidates[i].format) == MediaKind::photo)
            photos.push_back(i);

    const auto path_less = [&](std::size_t a, std::size_t b) {
        return candidates[a].relative_path < candidates[b].relative_path;
    };
    // Ordre des chemins d'abord : il désigne le premier candidat de chaque
    // sorte dans une paire, quel que soit l'ordre de la liste donnée.
    std::ranges::sort(photos, path_less);

    std::map<std::string, Pair> pairs;
    for (const auto i : photos) {
        auto& pair = pairs[pair_key(candidates[i].relative_path)];
        auto& slot = is_raw(candidates[i].format) ? pair.raw : pair.photo;
        if (!slot)
            slot = i;
    }

    std::vector<SeriesShot> shots;
    for (const auto i : photos) {
        const auto& pair = pairs[pair_key(candidates[i].relative_path)];
        const bool paired = pair.photo && pair.raw;
        if (paired && i == *pair.raw)
            continue; // compté avec sa photo
        if (paired && i == *pair.photo)
            shots.push_back({i, pair.raw});
        else
            shots.push_back({i, std::nullopt});
    }

    std::ranges::stable_sort(shots, [&](const SeriesShot& a, const SeriesShot& b) {
        return candidates[a.photo].date < candidates[b.photo].date;
    });

    const auto fingerprint = [&](const SeriesShot& shot) {
        const auto& own = candidates[shot.photo].fingerprint;
        return own || !shot.raw ? own : candidates[*shot.raw].fingerprint;
    };

    std::vector<PhotoSeries> found;
    PhotoSeries current;
    const auto close_current = [&] {
        if (current.shots.size() >= 2)
            found.push_back(std::move(current));
        current = {};
    };
    for (std::size_t k = 1; k < shots.size(); ++k) {
        const auto before = fingerprint(shots[k - 1]);
        const auto now = fingerprint(shots[k]);
        if (before && now && fingerprint_distance(*before, *now) <= threshold) {
            if (current.shots.empty())
                current.shots.push_back(shots[k - 1]);
            current.shots.push_back(shots[k]);
        } else {
            close_current();
        }
    }
    close_current();
    return found;
}

} // namespace transfertphoto
