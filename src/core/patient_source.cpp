#include "core/patient_source.hpp"

#include <condition_variable>
#include <mutex>
#include <unordered_set>
#include <utility>

namespace transfertphoto {
namespace {

std::error_code no_such_device()
{
    return std::make_error_code(std::errc::no_such_device);
}

} // namespace

PatientSource::PatientSource(Source& source, std::stop_token stop, std::function<void(bool)> on_waiting,
                             PatienceTiming timing)
    : source_(source), stop_(std::move(stop)), on_waiting_(std::move(on_waiting)), timing_(timing)
{
}

bool PatientSource::is_available() const
{
    return source_.is_available() || wait_for_return();
}

ScanResult PatientSource::scan(const std::function<void(const SourceEntry&)>& on_entry, std::stop_token stop)
{
    std::unordered_set<std::string> given;
    for (;;) {
        auto result = source_.scan(
            [&](const SourceEntry& entry) {
                if (given.insert(entry.relative_path).second)
                    on_entry(entry);
            },
            stop);
        // Des dossiers illisibles sont peut-être les premiers signes d'un
        // départ.
        if (result.outcome == ScanOutcome::completed && !result.errors.empty() && vanishes_soon())
            result.outcome = ScanOutcome::source_unavailable;
        if (result.outcome != ScanOutcome::source_unavailable || !wait_for_return())
            return result;
    }
}

std::size_t PatientSource::read_range(std::string_view relative_path, std::uint64_t offset,
                                      std::span<std::byte> buffer, std::error_code& error)
{
    for (;;) {
        const auto count = source_.read_range(relative_path, offset, buffer, error);
        if (!error) {
            calm_ = true;
            return count;
        }
        if (!is_loss(error))
            return 0;
        if (!wait_for_return()) {
            error = no_such_device();
            return 0;
        }
    }
}

std::error_code PatientSource::remove_permanently(std::string_view relative_path)
{
    const auto error = source_.remove_permanently(relative_path);
    if (!error) {
        calm_ = true;
        return {};
    }
    if (error == std::errc::operation_not_supported || !is_loss(error))
        return error;
    (void)wait_for_return();
    return no_such_device();
}

bool PatientSource::is_loss(const std::error_code& error)
{
    return error == std::errc::no_such_device || vanishes_soon();
}

bool PatientSource::vanishes_soon()
{
    if (!calm_)
        return !source_.is_available();
    calm_ = false;
    constexpr int looks = 5;
    for (int look = 0; look < looks; ++look) {
        if (!source_.is_available())
            return true;
        if (!sleep(timing_.settle / looks))
            break;
    }
    return !source_.is_available();
}

bool PatientSource::wait_for_return() const
{
    if (stop_.stop_requested())
        return false;
    if (on_waiting_)
        on_waiting_(true);
    // Toujours un délai avant le premier regard : une source qui se dit là
    // tout en refusant ses lectures ne doit pas faire tourner la boucle à vide.
    do {
        if (!sleep(timing_.poll))
            return false;
    } while (!source_.is_available());
    ++returns_;
    if (on_waiting_)
        on_waiting_(false);
    return true;
}

bool PatientSource::sleep(std::chrono::milliseconds duration) const
{
    // Personne ne réveille cette condition : seuls le délai et l'arrêt.
    std::mutex mutex;
    std::condition_variable_any wake;
    std::unique_lock lock(mutex);
    (void)wake.wait_for(lock, stop_, duration, [] { return false; });
    return !stop_.stop_requested();
}

} // namespace transfertphoto
