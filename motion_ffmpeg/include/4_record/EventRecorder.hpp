#pragma once

#include "common/FfmpegPtr.hpp"
#include "2_buffer/PacketRingBuffer.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

// Destino dos pacotes de um evento (o arquivo MP4 em producao; um coletor nos testes).
class PacketSink {
public:
    virtual ~PacketSink() = default;
    virtual void writePacket(AvPacketPtr encoded_packet) = 0;
    virtual void close() = 0;
};

using PacketSinkOpener = std::function<std::unique_ptr<PacketSink>()>;

enum class RecorderState {
    kIdle,             // sem evento: o buffer guarda so o pre-evento
    kWaitingKeyframe,  // movimento sem keyframe disponivel: espera o proximo
    kRecording,        // movimento ativo: cada pacote vai direto para o sink
    kPostRoll,         // movimento acabou: grava ate o fim do pos-evento
};

// Passo 4 do fluxo: salvar o conteudo do buffer.
// Decide o que fazer com cada pacote a partir do estado de movimento.
//
// Os tempos estao na time_base da stream de entrada. pre_event_ticks e
// post_event_ticks sao os segundos configurados ja convertidos para essa base.
class EventRecorder {
public:
    EventRecorder(std::int64_t pre_event_ticks, std::int64_t post_event_ticks, PacketSinkOpener sink_opener);

    // Chamado para cada pacote lido, depois de entrega-lo ao decoder.
    void onPacket(AvPacketPtr encoded_packet);

    // Chamado para cada frame decodificado, com o pts do frame e o estado do detector.
    void onFrame(std::int64_t frame_timestamp, bool motion_active);

    // Fim da entrada: grava o que restou e fecha o arquivo aberto.
    void finish();

    RecorderState getState() const;
    std::size_t getCompletedEventCount() const;

private:
    void openSinkWith(std::vector<AvPacketPtr> encoded_packets);
    void closeSink();

    std::int64_t pre_event_ticks_ = 0;
    std::int64_t post_event_ticks_ = 0;
    PacketSinkOpener sink_opener_;

    PacketRingBuffer packet_buffer_;
    std::unique_ptr<PacketSink> packet_sink_;
    RecorderState state_ = RecorderState::kIdle;
    std::int64_t post_roll_end_timestamp_ = 0;
    std::size_t completed_event_count_ = 0;
};
