#pragma once

#include "FfmpegPtr.hpp"

#include <atomic>
#include <functional>
#include <string>

enum class DecodeDevice { kAuto, kCpu, kCuda };

DecodeDevice parseDecodeDevice(const std::string& device_text);

// Demux (libavformat) e decodificacao (libavcodec) na mesma thread do chamador.
//
// Com CUDA, o libavcodec usa o NVDEC e entrega frames AV_PIX_FMT_CUDA cujos
// planos (data[0] = Y, data[1] = UV) sao ponteiros de memoria da GPU.
// Sem CUDA, o decoder de software entrega frames YUV na memoria do host.
class VideoInput {
public:
    VideoInput(const std::string& input_source, DecodeDevice requested_device, const std::atomic<bool>& keep_running);

    // Le o proximo pacote do stream de video. Retorna false no fim ou em erro de leitura.
    bool readPacket(AvPacketPtr& encoded_packet);

    // Entrega o pacote ao decoder (nullptr drena o decoder no fim) e chama
    // on_frame para cada frame decodificado disponivel.
    void decodePacket(const AVPacket* encoded_packet, const std::function<void(const AVFrame&)>& on_frame);

    const AVCodecParameters& getCodecParameters() const;
    AVRational getTimeBase() const;
    double getFramesPerSecond() const;
    int getWidth() const;
    int getHeight() const;
    bool checkIfUsingCuda() const;

private:
    void openDecoder(DecodeDevice requested_device);
    bool tryAttachCudaDevice();

    AvInputFormatContextPtr input_format_context_;
    AvCodecContextPtr decoder_context_;
    AvBufferRefPtr cuda_device_context_;
    AvFramePtr decoded_frame_;
    AVStream* video_stream_ = nullptr;
    int video_stream_index_ = -1;
    bool using_cuda_ = false;
};
