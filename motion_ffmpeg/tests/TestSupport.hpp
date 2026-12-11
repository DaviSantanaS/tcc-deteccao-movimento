#pragma once

#include "common/FfmpegPtr.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

// Falha o teste com arquivo e linha, sem depender de framework externo.
#define CHECK(condition)                                                                      \
    do {                                                                                      \
        if (!(condition)) {                                                                   \
            throw std::runtime_error(std::string(__FILE__) + ":" + std::to_string(__LINE__) + \
                                     ": CHECK falhou: " #condition);                          \
        }                                                                                     \
    } while (false)

// Pacote sintetico com 1 byte; o pts identifica o pacote nos testes.
inline AvPacketPtr makeSyntheticPacket(std::int64_t packet_timestamp, bool keyframe) {
    AvPacketPtr packet = allocateAvPacket();
    if (av_new_packet(packet.get(), 1) < 0) {
        throw std::bad_alloc{};
    }
    packet->data[0] = static_cast<std::uint8_t>(packet_timestamp & 0xff);
    packet->pts = packet_timestamp;
    packet->dts = packet_timestamp;
    if (keyframe) {
        packet->flags |= AV_PKT_FLAG_KEY;
    }
    return packet;
}

template <typename TestFunction>
int runTest(const char* test_name, TestFunction test_function) {
    try {
        test_function();
        std::cout << "[PASS] " << test_name << "\n";
        return 0;
    } catch (const std::exception& error) {
        std::cout << "[FAIL] " << test_name << ": " << error.what() << "\n";
        return 1;
    }
}
