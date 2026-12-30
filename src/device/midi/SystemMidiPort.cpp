// The system's MIDI port: the TAUREON MIDI Engine's WinMM transport.

#include "k5000/midi/EngineMidiPort.h"

#include <taureon/transports/winmm/WinmmTransport.hpp>

namespace k5000::device {

std::unique_ptr<MidiPort> makeSystemMidiPort() {
    return std::make_unique<EngineMidiPort>(std::make_unique<taureon::midi::winmm::WinmmTransport>(),
                                            "TAUREON MIDI Engine " K5000_MIDI_ENGINE_REVISION " (WinMM)");
}

} // namespace k5000::device