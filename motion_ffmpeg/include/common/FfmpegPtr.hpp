#pragma once

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/buffer.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
}

#include <memory>
#include <stdexcept>
#include <string>

// Ponteiros RAII para os recursos do FFmpeg usados no pipeline.
struct AvPacketDeleter {
    void operator()(AVPacket* packet) const noexcept { av_packet_free(&packet); }
};
struct AvFrameDeleter {
    void operator()(AVFrame* frame) const noexcept { av_frame_free(&frame); }
};
struct AvCodecContextDeleter {
    void operator()(AVCodecContext* codec_context) const noexcept { avcodec_free_context(&codec_context); }
};
struct AvInputFormatContextDeleter {
    void operator()(AVFormatContext* format_context) const noexcept { avformat_close_input(&format_context); }
};
struct AvBufferRefDeleter {
    void operator()(AVBufferRef* buffer_ref) const noexcept { av_buffer_unref(&buffer_ref); }
};

using AvPacketPtr = std::unique_ptr<AVPacket, AvPacketDeleter>;
using AvFramePtr = std::unique_ptr<AVFrame, AvFrameDeleter>;
using AvCodecContextPtr = std::unique_ptr<AVCodecContext, AvCodecContextDeleter>;
using AvInputFormatContextPtr = std::unique_ptr<AVFormatContext, AvInputFormatContextDeleter>;
using AvBufferRefPtr = std::unique_ptr<AVBufferRef, AvBufferRefDeleter>;

inline AvPacketPtr allocateAvPacket() {
    AvPacketPtr packet{av_packet_alloc()};
    if (!packet) {
        throw std::bad_alloc{};
    }
    return packet;
}

inline AvFramePtr allocateAvFrame() {
    AvFramePtr frame{av_frame_alloc()};
    if (!frame) {
        throw std::bad_alloc{};
    }
    return frame;
}

inline std::string describeAvError(int error_code) {
    char error_text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(error_code, error_text, sizeof(error_text));
    return error_text;
}

inline void throwIfAvError(int status, const std::string& context) {
    if (status < 0) {
        throw std::runtime_error(context + ": " + describeAvError(status));
    }
}
