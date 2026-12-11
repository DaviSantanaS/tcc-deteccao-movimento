#include "3_detect/FrameDecoder.hpp"

extern "C" {
#include <libavutil/hwcontext.h>
}

// hwcontext_cuda.h inclui <cuda.h> do CUDA Toolkit. Sem o toolkit (maquina
// sem GPU), usa o valor publico da flag documentado nesse header:
// "#define AV_CUDA_USE_PRIMARY_CONTEXT (1 << 0)". O decoder ainda pode tentar
// CUDA em tempo de execucao e cai para CPU se o driver nao existir.
#if __has_include(<cuda.h>)
extern "C" {
#include <libavutil/hwcontext_cuda.h>
}
#else
#define AV_CUDA_USE_PRIMARY_CONTEXT (1 << 0)
#endif

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

// O decoder oferece os formatos possiveis; com o device CUDA anexado,
// AV_PIX_FMT_CUDA aparece na lista e mantem o frame na GPU.
AVPixelFormat selectCudaPixelFormat(AVCodecContext*, const AVPixelFormat* offered_formats) {
    for (const AVPixelFormat* format = offered_formats; *format != AV_PIX_FMT_NONE; ++format) {
        if (*format == AV_PIX_FMT_CUDA) {
            return *format;
        }
    }
    std::cerr << "[warn] Decoder nao ofereceu AV_PIX_FMT_CUDA; usando formato de software.\n";
    return offered_formats[0];
}

}  // namespace

DecodeDevice parseDecodeDevice(const std::string& device_text) {
    if (device_text == "auto") {
        return DecodeDevice::kAuto;
    }
    if (device_text == "cpu") {
        return DecodeDevice::kCpu;
    }
    if (device_text == "cuda") {
        return DecodeDevice::kCuda;
    }
    throw std::invalid_argument("Dispositivo invalido (use auto, cpu ou cuda): " + device_text);
}

FrameDecoder::FrameDecoder(
    const AVCodecParameters& codec_parameters,
    AVRational packet_time_base,
    DecodeDevice requested_device
) {
    const AVCodec* decoder = avcodec_find_decoder(codec_parameters.codec_id);
    if (decoder == nullptr) {
        throw std::runtime_error("Decoder nao encontrado para o codec da stream.");
    }
    this->decoder_context_.reset(avcodec_alloc_context3(decoder));
    if (!this->decoder_context_) {
        throw std::bad_alloc{};
    }
    throwIfAvError(
        avcodec_parameters_to_context(this->decoder_context_.get(), &codec_parameters),
        "Nao foi possivel configurar o decoder"
    );
    // Faz os timestamps dos frames ficarem na mesma base dos pacotes.
    this->decoder_context_->pkt_timebase = packet_time_base;

    if (requested_device != DecodeDevice::kCpu) {
        this->using_cuda_ = this->tryAttachCudaDevice();
        if (!this->using_cuda_ && requested_device == DecodeDevice::kCuda) {
            throw std::runtime_error("Decodificacao CUDA solicitada, mas indisponivel.");
        }
    }

    throwIfAvError(avcodec_open2(this->decoder_context_.get(), decoder, nullptr), "Nao foi possivel abrir o decoder");
    this->decoded_frame_ = allocateAvFrame();
}

bool FrameDecoder::tryAttachCudaDevice() {
    AVBufferRef* raw_device_context = nullptr;
    // AV_CUDA_USE_PRIMARY_CONTEXT (libavutil/hwcontext_cuda.h): o FFmpeg usa o
    // contexto primario do device, o mesmo da runtime API usada pelo OpenCV.
    // Assim um GpuMat pode apontar para a memoria do frame sem copia.
    const int device_status = av_hwdevice_ctx_create(
        &raw_device_context, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, AV_CUDA_USE_PRIMARY_CONTEXT
    );
    if (device_status < 0) {
        std::cerr << "[info] CUDA indisponivel para o decoder: " << describeAvError(device_status) << "\n";
        return false;
    }
    this->cuda_device_context_.reset(raw_device_context);
    this->decoder_context_->hw_device_ctx = av_buffer_ref(this->cuda_device_context_.get());
    if (this->decoder_context_->hw_device_ctx == nullptr) {
        throw std::bad_alloc{};
    }
    this->decoder_context_->get_format = selectCudaPixelFormat;
    return true;
}

void FrameDecoder::decodePacket(const AVPacket* encoded_packet, const std::function<void(const AVFrame&)>& on_frame) {
    // avcodec_send_packet cria a propria referencia aos dados; o chamador
    // continua dono do pacote e pode guarda-lo no buffer depois.
    const int send_status = avcodec_send_packet(this->decoder_context_.get(), encoded_packet);
    if (send_status < 0 && send_status != AVERROR_EOF) {
        // Pacote corrompido (comum em RTSP): o decoder se recupera no proximo keyframe.
        std::cerr << "[warn] Pacote rejeitado pelo decoder: " << describeAvError(send_status) << "\n";
        return;
    }
    while (true) {
        const int receive_status = avcodec_receive_frame(this->decoder_context_.get(), this->decoded_frame_.get());
        if (receive_status == AVERROR(EAGAIN) || receive_status == AVERROR_EOF) {
            return;
        }
        throwIfAvError(receive_status, "Falha ao decodificar frame");
        on_frame(*this->decoded_frame_);
        av_frame_unref(this->decoded_frame_.get());
    }
}

bool FrameDecoder::checkIfUsingCuda() const {
    return this->using_cuda_;
}
