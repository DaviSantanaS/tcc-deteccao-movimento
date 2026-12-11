#include "1_receive/StreamReceiver.hpp"
#include "3_detect/FrameDecoder.hpp"
#include "3_detect/MotionDetector.hpp"
#include "4_record/EventRecorder.hpp"
#include "4_record/Mp4FileSink.hpp"

extern "C" {
#include <libavutil/mathematics.h>
}

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>

// Compartilhada entre o handler de sinal e o laco principal (e o callback de
// interrupcao do FFmpeg); por isso fica no namespace global e e atomica.
std::atomic<bool> keep_running{true};

namespace {

void handleTerminationSignal(int) {
    ::keep_running = false;
}

double parseNonNegativeSeconds(const std::string& seconds_text, const std::string& argument_name) {
    std::size_t parsed_character_count = 0;
    const double seconds = std::stod(seconds_text, &parsed_character_count);
    if (parsed_character_count != seconds_text.size() || !(seconds >= 0.0)) {
        throw std::invalid_argument(argument_name + " deve ser um numero de segundos >= 0: " + seconds_text);
    }
    return seconds;
}

int parsePositiveInt(const std::string& value_text, const std::string& argument_name) {
    std::size_t parsed_character_count = 0;
    const int value = std::stoi(value_text, &parsed_character_count);
    if (parsed_character_count != value_text.size() || value <= 0) {
        throw std::invalid_argument(argument_name + " deve ser um inteiro positivo: " + value_text);
    }
    return value;
}

std::int64_t convertSecondsToTicks(double seconds, AVRational time_base) {
    // seconds / time_base, arredondado: ex. 5 s em 1/90000 = 450000 ticks.
    return av_rescale_q(static_cast<std::int64_t>(seconds * 1000000.0 + 0.5), AVRational{1, 1000000}, time_base);
}

std::filesystem::path buildEventFilePath(const std::filesystem::path& output_directory, std::size_t event_number) {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local_time{};
    localtime_r(&now, &local_time);
    std::ostringstream file_name;
    file_name << "event_" << std::put_time(&local_time, "%Y%m%d_%H%M%S") << "_" << event_number << ".mp4";
    return output_directory / file_name.str();
}

void printUsage(const char* program_name) {
    std::cerr << "Uso: " << program_name
              << " <entrada> [saida=./recordings] [pre_s=5] [pos_s=5] [limiar_%=1.0]"
                 " [inicio_frames=2] [fim_frames=3] [device=auto|cpu|cuda]\n"
                 "  entrada: URL rtsp://... ou arquivo de video\n";
}

}  // namespace

int main(int argument_count, char** argument_values) {
    if (argument_count < 2 || argument_count > 9) {
        printUsage(argument_values[0]);
        return 1;
    }
    std::signal(SIGINT, handleTerminationSignal);
    std::signal(SIGTERM, handleTerminationSignal);

    try {
        const auto argument_or = [&](int index, const char* default_value) {
            return std::string(argument_count > index ? argument_values[index] : default_value);
        };
        const std::string input_source = argument_values[1];
        const std::filesystem::path output_directory = std::filesystem::absolute(argument_or(2, "./recordings"));
        const double pre_event_seconds = parseNonNegativeSeconds(argument_or(3, "5"), "pre_s");
        const double post_event_seconds = parseNonNegativeSeconds(argument_or(4, "5"), "pos_s");
        const double motion_threshold_percent = std::stod(argument_or(5, "1.0"));
        const int motion_start_frame_count = parsePositiveInt(argument_or(6, "2"), "inicio_frames");
        const int motion_end_frame_count = parsePositiveInt(argument_or(7, "3"), "fim_frames");
        const DecodeDevice requested_device = parseDecodeDevice(argument_or(8, "auto"));

        // 1. receber
        StreamReceiver stream_receiver(input_source, ::keep_running);
        const AVRational stream_time_base = stream_receiver.getTimeBase();
        // 3. detectar (decoder + MOG2)
        FrameDecoder frame_decoder(stream_receiver.getCodecParameters(), stream_time_base, requested_device);
        MotionDetector motion_detector(
            stream_receiver.getWidth(), stream_receiver.getHeight(), stream_receiver.getFramesPerSecond(),
            motion_threshold_percent, motion_start_frame_count, motion_end_frame_count
        );

        std::filesystem::create_directories(output_directory);
        std::size_t opened_event_count = 0;
        // 2. guardar e 4. salvar: o EventRecorder tem o buffer e abre um MP4 por evento.
        EventRecorder event_recorder(
            convertSecondsToTicks(pre_event_seconds, stream_time_base),
            convertSecondsToTicks(post_event_seconds, stream_time_base),
            [&]() -> std::unique_ptr<PacketSink> {
                ++opened_event_count;
                const auto event_file_path = buildEventFilePath(output_directory, opened_event_count);
                std::cout << "MP4_STARTED path=" << event_file_path << std::endl;
                return std::make_unique<Mp4FileSink>(event_file_path, stream_receiver.getCodecParameters(), stream_time_base);
            }
        );

        std::cout << "STREAM width=" << stream_receiver.getWidth() << " height=" << stream_receiver.getHeight()
                  << " fps=" << stream_receiver.getFramesPerSecond()
                  << " time_base=" << stream_time_base.num << "/" << stream_time_base.den
                  << " decoder=" << (frame_decoder.checkIfUsingCuda() ? "cuda" : "cpu") << "\n"
                  << "EVENT pre_s=" << pre_event_seconds << " post_s=" << post_event_seconds << std::endl;

        std::uint64_t decoded_frame_count = 0;
        bool motion_was_active = false;
        const auto handle_decoded_frame = [&](const AVFrame& decoded_frame) {
            // 3. detectar
            const MotionState motion_state = motion_detector.detectMotion(decoded_frame, decoded_frame_count);
            const std::int64_t frame_timestamp = decoded_frame.best_effort_timestamp;
            if (motion_state.active != motion_was_active) {
                std::cout << (motion_state.active ? "MOTION_STARTED" : "MOTION_ENDED")
                          << " frame=" << decoded_frame_count
                          << " t=" << frame_timestamp * av_q2d(stream_time_base) << std::endl;
                motion_was_active = motion_state.active;
            }
            // 4. salvar: decide, pelo pts, se o buffer vira arquivo ou se o arquivo fecha
            event_recorder.onFrame(frame_timestamp, motion_state.active);
            ++decoded_frame_count;
        };

        // Uma thread, uma ordem fixa: le o pacote, decodifica, decide, guarda.
        // O pacote so vai para o buffer depois de passar pelo decoder, porque
        // avcodec_send_packet cria a propria referencia e nao toma posse dele.
        AvPacketPtr encoded_packet;
        while (::keep_running && stream_receiver.readPacket(encoded_packet)) {    // 1. receber
            frame_decoder.decodePacket(encoded_packet.get(), handle_decoded_frame); // 3. e 4. (por frame)
            event_recorder.onPacket(std::move(encoded_packet));                    // 2. guardar (ou gravar)
        }
        if (::keep_running) {
            frame_decoder.decodePacket(nullptr, handle_decoded_frame);  // drena o decoder no fim da entrada
        }
        event_recorder.finish();

        std::cout << "CAPTURE_COMPLETE decoded_frames=" << decoded_frame_count
                  << " saved_files=" << event_recorder.getCompletedEventCount() << std::endl;
    } catch (const std::exception& error) {
        std::cerr << "[fatal] " << error.what() << "\n";
        return 2;
    }
    return 0;
}
