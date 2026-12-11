#include "2_buffer/PacketRingBuffer.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <utility>
#include <vector>

void PacketRingBuffer::pushPacket(AvPacketPtr encoded_packet) {
    if (!encoded_packet) {
        throw std::invalid_argument("O buffer nao aceita AVPacket nulo.");
    }
    this->encoded_packets_.push_back(std::move(encoded_packet));
}

std::size_t PacketRingBuffer::trimBefore(std::int64_t cutoff_timestamp) {
    std::size_t keyframe_position = 0;
    if (!this->findLastKeyframeAtOrBefore(cutoff_timestamp, keyframe_position)) {
        return 0;
    }
    this->encoded_packets_.erase(
        this->encoded_packets_.begin(),
        this->encoded_packets_.begin() + static_cast<std::ptrdiff_t>(keyframe_position)
    );
    return keyframe_position;
}

std::vector<AvPacketPtr> PacketRingBuffer::takeFromKeyframeAtOrBefore(std::int64_t start_timestamp) {
    std::size_t keyframe_position = 0;
    if (!this->findLastKeyframeAtOrBefore(start_timestamp, keyframe_position) &&
        !this->findFirstKeyframe(keyframe_position)) {
        this->encoded_packets_.clear();
        return {};
    }
    this->encoded_packets_.erase(
        this->encoded_packets_.begin(),
        this->encoded_packets_.begin() + static_cast<std::ptrdiff_t>(keyframe_position)
    );
    return this->takeAll();
}

std::vector<AvPacketPtr> PacketRingBuffer::takeAll() {
    std::vector<AvPacketPtr> encoded_packets(
        std::make_move_iterator(this->encoded_packets_.begin()),
        std::make_move_iterator(this->encoded_packets_.end())
    );
    this->encoded_packets_.clear();
    return encoded_packets;
}

std::size_t PacketRingBuffer::getPacketCount() const {
    return this->encoded_packets_.size();
}

std::int64_t PacketRingBuffer::getPacketTimestamp(const AVPacket& encoded_packet) {
    return encoded_packet.pts != AV_NOPTS_VALUE ? encoded_packet.pts : encoded_packet.dts;
}

bool PacketRingBuffer::checkIfKeyframeAt(std::size_t packet_position) const {
    const AVPacket& encoded_packet = *this->encoded_packets_[packet_position];
    return (encoded_packet.flags & AV_PKT_FLAG_KEY) != 0 &&
           PacketRingBuffer::getPacketTimestamp(encoded_packet) != AV_NOPTS_VALUE;
}

bool PacketRingBuffer::findLastKeyframeAtOrBefore(
    std::int64_t timestamp,
    std::size_t& keyframe_position
) const {
    bool keyframe_found = false;
    for (std::size_t packet_position = 0; packet_position < this->encoded_packets_.size(); ++packet_position) {
        if (this->checkIfKeyframeAt(packet_position) &&
            PacketRingBuffer::getPacketTimestamp(*this->encoded_packets_[packet_position]) <= timestamp) {
            keyframe_position = packet_position;
            keyframe_found = true;
        }
    }
    return keyframe_found;
}

bool PacketRingBuffer::findFirstKeyframe(std::size_t& keyframe_position) const {
    for (std::size_t packet_position = 0; packet_position < this->encoded_packets_.size(); ++packet_position) {
        if (this->checkIfKeyframeAt(packet_position)) {
            keyframe_position = packet_position;
            return true;
        }
    }
    return false;
}
