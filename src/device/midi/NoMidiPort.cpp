// A build without a MIDI backend (K5000_ENABLE_MIDI off, or not Windows).

#include "k5000/device/MidiPort.h"

namespace k5000::device {

std::unique_ptr<MidiPort> makeSystemMidiPort() {
    return nullptr;
}

} // namespace k5000::device