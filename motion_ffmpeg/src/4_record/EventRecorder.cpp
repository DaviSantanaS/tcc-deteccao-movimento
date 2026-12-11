#include "4_record/EventRecorder.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

EventRecorder::EventRecorder(
    std::int64_t pre_event_ticks,
    std::int64_t post_event_ticks,
    PacketSinkOpener sink_opener
) :
    pre_event_ticks_(pre_event_ticks),
    post_event_ticks_(post_event_ticks),
    sink_opener_(std::move(sink_opener)) {
    if (pre_event_ticks < 0 || post_event_ticks < 0 || !this->sink_opener_) {
        throw std::invalid_argument("Pre e pos-evento devem ser >= 0 e o sink deve existir.");
    }
}

void EventRecorder::onPacket(AvPacketPtr encoded_packet) {
    if (this->packet_sink_) {
        this->packet_sink_->writePacket(std::move(encoded_packet));
        return;
    }
    this->packet_buffer_.pushPacket(std::move(encoded_packet));
}

void EventRecorder::onFrame(std::int64_t frame_timestamp, bool motion_active) {
    if (frame_timestamp == AV_NOPTS_VALUE) {
        return;
    }

    switch (this->state_) {
    case RecorderState::kIdle:
        if (motion_active) {
            auto encoded_packets = this->packet_buffer_.takeFromKeyframeAtOrBefore(
                frame_timestamp - this->pre_event_ticks_
            );
            if (encoded_packets.empty()) {
                this->state_ = RecorderState::kWaitingKeyframe;
            } else {
                this->openSinkWith(std::move(encoded_packets));
                this->state_ = RecorderState::kRecording;
            }
        } else {
            (void)this->packet_buffer_.trimBefore(frame_timestamp - this->pre_event_ticks_);
        }
        break;

    case RecorderState::kWaitingKeyframe: {
        auto encoded_packets = this->packet_buffer_.takeFromKeyframeAtOrBefore(
            std::numeric_limits<std::int64_t>::min()
        );
        if (!encoded_packets.empty()) {
            this->openSinkWith(std::move(encoded_packets));
            this->state_ = motion_active ? RecorderState::kRecording : RecorderState::kPostRoll;
            this->post_roll_end_timestamp_ = frame_timestamp + this->post_event_ticks_;
        } else if (!motion_active) {
            // O evento acabou sem nenhum keyframe: nao ha o que gravar.
            this->state_ = RecorderState::kIdle;
        }
        break;
    }

    case RecorderState::kRecording:
        if (motion_active) {
            break;
        }
        this->post_roll_end_timestamp_ = frame_timestamp + this->post_event_ticks_;
        this->state_ = RecorderState::kPostRoll;
        // Sem break: com pos-evento 0, o prazo ja venceu neste mesmo frame.
        [[fallthrough]];

    case RecorderState::kPostRoll:
        if (motion_active) {
            // Movimento voltou durante o pos-evento: continua no mesmo arquivo.
            this->state_ = RecorderState::kRecording;
        } else if (frame_timestamp >= this->post_roll_end_timestamp_) {
            this->closeSink();
            this->state_ = RecorderState::kIdle;
        }
        break;
    }
}

void EventRecorder::finish() {
    if (this->packet_sink_) {
        for (auto& encoded_packet : this->packet_buffer_.takeAll()) {
            this->packet_sink_->writePacket(std::move(encoded_packet));
        }
        this->closeSink();
    }
    this->state_ = RecorderState::kIdle;
}

RecorderState EventRecorder::getState() const {
    return this->state_;
}

std::size_t EventRecorder::getCompletedEventCount() const {
    return this->completed_event_count_;
}

void EventRecorder::openSinkWith(std::vector<AvPacketPtr> encoded_packets) {
    this->packet_sink_ = this->sink_opener_();
    if (!this->packet_sink_) {
        throw std::runtime_error("O sink do evento nao foi criado.");
    }
    for (auto& encoded_packet : encoded_packets) {
        this->packet_sink_->writePacket(std::move(encoded_packet));
    }
}

void EventRecorder::closeSink() {
    this->packet_sink_->close();
    this->packet_sink_.reset();
    ++this->completed_event_count_;
}
