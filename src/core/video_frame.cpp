#include "core/video_frame.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/mem.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <system_error>

namespace transfertphoto {
namespace {

// En unités de AV_TIME_BASE, la microseconde.
constexpr std::int64_t preview_offset = 3 * AV_TIME_BASE;
constexpr AVRational microseconds{1, AV_TIME_BASE};

constexpr int io_buffer_size = 64 * 1024;

// Une vidéo dont les images-clés sont rares (une seule au début, parfois)
// ne se lit pas jusqu'au bout pour en trouver une après 3 s : passé ce
// volume, la dernière image-clé vue fait l'affaire.
constexpr std::int64_t max_bytes_read = 64ll * 1024 * 1024;

// Des images-clés qui ne se décodent pas, j'en essaie quelques-unes avant
// de renoncer.
constexpr int max_decode_attempts = 4;

// La lecture passe par la source, par plages, avec retour en arrière : le
// démultiplexeur MP4 va chercher l'index où il se trouve, souvent à la fin.
struct Reader {
    std::unique_ptr<SourceFile> file;
    std::uint64_t size;
    std::stop_token stop;
    std::int64_t position = 0;
    std::int64_t bytes_read = 0;

    static int read(void* opaque, std::uint8_t* buffer, int count)
    {
        auto& self = *static_cast<Reader*>(opaque);
        if (self.stop.stop_requested())
            return AVERROR_EXIT;
        std::error_code error;
        const auto got =
            self.file->read(static_cast<std::uint64_t>(self.position),
                            std::as_writable_bytes(std::span(buffer, static_cast<std::size_t>(count))), error);
        if (error)
            return AVERROR(EIO);
        if (got == 0)
            return AVERROR_EOF;
        self.position += static_cast<std::int64_t>(got);
        self.bytes_read += static_cast<std::int64_t>(got);
        return static_cast<int>(got);
    }

    static std::int64_t seek(void* opaque, std::int64_t offset, int whence)
    {
        auto& self = *static_cast<Reader*>(opaque);
        const auto total = static_cast<std::int64_t>(self.size);
        switch (whence & ~AVSEEK_FORCE) {
        case AVSEEK_SIZE:
            return total;
        case SEEK_SET:
            break;
        case SEEK_CUR:
            offset += self.position;
            break;
        case SEEK_END:
            offset += total;
            break;
        default:
            return AVERROR(EINVAL);
        }
        if (offset < 0)
            return AVERROR(EINVAL);
        self.position = offset;
        return offset;
    }

    static int interrupted(void* opaque) { return static_cast<Reader*>(opaque)->stop.stop_requested() ? 1 : 0; }
};

struct IoDelete {
    void operator()(AVIOContext* io) const noexcept
    {
        // FFmpeg a pu remplacer le tampon donné : c'est le sien qu'on libère.
        av_freep(&io->buffer);
        avio_context_free(&io);
    }
};
struct FormatDelete {
    void operator()(AVFormatContext* format) const noexcept { avformat_close_input(&format); }
};
struct DecoderDelete {
    void operator()(AVCodecContext* decoder) const noexcept { avcodec_free_context(&decoder); }
};
struct PacketDelete {
    void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); }
};
struct FrameDelete {
    void operator()(AVFrame* frame) const noexcept { av_frame_free(&frame); }
};
struct ScalerDelete {
    void operator()(SwsContext* scaler) const noexcept { sws_freeContext(scaler); }
};

using IoPtr = std::unique_ptr<AVIOContext, IoDelete>;
using FormatPtr = std::unique_ptr<AVFormatContext, FormatDelete>;
using DecoderPtr = std::unique_ptr<AVCodecContext, DecoderDelete>;
using PacketPtr = std::unique_ptr<AVPacket, PacketDelete>;
using FramePtr = std::unique_ptr<AVFrame, FrameDelete>;
using ScalerPtr = std::unique_ptr<SwsContext, ScalerDelete>;

// FFmpeg écrit ses messages sur la sortie d'erreur ; une vidéo abîmée n'a
// rien à y dire, elle garde l'aperçu neutre.
void silence_ffmpeg()
{
    static std::once_flag once;
    std::call_once(once, [] { av_log_set_level(AV_LOG_QUIET); });
}

// L'orientation EXIF qui redresse l'image, lue dans la matrice d'affichage
// du conteneur (tkhd en MP4 et MOV). Même lecture que l'outil ffmpeg quand
// il redresse : l'angle ramené au quart de tour, et le signe des termes de
// la matrice pour les retournements. Un angle qui n'est pas un multiple
// de 90° laisse l'image telle quelle.
unsigned display_orientation(const AVStream& stream)
{
    const auto* side_data = av_packet_side_data_get(stream.codecpar->coded_side_data,
                                                    stream.codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    std::int32_t matrix[9];
    if (side_data == nullptr || side_data->size < sizeof matrix)
        return 1;
    std::memcpy(matrix, side_data->data, sizeof matrix);
    const double angle = av_display_rotation_get(matrix);
    if (std::isnan(angle))
        return 1;
    // L'angle de la matrice va dans le sens inverse des aiguilles d'une
    // montre ; theta, dans leur sens, entre 0 et 360.
    double theta = -std::round(angle);
    theta -= 360 * std::floor(theta / 360 + 0.9 / 360);
    const auto near = [theta](double value) { return std::abs(theta - value) < 1.0; };
    if (near(90))
        return matrix[3] > 0 ? 5 : 6;
    if (near(180)) {
        const bool mirrored = matrix[0] < 0;
        const bool flipped = matrix[4] < 0;
        return mirrored && flipped ? 3 : mirrored ? 2 : flipped ? 4 : 1;
    }
    if (near(270))
        return matrix[3] < 0 ? 7 : 8;
    if (near(0) || near(360))
        return matrix[4] < 0 ? 4 : 1;
    return 1;
}

// Décode une image-clé seule : le paquet, puis la fin du flux, pour que le
// décodeur la rende sans attendre les suivantes.
bool decode_alone(AVCodecContext& decoder, const AVPacket& packet, AVFrame& frame)
{
    avcodec_flush_buffers(&decoder);
    if (avcodec_send_packet(&decoder, &packet) < 0 || avcodec_send_packet(&decoder, nullptr) < 0)
        return false;
    return avcodec_receive_frame(&decoder, &frame) == 0;
}

// Où viser pour tomber sur l'image-clé qui suit celle décodée à here, d'après
// l'index du conteneur ; rien s'il n'en a pas, ou pas jusque-là. L'index porte
// des dates de décodage et le retour se règle parfois sur celles d'affichage,
// un peu plus tardives : je vise au milieu de ce qui sépare les deux suivantes.
std::optional<std::int64_t> next_key(AVStream& stream, std::int64_t here)
{
    const auto* next = avformat_index_get_entry_from_timestamp(&stream, here + 1, 0);
    if (next == nullptr || next->timestamp <= here)
        return std::nullopt;
    const auto first = next->timestamp;
    const auto* after = avformat_index_get_entry_from_timestamp(&stream, first + 1, 0);
    if (after != nullptr && after->timestamp > first)
        return first + (after->timestamp - first) / 2;
    return first + av_rescale_q(AV_TIME_BASE, microseconds, stream.time_base);
}

// L'image en RGB, à ses proportions d'affichage et réduite pour tenir dans
// max_side.
RgbImage to_rgb(const AVFrame& frame, AVRational pixel_aspect, unsigned max_side)
{
    if (frame.width <= 0 || frame.height <= 0)
        return {};
    double width = frame.width;
    const double height = frame.height;
    // Un rapport aberrant est ignoré plutôt que d'étirer l'image à l'extrême.
    if (pixel_aspect.num > 0 && pixel_aspect.den > 0) {
        const double ratio = av_q2d(pixel_aspect);
        if (ratio >= 0.1 && ratio <= 10)
            width *= ratio;
    }
    const double longest = std::max(width, height);
    const double scale = max_side > 0 && longest > max_side ? max_side / longest : 1.0;
    const auto out_width = static_cast<unsigned>(std::max(1.0, std::round(width * scale)));
    const auto out_height = static_cast<unsigned>(std::max(1.0, std::round(height * scale)));

    const ScalerPtr scaler(sws_getContext(frame.width, frame.height, static_cast<AVPixelFormat>(frame.format),
                                          static_cast<int>(out_width), static_cast<int>(out_height), AV_PIX_FMT_RGB24,
                                          SWS_AREA, nullptr, nullptr, nullptr));
    if (!scaler)
        return {};
    RgbImage image{out_width, out_height, {}};
    image.pixels.resize(std::size_t{out_width} * out_height * 3);
    std::uint8_t* destination[4] = {image.pixels.data(), nullptr, nullptr, nullptr};
    const int destination_stride[4] = {static_cast<int>(out_width * 3), 0, 0, 0};
    const int rows =
        sws_scale(scaler.get(), frame.data, frame.linesize, 0, frame.height, destination, destination_stride);
    if (rows != static_cast<int>(out_height))
        return {};
    return image;
}

RgbImage read_frame(Source& source, std::string_view relative_path, std::uint64_t size, unsigned max_side,
                    std::stop_token stop)
{
    silence_ffmpeg();
    Reader reader{source.open_file(relative_path), size, stop};

    auto* buffer = static_cast<std::uint8_t*>(av_malloc(io_buffer_size));
    if (buffer == nullptr)
        return {};
    const IoPtr io(
        avio_alloc_context(buffer, io_buffer_size, 0, &reader, &Reader::read, nullptr, &Reader::seek));
    if (!io) {
        av_free(buffer);
        return {};
    }

    AVFormatContext* opened = avformat_alloc_context();
    if (opened == nullptr)
        return {};
    opened->pb = io.get();
    opened->flags |= AVFMT_FLAG_CUSTOM_IO;
    opened->interrupt_callback = {&Reader::interrupted, &reader};
    // En cas d'échec, avformat_open_input() libère le contexte lui-même.
    if (avformat_open_input(&opened, nullptr, nullptr, nullptr) < 0)
        return {};
    const FormatPtr format(opened);
    if (avformat_find_stream_info(format.get(), nullptr) < 0)
        return {};

    const AVCodec* codec = nullptr;
    const int index = av_find_best_stream(format.get(), AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (index < 0 || codec == nullptr)
        return {};
    const AVStream& stream = *format->streams[index];

    const DecoderPtr decoder(avcodec_alloc_context3(codec));
    if (!decoder || avcodec_parameters_to_context(decoder.get(), stream.codecpar) < 0)
        return {};
    // Une image à décoder : aucun fil de plus. Et une image-clé qui n'est
    // pas une IDR (en MTS, souvent) se montre quand même.
    decoder->thread_count = 1;
    decoder->flags2 |= AV_CODEC_FLAG2_SHOW_ALL;
    if (avcodec_open2(decoder.get(), codec, nullptr) < 0)
        return {};

    // 3 s après le début, ou la moitié d'une vidéo plus courte.
    std::int64_t offset = preview_offset;
    if (format->duration != AV_NOPTS_VALUE && format->duration > 0 && format->duration < preview_offset)
        offset = format->duration / 2;
    const std::int64_t start = stream.start_time != AV_NOPTS_VALUE ? stream.start_time : 0;
    const std::int64_t target = start + av_rescale_q(offset, microseconds, stream.time_base);

    // On revient avant le point voulu, puis on avance jusqu'à la première
    // image-clé dont l'affichage le suit. Le retour se règle sur la date de
    // décodage, que les images B font passer avant la date d'affichage : un
    // MTS, sans index, retombe ainsi après l'image-clé cherchée si on vise
    // juste. Une seconde de marge couvre cet écart. Sans index, ou si le
    // retour échoue, on part d'où l'on est, c'est-à-dire du début.
    const std::int64_t margin = av_rescale_q(AV_TIME_BASE, microseconds, stream.time_base);
    av_seek_frame(format.get(), index, std::max(start, target - margin), AVSEEK_FLAG_BACKWARD);

    // Seules les images-clés de cette piste servent : un conteneur qui sait où
    // sont ses images saute les autres sans les lire.
    for (unsigned i = 0; i < format->nb_streams; ++i)
        format->streams[i]->discard = static_cast<int>(i) == index ? AVDISCARD_NONKEY : AVDISCARD_ALL;

    const PacketPtr packet(av_packet_alloc());
    const PacketPtr before(av_packet_alloc()); // la dernière image-clé avant le point voulu
    const FramePtr frame(av_frame_alloc());
    if (!packet || !before || !frame)
        return {};
    bool have_before = false;
    // Celui d'un MTS n'en est pas un : FFmpeg y note des positions au fil de ses
    // recherches, sans savoir si une image-clé s'y trouve.
    bool follow_index = (format->iformat->flags & AVFMT_TS_DISCONT) == 0;
    std::int64_t last_before = std::numeric_limits<std::int64_t>::min();
    const std::int64_t bytes_before = reader.bytes_read;
    int attempts = 0;
    bool decoded = false;
    while (!decoded && attempts < max_decode_attempts && reader.bytes_read - bytes_before < max_bytes_read &&
           av_read_frame(format.get(), packet.get()) >= 0) {
        if (packet->stream_index == index) {
            if ((packet->flags & AV_PKT_FLAG_KEY) != 0) {
                const auto when = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts;
                if (when != AV_NOPTS_VALUE && when < target) {
                    // Retomber sur une image déjà vue : l'index ne mène pas où
                    // je crois, je ne le suis plus.
                    if (when <= last_before)
                        follow_index = false;
                    last_before = when;
                    av_packet_unref(before.get());
                    av_packet_move_ref(before.get(), packet.get());
                    have_before = true;
                    // La suivante, droit au but si le conteneur a un index ;
                    // sinon, la lecture continue jusqu'à elle.
                    const auto here = before->dts != AV_NOPTS_VALUE ? before->dts : when;
                    if (const auto next = follow_index ? next_key(*format->streams[index], here) : std::nullopt)
                        av_seek_frame(format.get(), index, *next, AVSEEK_FLAG_BACKWARD);
                } else {
                    decoded = decode_alone(*decoder, *packet, *frame);
                    ++attempts;
                }
            }
        }
        av_packet_unref(packet.get());
    }
    if (!decoded && have_before)
        decoded = decode_alone(*decoder, *before, *frame);
    if (!decoded || stop.stop_requested())
        return {};

    const auto image = to_rgb(*frame, av_guess_sample_aspect_ratio(format.get(), format->streams[index], frame.get()),
                              max_side);
    return apply_orientation(image, display_orientation(stream));
}

} // namespace

RgbImage read_video_frame(Source& source, std::string_view relative_path, std::uint64_t size, unsigned max_side,
                          std::stop_token stop) noexcept
{
    try {
        return read_frame(source, relative_path, size, max_side, std::move(stop));
    } catch (...) {
        // Une allocation refusée : l'aperçu neutre reste.
        return {};
    }
}

} // namespace transfertphoto
