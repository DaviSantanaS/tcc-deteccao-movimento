#pragma once

#include "common/FfmpegPtr.hpp"

#include <functional>
#include <string>

enum class DecodeDevice { kAuto, kCpu, kCuda };

DecodeDevice parseDecodeDevice(const std::string& device_text);

// Passo 3 do fluxo (entrada da deteccao): transforma pacotes em frames.
// O frame decodificado so serve ao MOG2; o MP4 usa os pacotes originais.
//
// Com CUDA, o libavcodec usa o NVDEC e entrega frames AV_PIX_FMT_CUDA cujos
// planos (data[0] = Y, data[1] = UV) sao ponteiros de memoria da GPU.
// Sem CUDA, o decoder de software entrega frames YUV na memoria do host.
class FrameDecoder {
public:
    FrameDecoder(const AVCodecParameters& codec_parameters, AVRational packet_time_base, DecodeDevice requested_device);

    // Entrega o pacote ao decoder (nullptr drena o decoder no fim) e chama
    // on_frame para cada frame decodificado disponivel.
    void decodePacket(const AVPacket* encoded_packet, const std::function<void(const AVFrame&)>& on_frame);

    bool checkIfUsingCuda() const;

private:
    bool tryAttachCudaDevice();

    AvCodecContextPtr decoder_context_;
    AvBufferRefPtr cuda_device_context_;
    AvFramePtr decoded_frame_;
    bool using_cuda_ = false;
};
