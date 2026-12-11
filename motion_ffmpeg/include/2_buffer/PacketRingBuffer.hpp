#pragma once

#include "common/FfmpegPtr.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

// Passo 2 do fluxo: guardar os pacotes codificados num buffer de pre-evento,
// na ordem de leitura.
//
// Todo acesso ocorre na mesma thread do laco principal (leitura, decodificacao
// e decisao sao sequenciais), por isso nao ha mutex.
//
// Os cortes acontecem sempre em keyframes: um MP4 so pode comecar em keyframe,
// entao a frente do buffer, depois de um corte, e sempre um keyframe.
// O tempo de cada pacote e o pts (ou o dts, se o pts faltar), na time_base da
// stream de entrada.
class PacketRingBuffer {
public:
    void pushPacket(AvPacketPtr encoded_packet);

    // Descarta tudo antes do ultimo keyframe com tempo <= cutoff_timestamp.
    // Assim o buffer cobre o instante cutoff_timestamp com o menor GOP possivel.
    std::size_t trimBefore(std::int64_t cutoff_timestamp);

    // Retira os pacotes a partir do ultimo keyframe com tempo <= start_timestamp.
    // Sem keyframe ate esse instante, usa o primeiro keyframe disponivel.
    // Sem nenhum keyframe, descarta tudo (nada e decodificavel) e retorna vazio.
    [[nodiscard]] std::vector<AvPacketPtr> takeFromKeyframeAtOrBefore(std::int64_t start_timestamp);

    [[nodiscard]] std::vector<AvPacketPtr> takeAll();

    std::size_t getPacketCount() const;

    static std::int64_t getPacketTimestamp(const AVPacket& encoded_packet);

private:
    bool checkIfKeyframeAt(std::size_t packet_position) const;
    bool findLastKeyframeAtOrBefore(std::int64_t timestamp, std::size_t& keyframe_position) const;
    bool findFirstKeyframe(std::size_t& keyframe_position) const;

    std::deque<AvPacketPtr> encoded_packets_;
};
