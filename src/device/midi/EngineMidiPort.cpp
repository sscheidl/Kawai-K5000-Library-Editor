#include "k5000/midi/EngineMidiPort.h"

#include <utility>
#include <variant>

namespace k5000::device {

namespace eng = taureon::midi;

namespace {

std::string describe(const eng::MidiError& error) {
    std::string text = error.message.empty() ? std::string("MIDI error") : error.message;
    if (!error.native_api.empty()) {
        text += " (" + error.native_api;
        if (error.native_code) {
            text += " " + std::to_string(*error.native_code);
        }
        text += ")";
    }
    return text;
}

PortStatus statusOf(eng::MidiErrorCode code) {
    switch (code) {
    case eng::MidiErrorCode::invalid_state:
        return PortStatus::NotOpen;
    case eng::MidiErrorCode::endpoint_disappeared:
    case eng::MidiErrorCode::endpoint_missing:
    case eng::MidiErrorCode::transport_disconnected:
        return PortStatus::Disconnected;
    default:
        return PortStatus::Error;
    }
}

} // namespace

EngineMidiPort::EngineMidiPort(std::unique_ptr<eng::IMidiTransport> transport, std::string backendName)
    : transport_(std::move(transport)), backendName_(std::move(backendName)) {}

EngineMidiPort::~EngineMidiPort() {
    close();
}

void EngineMidiPort::setError(std::string text) {
    const std::lock_guard lock(errorMutex_);
    lastError_ = std::move(text);
}

std::string EngineMidiPort::lastError() const {
    const std::lock_guard lock(errorMutex_);
    return lastError_;
}

bool EngineMidiPort::refresh() {
    auto found = transport_->enumerate();
    if (!found) {
        setError(describe(found.error()));
        return false;
    }
    inputs_.clear();
    outputs_.clear();
    inputNames_.clear();
    outputNames_.clear();
    for (eng::MidiEndpointDescriptor& endpoint : found.value()) {
        const bool input = endpoint.identity.direction == eng::MidiDirection::input;
        (input ? inputNames_ : outputNames_).push_back(endpoint.display_name);
        (input ? inputs_ : outputs_).push_back(std::move(endpoint));
    }
    return true;
}

bool EngineMidiPort::open(std::optional<std::size_t> input, std::optional<std::size_t> output) {
    close();
    if ((!input && !output) || (input && *input >= inputs_.size()) ||
        (output && *output >= outputs_.size())) {
        setError("no such MIDI port; read the port list again");
        return false;
    }
    if (needsClose_) {
        // A failed open or close leaves the engine in a state only close() ends.
        (void)transport_->close();
        needsClose_ = false;
    }
    // Every connection gets its own inbox. The handlers hold the inbox, not
    // this object: the engine may still call an old one for a moment after it
    // was replaced, and that must not reach the new connection.
    inbox_ = std::make_shared<Inbox>();
    transport_->set_stream_event_handler([inbox = inbox_](const eng::MidiStreamEvent& event) {
        const std::lock_guard lock(inbox->mutex);
        if (const auto* message = std::get_if<eng::NativeMidiMessage>(&event.payload)) {
            if (const auto* midi1 = std::get_if<eng::Midi1NativeMessage>(&message->data)) {
                if (inbox->bytes.size() + midi1->bytes.size() > kInboxLimit) {
                    // Nobody reads while no exchange runs; do not grow without end.
                    std::vector<std::uint8_t>().swap(inbox->bytes);
                    inbox->lost = true;
                    inbox->detail = "too much arrived unread";
                    return;
                }
                inbox->bytes.insert(inbox->bytes.end(), midi1->bytes.begin(), midi1->bytes.end());
            }
        } else if (const auto* loss = std::get_if<eng::MidiDataLossEvent>(&event.payload)) {
            inbox->lost = true;
            inbox->detail = loss->detail;
        }
    });
    // Each direction is lost on its own: an output that went away must not end
    // a receive on an input that is still there, and the other way round.
    const auto selectedIn = input ? std::optional(inputs_[*input].identity) : std::nullopt;
    const auto selectedOut = output ? std::optional(outputs_[*output].identity) : std::nullopt;
    transport_->set_endpoint_change_handler(
        [inbox = inbox_, selectedIn, selectedOut](const eng::EndpointChange& change) {
            const bool unavailable = change.kind == eng::EndpointChangeKind::selected_route_unavailable;
            if (!unavailable && change.kind != eng::EndpointChangeKind::disappeared) {
                return;
            }
            const bool in = selectedIn && change.identity == *selectedIn;
            const bool out = selectedOut && change.identity == *selectedOut;
            const bool isInput = change.identity.direction == eng::MidiDirection::input;
            const std::lock_guard lock(inbox->mutex);
            // A selected route reported without a matching identity still names its direction.
            if (in || (unavailable && !out && isInput && selectedIn)) {
                inbox->gone = true;
            }
            if (out || (unavailable && !in && !isInput && selectedOut)) {
                inbox->goneOut = true;
            }
        });

    eng::MidiConnectionRequest request;
    if (input) {
        request.receive_route = inputs_[*input].identity;
    }
    if (output) {
        request.transmit_route = outputs_[*output].identity;
    }
    if (const auto opened = transport_->open(request); !opened) {
        setError(describe(opened.error()));
        needsClose_ = true;
        transport_->set_stream_event_handler({});
        transport_->set_endpoint_change_handler({});
        return false;
    }
    receiving_ = input.has_value();
    sending_ = output.has_value();
    open_.store(true);
    return true;
}

void EngineMidiPort::close() {
    if (!open_.exchange(false)) {
        return;
    }
    sending_ = false;
    receiving_ = false;
    if (const auto closed = transport_->close(); !closed) {
        setError(describe(closed.error()));
        needsClose_ = true;
    }
    transport_->set_stream_event_handler({});
    transport_->set_endpoint_change_handler({});
}

PortStatus EngineMidiPort::send(std::span<const std::uint8_t> bytes) {
    if (!open_.load() || !sending_) {
        setError("no MIDI output is open");
        return PortStatus::NotOpen;
    }
    {
        const std::lock_guard lock(inbox_->mutex);
        if (inbox_->goneOut) {
            setError("the MIDI output went away");
            return PortStatus::Disconnected;
        }
    }
    eng::NativeMidiMessage message;
    message.backend = transport_->backend();
    message.data = eng::Midi1NativeMessage{{bytes.begin(), bytes.end()}};
    if (const auto sent = transport_->send(message); !sent) {
        setError(describe(sent.error()));
        return statusOf(sent.error().code);
    }
    return PortStatus::Ok;
}

PortStatus EngineMidiPort::poll(std::vector<std::uint8_t>& into) {
    if (!open_.load() || !receiving_) {
        return PortStatus::NotOpen;
    }
    std::string problem;
    PortStatus status = PortStatus::Ok;
    {
        const std::lock_guard lock(inbox_->mutex);
        if (inbox_->lost) {
            // What arrived around the hole is dropped with it.
            inbox_->lost = false;
            inbox_->bytes.clear();
            problem = "MIDI data was lost on the way in" +
                      (inbox_->detail.empty() ? std::string() : ": " + inbox_->detail);
            status = PortStatus::Error;
        } else if (inbox_->gone) {
            problem = "the MIDI input went away";
            status = PortStatus::Disconnected;
        } else {
            into.insert(into.end(), inbox_->bytes.begin(), inbox_->bytes.end());
            inbox_->bytes.clear();
        }
    }
    if (status != PortStatus::Ok) {
        setError(std::move(problem));
    }
    return status;
}

} // namespace k5000::device