#include "3_detect/MotionDetector.hpp"
#include "TestSupport.hpp"

#include <cstdint>
#include <string>

namespace {

// Aplica uma sequencia ('M' = movimento detectado, '.' = sem movimento) e
// devolve o estado ativo depois de cada frame ('A' ativo, '-' inativo).
std::string runPattern(MotionHysteresis& motion_hysteresis, const std::string& detection_pattern) {
    std::string active_pattern;
    std::uint64_t frame_index = 0;
    for (const char detection : detection_pattern) {
        active_pattern += motion_hysteresis.update(detection == 'M', frame_index++) ? 'A' : '-';
    }
    return active_pattern;
}

}  // namespace

int main() {
    int failure_count = 0;

    failure_count += runTest("inicio exige frames consecutivos e fim exige frames parados", [] {
        MotionHysteresis motion_hysteresis(2, 3, 0);
        CHECK(runPattern(motion_hysteresis, "M.MM..M...") == "---AAAAAA-");
    });

    failure_count += runTest("aquecimento ignora deteccoes", [] {
        MotionHysteresis motion_hysteresis(1, 1, 3);
        CHECK(runPattern(motion_hysteresis, "MMMM.") == "---A-");
    });

    failure_count += runTest("contagens invalidas sao rejeitadas", [] {
        bool rejected = false;
        try {
            MotionHysteresis motion_hysteresis(0, 1, 0);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        CHECK(rejected);
    });

    return failure_count == 0 ? 0 : 1;
}
