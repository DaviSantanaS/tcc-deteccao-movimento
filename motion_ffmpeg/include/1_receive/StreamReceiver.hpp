#pragma once

#include "common/FfmpegPtr.hpp"

#include <atomic>
#include <string>

// Passo 1 do fluxo: receber a stream (RTSP ou arquivo) e entregar os pacotes
// codificados de video, um por chamada, na thread do chamador (libavformat).
class StreamReceiver {
public:
    StreamReceiver(const std::string& input_source, const std::atomic<bool>& keep_running);

    // Le o proximo pacote do stream de video. Retorna false no fim ou em erro de leitura.
    bool readPacket(AvPacketPtr& encoded_packet);

    const AVCodecParameters& getCodecParameters() const;
    AVRational getTimeBase() const;
    double getFramesPerSecond() const;
    int getWidth() const;
    int getHeight() const;

private:
    AvInputFormatContextPtr input_format_context_;
    AVStream* video_stream_ = nullptr;
    int video_stream_index_ = -1;
};
