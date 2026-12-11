#pragma once

#include "4_record/EventRecorder.hpp"
#include "common/FfmpegPtr.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>

struct AvOutputFormatContextDeleter {
    void operator()(AVFormatContext* format_context) const noexcept;
};
using AvOutputFormatContextPtr = std::unique_ptr<AVFormatContext, AvOutputFormatContextDeleter>;

// Passo 4 do fluxo (destino do evento).
// Grava os pacotes originais em MP4 por remux: os bytes de cada pacote nao
// mudam; so os timestamps sao convertidos para a time_base da stream de saida.
class Mp4FileSink : public PacketSink {
public:
    Mp4FileSink(
        const std::filesystem::path& output_file_path,
        const AVCodecParameters& input_codec_parameters,
        AVRational input_time_base
    );
    ~Mp4FileSink() override;

    void writePacket(AvPacketPtr encoded_packet) override;
    void close() override;

    std::size_t getWrittenPacketCount() const;

private:
    std::filesystem::path output_file_path_;
    AVRational input_time_base_{};
    AvOutputFormatContextPtr output_format_context_;
    AVStream* output_stream_ = nullptr;
    std::size_t written_packet_count_ = 0;
    bool closed_ = false;
};
