#include "1_receive/StreamReceiver.hpp"

extern "C" {
#include <libavutil/dict.h>
}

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

}  // namespace

StreamReceiver::StreamReceiver(const std::string& input_source, const std::atomic<bool>& keep_running) {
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
}

bool StreamReceiver::readPacket(AvPacketPtr& encoded_packet) {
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

const AVCodecParameters& StreamReceiver::getCodecParameters() const {
    return *this->video_stream_->codecpar;
}

AVRational StreamReceiver::getTimeBase() const {
    return this->video_stream_->time_base;
}

double StreamReceiver::getFramesPerSecond() const {
    const AVRational frame_rate = av_guess_frame_rate(this->input_format_context_.get(), this->video_stream_, nullptr);
    return frame_rate.num > 0 && frame_rate.den > 0 ? av_q2d(frame_rate) : 30.0;
}

int StreamReceiver::getWidth() const {
    return this->video_stream_->codecpar->width;
}

int StreamReceiver::getHeight() const {
    return this->video_stream_->codecpar->height;
}
