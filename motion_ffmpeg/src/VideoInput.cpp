#include "VideoInput.hpp"

extern "C" {
#include <libavutil/dict.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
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

#include <atomic>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

// Chamado pelo FFmpeg durante read/open bloqueantes: permite que Ctrl+C
// interrompa uma leitura RTSP parada.
int interruptWhenStopped(void* opaque) {
    const auto* keep_running = static_cast<const std::atomic<bool>*>(opaque);
    return keep_running->load() ? 0 : 1;
}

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

VideoInput::VideoInput(
    const std::string& input_source,
    DecodeDevice requested_device,
    const std::atomic<bool>& keep_running
) {
    AVFormatContext* raw_input_context = avformat_alloc_context();
    if (raw_input_context == nullptr) {
        throw std::bad_alloc{};
    }
    raw_input_context->interrupt_callback.callback = interruptWhenStopped;
    raw_input_context->interrupt_callback.opaque = const_cast<std::atomic<bool>*>(&keep_running);

    AVDictionary* input_options = nullptr;
    if (input_source.rfind("rtsp://", 0) == 0) {
        // TCP evita perda de pacotes RTP, que corromperia o pre-evento gravado.
        av_dict_set(&input_options, "rtsp_transport", "tcp", 0);
        // Timeout de I/O do socket em microssegundos (ffmpeg -h demuxer=rtsp):
        // se a camera parar de enviar, av_read_frame falha em vez de bloquear.
        av_dict_set(&input_options, "timeout", "5000000", 0);
    }
    const int open_status = avformat_open_input(&raw_input_context, input_source.c_str(), nullptr, &input_options);
    av_dict_free(&input_options);
    // Em caso de erro, avformat_open_input libera o contexto e zera o ponteiro.
    throwIfAvError(open_status, "Nao foi possivel abrir " + input_source);
    this->input_format_context_.reset(raw_input_context);

    throwIfAvError(
        avformat_find_stream_info(this->input_format_context_.get(), nullptr),
        "Nao foi possivel ler as informacoes da stream"
    );
    this->video_stream_index_ = av_find_best_stream(
        this->input_format_context_.get(), AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0
    );
    throwIfAvError(this->video_stream_index_, "Stream de video nao encontrada");
    this->video_stream_ = this->input_format_context_->streams[this->video_stream_index_];

    this->openDecoder(requested_device);
    this->decoded_frame_ = allocateAvFrame();
}

bool VideoInput::tryAttachCudaDevice() {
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

void VideoInput::openDecoder(DecodeDevice requested_device) {
    const AVCodec* decoder = avcodec_find_decoder(this->video_stream_->codecpar->codec_id);
    if (decoder == nullptr) {
        throw std::runtime_error("Decoder nao encontrado para o codec da stream.");
    }
    this->decoder_context_.reset(avcodec_alloc_context3(decoder));
    if (!this->decoder_context_) {
        throw std::bad_alloc{};
    }
    throwIfAvError(
        avcodec_parameters_to_context(this->decoder_context_.get(), this->video_stream_->codecpar),
        "Nao foi possivel configurar o decoder"
    );
    // Faz os timestamps dos frames ficarem na mesma base dos pacotes.
    this->decoder_context_->pkt_timebase = this->video_stream_->time_base;

    if (requested_device != DecodeDevice::kCpu) {
        this->using_cuda_ = this->tryAttachCudaDevice();
        if (!this->using_cuda_ && requested_device == DecodeDevice::kCuda) {
            throw std::runtime_error("Decodificacao CUDA solicitada, mas indisponivel.");
        }
    }

    throwIfAvError(avcodec_open2(this->decoder_context_.get(), decoder, nullptr), "Nao foi possivel abrir o decoder");
}

bool VideoInput::readPacket(AvPacketPtr& encoded_packet) {
    encoded_packet = allocateAvPacket();
    while (true) {
        const int read_status = av_read_frame(this->input_format_context_.get(), encoded_packet.get());
        if (read_status == AVERROR(EAGAIN)) {
            continue;
        }
        if (read_status < 0) {
            if (read_status != AVERROR_EOF && read_status != AVERROR_EXIT) {
                std::cerr << "[warn] Leitura encerrada: " << describeAvError(read_status) << "\n";
            }
            encoded_packet.reset();
            return false;
        }
        if (encoded_packet->stream_index == this->video_stream_index_ && encoded_packet->size > 0) {
            return true;
        }
        av_packet_unref(encoded_packet.get());
    }
}

void VideoInput::decodePacket(const AVPacket* encoded_packet, const std::function<void(const AVFrame&)>& on_frame) {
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

const AVCodecParameters& VideoInput::getCodecParameters() const {
    return *this->video_stream_->codecpar;
}

AVRational VideoInput::getTimeBase() const {
    return this->video_stream_->time_base;
}

double VideoInput::getFramesPerSecond() const {
    const AVRational frame_rate = av_guess_frame_rate(this->input_format_context_.get(), this->video_stream_, nullptr);
    return frame_rate.num > 0 && frame_rate.den > 0 ? av_q2d(frame_rate) : 30.0;
}

int VideoInput::getWidth() const {
    return this->video_stream_->codecpar->width;
}

int VideoInput::getHeight() const {
    return this->video_stream_->codecpar->height;
}

bool VideoInput::checkIfUsingCuda() const {
    return this->using_cuda_;
}
