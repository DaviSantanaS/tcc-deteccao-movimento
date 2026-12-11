#include "3_detect/MotionDetector.hpp"

extern "C" {
#include <libavutil/pixdesc.h>
}

#include <opencv2/imgproc.hpp>
#include <opencv2/opencv_modules.hpp>

// O caminho GPU so e compilado quando o OpenCV tem os modulos CUDA.
#if defined(HAVE_OPENCV_CUDABGSEGM) && defined(HAVE_OPENCV_CUDAFILTERS) && defined(HAVE_OPENCV_CUDAARITHM)
#define MOTION_FFMPEG_HAS_CUDA 1
#include <opencv2/core/cuda.hpp>
#include <opencv2/cudaarithm.hpp>
#include <opencv2/cudabgsegm.hpp>
#include <opencv2/cudafilters.hpp>
#endif

#include <cstdint>
#include <stdexcept>
#include <string>

namespace {

constexpr int kMog2HistoryFrameCount = 500;
constexpr double kMog2VarianceThreshold = 16.0;
constexpr double kMog2LearningRate = -1.0;  // negativo: taxa automatica do OpenCV
constexpr double kForegroundThreshold = 200.0;

}  // namespace

MotionHysteresis::MotionHysteresis(
    int motion_start_frame_count,
    int motion_end_frame_count,
    std::uint64_t warmup_frame_count
) :
    motion_start_frame_count_(motion_start_frame_count),
    motion_end_frame_count_(motion_end_frame_count),
    warmup_frame_count_(warmup_frame_count) {
    if (motion_start_frame_count <= 0 || motion_end_frame_count <= 0) {
        throw std::invalid_argument("As contagens de inicio e fim devem ser positivas.");
    }
}

bool MotionHysteresis::update(bool motion_detected, std::uint64_t decoded_frame_index) {
    if (decoded_frame_index < this->warmup_frame_count_) {
        this->consecutive_motion_frame_count_ = 0;
        this->consecutive_idle_frame_count_ = 0;
        return this->motion_active_;
    }
    if (!this->motion_active_) {
        this->consecutive_motion_frame_count_ = motion_detected ? this->consecutive_motion_frame_count_ + 1 : 0;
        if (this->consecutive_motion_frame_count_ >= this->motion_start_frame_count_) {
            this->motion_active_ = true;
            this->consecutive_motion_frame_count_ = 0;
        }
    } else {
        this->consecutive_idle_frame_count_ = motion_detected ? 0 : this->consecutive_idle_frame_count_ + 1;
        if (this->consecutive_idle_frame_count_ >= this->motion_end_frame_count_) {
            this->motion_active_ = false;
            this->consecutive_idle_frame_count_ = 0;
        }
    }
    return this->motion_active_;
}

#ifdef MOTION_FFMPEG_HAS_CUDA
struct MotionDetector::CudaState {
    cv::Ptr<cv::cuda::BackgroundSubtractorMOG2> mog2;
    cv::Ptr<cv::cuda::Filter> morphology_filter;
    cv::cuda::GpuMat motion_mask;
    cv::cuda::Stream stream;
};
#else
struct MotionDetector::CudaState {};
#endif

MotionDetector::MotionDetector(
    int frame_width,
    int frame_height,
    double stream_fps,
    double motion_threshold_percent,
    int motion_start_frame_count,
    int motion_end_frame_count
) :
    frame_pixel_count_(static_cast<std::int64_t>(frame_width) * static_cast<std::int64_t>(frame_height)),
    motion_threshold_ratio_(motion_threshold_percent / 100.0),
    // Aquecimento de 1 s: o MOG2 precisa de alguns frames para aprender o fundo.
    motion_hysteresis_(motion_start_frame_count, motion_end_frame_count,
                       static_cast<std::uint64_t>(stream_fps + 0.5)) {
    if (motion_threshold_percent <= 0.0 || motion_threshold_percent > 100.0) {
        throw std::invalid_argument("O limiar de movimento deve estar em (0, 100].");
    }
    if (this->frame_pixel_count_ <= 0) {
        throw std::invalid_argument("Resolucao invalida.");
    }
    this->cpu_morphology_kernel_ = cv::getStructuringElement(cv::MORPH_RECT, cv::Size(3, 3));
}

MotionDetector::~MotionDetector() = default;

MotionState MotionDetector::detectMotion(const AVFrame& decoded_frame, std::uint64_t decoded_frame_index) {
    const std::int64_t foreground_pixel_count = decoded_frame.format == AV_PIX_FMT_CUDA
        ? this->countForegroundPixelsOnCuda(decoded_frame)
        : this->countForegroundPixelsOnCpu(decoded_frame);

    MotionState motion_state;
    motion_state.foreground_ratio =
        static_cast<double>(foreground_pixel_count) / static_cast<double>(this->frame_pixel_count_);
    motion_state.active = this->motion_hysteresis_.update(
        motion_state.foreground_ratio >= this->motion_threshold_ratio_, decoded_frame_index
    );
    return motion_state;
}

std::int64_t MotionDetector::countForegroundPixelsOnCpu(const AVFrame& decoded_frame) {
    const AVPixFmtDescriptor* pixel_format = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(decoded_frame.format));
    // Nos formatos YUV de 8 bits (yuv420p, yuvj420p, nv12...) o plano 0 e o Y.
    if (pixel_format == nullptr || (pixel_format->flags & AV_PIX_FMT_FLAG_RGB) ||
        pixel_format->comp[0].plane != 0 || pixel_format->comp[0].depth != 8) {
        throw std::runtime_error(
            std::string("Formato de frame nao suportado: ") +
            (pixel_format ? pixel_format->name : "desconhecido")
        );
    }
    // Cabecalho sobre a memoria do frame, sem copia; vale ate av_frame_unref.
    const cv::Mat luma_plane(
        decoded_frame.height, decoded_frame.width, CV_8UC1,
        decoded_frame.data[0], static_cast<std::size_t>(decoded_frame.linesize[0])
    );
    if (!this->cpu_mog2_) {
        this->cpu_mog2_ = cv::createBackgroundSubtractorMOG2(kMog2HistoryFrameCount, kMog2VarianceThreshold, false);
    }
    this->cpu_mog2_->apply(luma_plane, this->cpu_motion_mask_, kMog2LearningRate);
    cv::threshold(this->cpu_motion_mask_, this->cpu_motion_mask_, kForegroundThreshold, 255, cv::THRESH_BINARY);
    cv::morphologyEx(this->cpu_motion_mask_, this->cpu_motion_mask_, cv::MORPH_OPEN, this->cpu_morphology_kernel_);
    return cv::countNonZero(this->cpu_motion_mask_);
}

#ifdef MOTION_FFMPEG_HAS_CUDA
std::int64_t MotionDetector::countForegroundPixelsOnCuda(const AVFrame& decoded_frame) {
    if (!this->cuda_state_) {
        this->cuda_state_ = std::make_unique<CudaState>();
        this->cuda_state_->mog2 = cv::cuda::createBackgroundSubtractorMOG2(
            kMog2HistoryFrameCount, kMog2VarianceThreshold, false
        );
        this->cuda_state_->morphology_filter = cv::cuda::createMorphologyFilter(
            cv::MORPH_OPEN, CV_8UC1, this->cpu_morphology_kernel_
        );
    }
    // data[0] e o plano Y (NV12) na memoria da GPU; o GpuMat so aponta para ele.
    // Vale ate av_frame_unref, que devolve a superficie ao pool do decoder.
    const cv::cuda::GpuMat luma_plane(
        decoded_frame.height, decoded_frame.width, CV_8UC1,
        decoded_frame.data[0], static_cast<std::size_t>(decoded_frame.linesize[0])
    );
    CudaState& cuda_state = *this->cuda_state_;
    cuda_state.mog2->apply(luma_plane, cuda_state.motion_mask, kMog2LearningRate, cuda_state.stream);
    cv::cuda::threshold(cuda_state.motion_mask, cuda_state.motion_mask, kForegroundThreshold, 255,
                        cv::THRESH_BINARY, cuda_state.stream);
    cuda_state.morphology_filter->apply(cuda_state.motion_mask, cuda_state.motion_mask, cuda_state.stream);
    // Sincroniza antes de devolver o frame ao decoder e de contar os pixels.
    cuda_state.stream.waitForCompletion();
    return cv::cuda::countNonZero(cuda_state.motion_mask);
}
#else
std::int64_t MotionDetector::countForegroundPixelsOnCuda(const AVFrame&) {
    throw std::runtime_error("Frame CUDA recebido, mas este OpenCV foi compilado sem os modulos CUDA.");
}
#endif
