#pragma once

#include "common/FfmpegPtr.hpp"

#include <opencv2/core.hpp>
#include <opencv2/video/background_segm.hpp>

#include <cstdint>
#include <memory>

// Histerese do detector, independente de OpenCV: confirma o inicio depois de
// motion_start_frame_count frames com movimento e o fim depois de
// motion_end_frame_count frames sem movimento. Os primeiros warmup_frame_count
// frames so treinam o modelo de fundo.
class MotionHysteresis {
public:
    MotionHysteresis(int motion_start_frame_count, int motion_end_frame_count, std::uint64_t warmup_frame_count);

    // Retorna se o movimento esta ativo depois deste frame.
    bool update(bool motion_detected, std::uint64_t decoded_frame_index);

private:
    int motion_start_frame_count_ = 0;
    int motion_end_frame_count_ = 0;
    std::uint64_t warmup_frame_count_ = 0;
    bool motion_active_ = false;
    int consecutive_motion_frame_count_ = 0;
    int consecutive_idle_frame_count_ = 0;
};

struct MotionState {
    bool active = false;
    double foreground_ratio = 0.0;
};

// Passo 3 do fluxo: detectar movimento.
// MOG2 sobre o plano Y (luma) do frame decodificado, sem conversao de cor:
// H.264 entrega YUV, e o plano Y ja e uma imagem em tons de cinza.
class MotionDetector {
public:
    MotionDetector(
        int frame_width,
        int frame_height,
        double stream_fps,
        double motion_threshold_percent,
        int motion_start_frame_count,
        int motion_end_frame_count
    );
    ~MotionDetector();

    MotionState detectMotion(const AVFrame& decoded_frame, std::uint64_t decoded_frame_index);

private:
    std::int64_t countForegroundPixelsOnCpu(const AVFrame& decoded_frame);
    std::int64_t countForegroundPixelsOnCuda(const AVFrame& decoded_frame);

    std::int64_t frame_pixel_count_ = 0;
    double motion_threshold_ratio_ = 0.0;
    MotionHysteresis motion_hysteresis_;

    cv::Ptr<cv::BackgroundSubtractorMOG2> cpu_mog2_;
    cv::Mat cpu_morphology_kernel_;
    cv::Mat cpu_motion_mask_;

    // Estado CUDA (MOG2, filtro, mascara), criado so se chegar um frame na GPU.
    struct CudaState;
    std::unique_ptr<CudaState> cuda_state_;
};
