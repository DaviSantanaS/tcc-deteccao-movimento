#include "4_record/Mp4FileSink.hpp"

#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <string>

void AvOutputFormatContextDeleter::operator()(AVFormatContext* format_context) const noexcept {
    if (format_context == nullptr) {
        return;
    }
    if (!(format_context->oformat->flags & AVFMT_NOFILE)) {
        avio_closep(&format_context->pb);
    }
    avformat_free_context(format_context);
}

Mp4FileSink::Mp4FileSink(
    const std::filesystem::path& output_file_path,
    const AVCodecParameters& input_codec_parameters,
    AVRational input_time_base
) :
    output_file_path_(output_file_path),
    input_time_base_(input_time_base) {
    AVFormatContext* raw_output_context = nullptr;
    throwIfAvError(
        avformat_alloc_output_context2(&raw_output_context, nullptr, "mp4", output_file_path.c_str()),
        "Nao foi possivel criar o contexto MP4"
    );
    this->output_format_context_.reset(raw_output_context);

    this->output_stream_ = avformat_new_stream(this->output_format_context_.get(), nullptr);
    if (this->output_stream_ == nullptr) {
        throw std::runtime_error("Nao foi possivel criar a stream MP4.");
    }
    throwIfAvError(
        avcodec_parameters_copy(this->output_stream_->codecpar, &input_codec_parameters),
        "Nao foi possivel copiar os parametros do codec"
    );
    // A tag de codec da entrada (RTSP/MPEG-TS) pode nao valer em MP4;
    // 0 deixa o muxer escolher a tag correta para H.264.
    this->output_stream_->codecpar->codec_tag = 0;
    this->output_stream_->time_base = input_time_base;
    // Desloca os timestamps para o arquivo comecar em zero.
    this->output_format_context_->avoid_negative_ts = AVFMT_AVOID_NEG_TS_MAKE_ZERO;

    throwIfAvError(
        avio_open(&this->output_format_context_->pb, output_file_path.c_str(), AVIO_FLAG_WRITE),
        "Nao foi possivel abrir " + output_file_path.string()
    );
    // avformat_write_header pode trocar output_stream_->time_base.
    throwIfAvError(
        avformat_write_header(this->output_format_context_.get(), nullptr),
        "Nao foi possivel escrever o cabecalho MP4"
    );
}

Mp4FileSink::~Mp4FileSink() {
    if (!this->closed_ && this->output_format_context_) {
        std::cerr << "[warn] MP4 descartado sem trailer: " << this->output_file_path_ << "\n";
    }
}

void Mp4FileSink::writePacket(AvPacketPtr encoded_packet) {
    if (!encoded_packet || this->closed_) {
        throw std::logic_error("Pacote nulo ou MP4 ja fechado.");
    }
    if (encoded_packet->pts == AV_NOPTS_VALUE && encoded_packet->dts == AV_NOPTS_VALUE) {
        // Sem nenhum timestamp o muxer MP4 nao consegue posicionar o pacote.
        return;
    }
    av_packet_rescale_ts(encoded_packet.get(), this->input_time_base_, this->output_stream_->time_base);
    encoded_packet->stream_index = this->output_stream_->index;
    encoded_packet->pos = -1;
    // av_interleaved_write_frame assume a referencia ao pacote.
    throwIfAvError(
        av_interleaved_write_frame(this->output_format_context_.get(), encoded_packet.get()),
        "Nao foi possivel escrever o pacote MP4"
    );
    ++this->written_packet_count_;
}

void Mp4FileSink::close() {
    if (this->closed_) {
        return;
    }
    this->closed_ = true;
    throwIfAvError(av_write_trailer(this->output_format_context_.get()), "Nao foi possivel finalizar o MP4");
    this->output_format_context_.reset();
}

std::size_t Mp4FileSink::getWrittenPacketCount() const {
    return this->written_packet_count_;
}
