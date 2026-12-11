#include "2_buffer/PacketRingBuffer.hpp"
#include "TestSupport.hpp"

#include <cstdint>
#include <vector>

namespace {

// GOP de 10: keyframes em 0, 10, 20, ...; pts = indice do pacote.
void fillWithGops(PacketRingBuffer& packet_buffer, std::int64_t packet_total) {
    for (std::int64_t packet_timestamp = 0; packet_timestamp < packet_total; ++packet_timestamp) {
        packet_buffer.pushPacket(makeSyntheticPacket(packet_timestamp, packet_timestamp % 10 == 0));
    }
}

}  // namespace

int main() {
    int failure_count = 0;

    failure_count += runTest("trim mantem o ultimo keyframe antes do corte", [] {
        PacketRingBuffer packet_buffer;
        fillWithGops(packet_buffer, 35);
        // Corte em 25: o ultimo keyframe <= 25 e o 20; sobram 20..34.
        CHECK(packet_buffer.trimBefore(25) == 20);
        CHECK(packet_buffer.getPacketCount() == 15);
        const auto remaining_packets = packet_buffer.takeAll();
        CHECK(remaining_packets.front()->pts == 20);
        CHECK(remaining_packets.back()->pts == 34);
    });

    failure_count += runTest("trim sem keyframe antes do corte nao descarta", [] {
        PacketRingBuffer packet_buffer;
        fillWithGops(packet_buffer, 35);
        CHECK(packet_buffer.trimBefore(-1) == 0);
        CHECK(packet_buffer.getPacketCount() == 35);
    });

    failure_count += runTest("take parte do keyframe que cobre o pre-evento", [] {
        PacketRingBuffer packet_buffer;
        fillWithGops(packet_buffer, 35);
        const auto taken_packets = packet_buffer.takeFromKeyframeAtOrBefore(17);
        CHECK(taken_packets.size() == 25);
        CHECK(taken_packets.front()->pts == 10);
        CHECK((taken_packets.front()->flags & AV_PKT_FLAG_KEY) != 0);
        CHECK(packet_buffer.getPacketCount() == 0);
    });

    failure_count += runTest("take antes do primeiro keyframe usa o primeiro keyframe", [] {
        PacketRingBuffer packet_buffer;
        packet_buffer.pushPacket(makeSyntheticPacket(5, false));
        packet_buffer.pushPacket(makeSyntheticPacket(6, false));
        packet_buffer.pushPacket(makeSyntheticPacket(7, true));
        packet_buffer.pushPacket(makeSyntheticPacket(8, false));
        const auto taken_packets = packet_buffer.takeFromKeyframeAtOrBefore(0);
        CHECK(taken_packets.size() == 2);
        CHECK(taken_packets.front()->pts == 7);
    });

    failure_count += runTest("take sem nenhum keyframe descarta tudo", [] {
        PacketRingBuffer packet_buffer;
        packet_buffer.pushPacket(makeSyntheticPacket(1, false));
        packet_buffer.pushPacket(makeSyntheticPacket(2, false));
        CHECK(packet_buffer.takeFromKeyframeAtOrBefore(100).empty());
        CHECK(packet_buffer.getPacketCount() == 0);
    });

    failure_count += runTest("pacote sem pts usa o dts", [] {
        AvPacketPtr packet = makeSyntheticPacket(3, true);
        packet->pts = AV_NOPTS_VALUE;
        packet->dts = 42;
        CHECK(PacketRingBuffer::getPacketTimestamp(*packet) == 42);
    });

    return failure_count == 0 ? 0 : 1;
}
