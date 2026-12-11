#include "4_record/EventRecorder.hpp"
#include "TestSupport.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace {

// Um arquivo "gravado" pelo sink falso: os pts recebidos e se foi fechado.
struct RecordedEvent {
    std::vector<std::int64_t> packet_timestamps;
    bool closed = false;
};

class CollectingSink : public PacketSink {
public:
    explicit CollectingSink(RecordedEvent& recorded_event) : recorded_event_(recorded_event) {}
    void writePacket(AvPacketPtr encoded_packet) override {
        this->recorded_event_.packet_timestamps.push_back(encoded_packet->pts);
    }
    void close() override { this->recorded_event_.closed = true; }

private:
    RecordedEvent& recorded_event_;
};

// Simula o laco do main com time_base = 1/30 (1 tick = 1 frame), 1 pacote
// por frame e decoder sem atraso: para cada i, onFrame(i) e depois onPacket(i).
// keyframe_interval define os keyframes (i % intervalo == 0, exceto i < first_keyframe).
struct Simulation {
    std::int64_t pre_event_ticks = 30;
    std::int64_t post_event_ticks = 30;
    std::int64_t keyframe_interval = 30;
    std::int64_t first_keyframe = 0;
    std::int64_t frame_total = 400;
    std::function<bool(std::int64_t)> motion_active_at;

    std::vector<std::unique_ptr<RecordedEvent>> run() {
        std::vector<std::unique_ptr<RecordedEvent>> recorded_events;
        EventRecorder event_recorder(this->pre_event_ticks, this->post_event_ticks, [&]() {
            recorded_events.push_back(std::make_unique<RecordedEvent>());
            return std::make_unique<CollectingSink>(*recorded_events.back());
        });
        for (std::int64_t frame_index = 0; frame_index < this->frame_total; ++frame_index) {
            event_recorder.onFrame(frame_index, this->motion_active_at(frame_index));
            const bool keyframe = frame_index >= this->first_keyframe && frame_index % this->keyframe_interval == 0;
            event_recorder.onPacket(makeSyntheticPacket(frame_index, keyframe));
        }
        event_recorder.finish();
        CHECK(event_recorder.getCompletedEventCount() == recorded_events.size());
        return recorded_events;
    }
};

void checkContiguous(const RecordedEvent& recorded_event, std::int64_t first_timestamp, std::int64_t last_timestamp) {
    CHECK(recorded_event.closed);
    CHECK(!recorded_event.packet_timestamps.empty());
    CHECK(recorded_event.packet_timestamps.front() == first_timestamp);
    CHECK(recorded_event.packet_timestamps.back() == last_timestamp);
    for (std::size_t position = 1; position < recorded_event.packet_timestamps.size(); ++position) {
        CHECK(recorded_event.packet_timestamps[position] == recorded_event.packet_timestamps[position - 1] + 1);
    }
}

}  // namespace

int main() {
    int failure_count = 0;

    failure_count += runTest("evento grava pre-evento, movimento e pos-evento", [] {
        Simulation simulation;
        simulation.motion_active_at = [](std::int64_t i) { return i >= 100 && i <= 150; };
        const auto recorded_events = simulation.run();
        CHECK(recorded_events.size() == 1);
        // Inicio: keyframe <= 100 - 30 = 70 -> 60. Fim: 151 + 30 = 181 fecha
        // antes do pacote 181 entrar, entao o ultimo gravado e o 180.
        checkContiguous(*recorded_events[0], 60, 180);
    });

    failure_count += runTest("movimento durante o pos-evento continua o mesmo arquivo", [] {
        Simulation simulation;
        simulation.motion_active_at = [](std::int64_t i) {
            return (i >= 100 && i <= 150) || (i >= 170 && i <= 175);
        };
        const auto recorded_events = simulation.run();
        CHECK(recorded_events.size() == 1);
        checkContiguous(*recorded_events[0], 60, 205);
    });

    failure_count += runTest("eventos separados geram arquivos separados", [] {
        Simulation simulation;
        simulation.motion_active_at = [](std::int64_t i) {
            return (i >= 100 && i <= 110) || (i >= 300 && i <= 310);
        };
        const auto recorded_events = simulation.run();
        CHECK(recorded_events.size() == 2);
        checkContiguous(*recorded_events[0], 60, 140);
        checkContiguous(*recorded_events[1], 270, 340);
    });

    failure_count += runTest("pre-evento zero comeca no keyframe do instante do movimento", [] {
        Simulation simulation;
        simulation.pre_event_ticks = 0;
        simulation.post_event_ticks = 0;
        simulation.motion_active_at = [](std::int64_t i) { return i >= 100 && i <= 110; };
        const auto recorded_events = simulation.run();
        CHECK(recorded_events.size() == 1);
        checkContiguous(*recorded_events[0], 90, 110);
    });

    failure_count += runTest("sem keyframe no buffer espera o proximo keyframe", [] {
        Simulation simulation;
        simulation.first_keyframe = 30;  // stream comeca no meio de um GOP
        simulation.motion_active_at = [](std::int64_t i) { return i >= 5 && i <= 100; };
        const auto recorded_events = simulation.run();
        CHECK(recorded_events.size() == 1);
        // O keyframe 30 entra no buffer depois de onFrame(30); abre em onFrame(31).
        checkContiguous(*recorded_events[0], 30, 130);
    });

    failure_count += runTest("fim da entrada durante o evento fecha o arquivo", [] {
        Simulation simulation;
        simulation.frame_total = 200;
        simulation.motion_active_at = [](std::int64_t i) { return i >= 150; };
        const auto recorded_events = simulation.run();
        CHECK(recorded_events.size() == 1);
        checkContiguous(*recorded_events[0], 120, 199);
    });

    failure_count += runTest("sem movimento o buffer fica limitado a pre-evento + 1 GOP", [] {
        std::size_t opened_sink_count = 0;
        EventRecorder event_recorder(30, 30, [&]() -> std::unique_ptr<PacketSink> {
            ++opened_sink_count;
            return nullptr;
        });
        // Sem acesso ao buffer interno, confere que nada abre; o limite do
        // buffer em si e coberto pelos testes de PacketRingBuffer::trimBefore.
        for (std::int64_t frame_index = 0; frame_index < 10000; ++frame_index) {
            event_recorder.onFrame(frame_index, false);
            event_recorder.onPacket(makeSyntheticPacket(frame_index, frame_index % 30 == 0));
        }
        CHECK(opened_sink_count == 0);
        CHECK(event_recorder.getState() == RecorderState::kIdle);
    });

    return failure_count == 0 ? 0 : 1;
}
