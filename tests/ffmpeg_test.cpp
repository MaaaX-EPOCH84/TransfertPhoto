// FFmpeg tel que construit par cmake/ffmpeg.cmake : il doit savoir ouvrir
// une vidéo lue en mémoire (pas de protocole « file », comme pour une
// Source), en décoder la première image H.264 ou HEVC, et la convertir en
// RGB par swscale.
//
// Les échantillons de tests/data sont faits par ffmpeg (libx264, libx265) :
// une seule image de 64 × 48, rouge à gauche, bleue à droite.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/mem.h>
#include <libswscale/swscale.h>
}

namespace {

std::vector<std::uint8_t> read_sample(const std::string& name)
{
    const auto path = std::filesystem::path(TEST_DATA_DIR) / name;
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Lecture d'un tampon en mémoire, avec retour en arrière : le démultiplexeur
// mov va chercher moov où il se trouve.
struct MemoryReader {
    const std::vector<std::uint8_t>* data = nullptr;
    std::int64_t position = 0;

    static int read(void* opaque, std::uint8_t* buffer, int size)
    {
        auto& self = *static_cast<MemoryReader*>(opaque);
        const auto total = static_cast<std::int64_t>(self.data->size());
        const auto count = std::min<std::int64_t>(size, total - self.position);
        if (count <= 0)
            return AVERROR_EOF;
        std::memcpy(buffer, self.data->data() + self.position, static_cast<std::size_t>(count));
        self.position += count;
        return static_cast<int>(count);
    }

    static std::int64_t seek(void* opaque, std::int64_t offset, int whence)
    {
        auto& self = *static_cast<MemoryReader*>(opaque);
        const auto total = static_cast<std::int64_t>(self.data->size());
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
        if (offset < 0 || offset > total)
            return AVERROR(EINVAL);
        self.position = offset;
        return offset;
    }
};

struct DecodedRgb {
    int width = 0;
    int height = 0;
    AVCodecID codec = AV_CODEC_ID_NONE;
    std::vector<std::uint8_t> rgb; // RGB24, rangées serrées
};

DecodedRgb decode_first_frame(const std::vector<std::uint8_t>& file)
{
    MemoryReader reader{&file, 0};
    constexpr int buffer_size = 4096;
    auto* buffer = static_cast<std::uint8_t*>(av_malloc(buffer_size));
    REQUIRE(buffer != nullptr);
    AVIOContext* io = avio_alloc_context(buffer, buffer_size, 0, &reader, &MemoryReader::read,
                                         nullptr, &MemoryReader::seek);
    REQUIRE(io != nullptr);
    // Le tampon peut avoir été remplacé par FFmpeg : on libère le sien.
    const std::unique_ptr<AVIOContext*, void (*)(AVIOContext**)> io_guard(&io, [](AVIOContext** p) {
        av_freep(&(*p)->buffer);
        avio_context_free(p);
    });

    AVFormatContext* format = avformat_alloc_context();
    REQUIRE(format != nullptr);
    format->pb = io;
    format->flags |= AVFMT_FLAG_CUSTOM_IO;
    // En cas d'échec, avformat_open_input libère le contexte lui-même.
    REQUIRE(avformat_open_input(&format, nullptr, nullptr, nullptr) == 0);
    const std::unique_ptr<AVFormatContext*, void (*)(AVFormatContext**)> format_guard(
        &format, [](AVFormatContext** p) { avformat_close_input(p); });
    REQUIRE(avformat_find_stream_info(format, nullptr) >= 0);

    const AVCodec* codec = nullptr;
    const int stream_index = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    REQUIRE(stream_index >= 0);
    REQUIRE(codec != nullptr);

    AVCodecContext* decoder = avcodec_alloc_context3(codec);
    REQUIRE(decoder != nullptr);
    const std::unique_ptr<AVCodecContext*, void (*)(AVCodecContext**)> decoder_guard(
        &decoder, [](AVCodecContext** p) { avcodec_free_context(p); });
    REQUIRE(avcodec_parameters_to_context(decoder, format->streams[stream_index]->codecpar) >= 0);
    REQUIRE(avcodec_open2(decoder, codec, nullptr) == 0);

    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    REQUIRE(packet != nullptr);
    REQUIRE(frame != nullptr);
    const std::unique_ptr<AVPacket*, void (*)(AVPacket**)> packet_guard(&packet, av_packet_free);
    const std::unique_ptr<AVFrame*, void (*)(AVFrame**)> frame_guard(&frame, av_frame_free);

    bool got_frame = false;
    bool flushing = false;
    while (!got_frame) {
        if (!flushing) {
            const int read = av_read_frame(format, packet);
            if (read == AVERROR_EOF) {
                flushing = true;
                REQUIRE(avcodec_send_packet(decoder, nullptr) == 0);
            } else {
                REQUIRE(read == 0);
                if (packet->stream_index == stream_index)
                    REQUIRE(avcodec_send_packet(decoder, packet) == 0);
                av_packet_unref(packet);
            }
        }
        const int received = avcodec_receive_frame(decoder, frame);
        if (received == 0)
            got_frame = true;
        else if (received == AVERROR_EOF)
            break;
        else
            REQUIRE(received == AVERROR(EAGAIN));
    }
    REQUIRE(got_frame);

    DecodedRgb result;
    result.width = frame->width;
    result.height = frame->height;
    result.codec = codec->id;
    result.rgb.resize(static_cast<std::size_t>(frame->width) * static_cast<std::size_t>(frame->height) * 3);

    SwsContext* scaler = sws_getContext(frame->width, frame->height,
                                        static_cast<AVPixelFormat>(frame->format), frame->width,
                                        frame->height, AV_PIX_FMT_RGB24, SWS_BILINEAR, nullptr,
                                        nullptr, nullptr);
    REQUIRE(scaler != nullptr);
    std::uint8_t* destination[4] = {result.rgb.data(), nullptr, nullptr, nullptr};
    const int destination_stride[4] = {frame->width * 3, 0, 0, 0};
    const int rows = sws_scale(scaler, frame->data, frame->linesize, 0, frame->height, destination,
                               destination_stride);
    sws_freeContext(scaler);
    REQUIRE(rows == frame->height);
    return result;
}

struct Rgb {
    int r, g, b;
};

Rgb pixel(const DecodedRgb& image, int x, int y)
{
    const auto* p = image.rgb.data() + (static_cast<std::size_t>(y) * image.width + x) * 3;
    return {p[0], p[1], p[2]};
}

void check_red_left_blue_right(const DecodedRgb& image)
{
    REQUIRE(image.width == 64);
    REQUIRE(image.height == 48);
    // Loin de la frontière, où la compression et le sous-échantillonnage
    // de la chrominance brouillent les couleurs.
    const auto left = pixel(image, 8, 24);
    CHECK(left.r > 200);
    CHECK(left.g < 60);
    CHECK(left.b < 60);
    const auto right = pixel(image, 56, 24);
    CHECK(right.r < 60);
    CHECK(right.g < 60);
    CHECK(right.b > 200);
}

} // namespace

TEST_CASE("FFmpeg decode la premiere image H.264 d'un MP4 en memoire", "[ffmpeg]")
{
    const auto image = decode_first_frame(read_sample("h264.mp4"));
    CHECK(image.codec == AV_CODEC_ID_H264);
    check_red_left_blue_right(image);
}

TEST_CASE("FFmpeg decode la premiere image HEVC d'un MP4 en memoire", "[ffmpeg]")
{
    const auto image = decode_first_frame(read_sample("hevc.mp4"));
    CHECK(image.codec == AV_CODEC_ID_HEVC);
    check_red_left_blue_right(image);
}

TEST_CASE("FFmpeg ne garde que les composants choisis", "[ffmpeg]")
{
    // Décodeurs voulus présents, encodeurs et protocoles absents : la
    // construction réduite est bien celle qui est liée.
    CHECK(avcodec_find_decoder(AV_CODEC_ID_H264) != nullptr);
    CHECK(avcodec_find_decoder(AV_CODEC_ID_HEVC) != nullptr);
    CHECK(avcodec_find_decoder(AV_CODEC_ID_MPEG4) != nullptr);
    CHECK(avcodec_find_decoder(AV_CODEC_ID_MJPEG) != nullptr);
    CHECK(avcodec_find_decoder(AV_CODEC_ID_VP9) == nullptr);
    CHECK(avcodec_find_encoder(AV_CODEC_ID_H264) == nullptr);
    CHECK(avcodec_find_encoder(AV_CODEC_ID_MJPEG) == nullptr);
    for (const char* name : {"mov", "avi", "matroska", "mpegts"})
        CHECK(av_find_input_format(name) != nullptr);
    CHECK(av_find_input_format("mp3") == nullptr);
    void* opaque = nullptr;
    CHECK(avio_enum_protocols(&opaque, 0) == nullptr);
    // LGPL : rien de GPL n'est entré dans la construction.
    CHECK(std::string(avcodec_license()).find("LGPL") != std::string::npos);
}
