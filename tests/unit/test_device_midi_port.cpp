// The MIDI port adapter over the TAUREON MIDI Engine's transport interface,
// against a scripted transport. No real MIDI port is opened here.

#include "Fixtures.h"

#include "k5000/device/K5000Session.h"
#include "k5000/midi/EngineMidiPort.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace k5000;
using namespace k5000::device;
namespace eng = taureon::midi;

namespace {

eng::MidiEndpointDescriptor endpoint(const std::string& name, eng::MidiDirection direction) {
    eng::MidiEndpointDescriptor d;
    d.identity.backend = eng::MidiBackend::external;
    d.identity.direction = direction;
    d.identity.native = eng::ExternalRouteIdentity{"test", name};
    d.display_name = name;
    d.protocol = eng::MidiProtocol::midi1;
    return d;
}

/// What a test can see and steer of the transport the port owns.
struct Script {
    std::vector<eng::MidiEndpointDescriptor> endpoints{
        endpoint("K5000 In", eng::MidiDirection::input),
        endpoint("Other In", eng::MidiDirection::input),
        endpoint("K5000 Out", eng::MidiDirection::output),
    };
    bool enumerateFails = false;
    bool openFails = false;
    bool keepFailedState = false;
    bool sendFails = false;
    eng::MidiErrorCode sendError = eng::MidiErrorCode::native_api_error;
    eng::MidiConnectionRequest opened;
    int closes = 0;
    std::vector<std::vector<std::uint8_t>> sent;
    eng::MidiStreamEventHandler stream;
    eng::EndpointChangeHandler changes;
    /// Called for each message sent, to answer like an instrument.
    std::function<void(const std::vector<std::uint8_t>&)> onSend;

    void deliver(std::vector<std::uint8_t> bytes) const {
        eng::MidiStreamEvent event;
        event.payload = eng::NativeMidiMessage{eng::MidiBackend::external,
                                               eng::Midi1NativeMessage{std::move(bytes)}, std::nullopt};
        stream(event);
    }
    void lose(const std::string& detail) const {
        eng::MidiStreamEvent event;
        eng::MidiDataLossEvent loss;
        loss.detail = detail;
        event.payload = loss;
        stream(event);
    }
};

class ScriptedTransport final : public eng::IMidiTransport {
public:
    explicit ScriptedTransport(Script& script) : s_(script) {}

    eng::MidiBackend backend() const noexcept override { return eng::MidiBackend::external; }
    eng::MidiTransportCapabilities capabilities() const noexcept override { return {true, true}; }
    eng::MidiTransportDiagnostics diagnostics() const noexcept override { return {}; }
    eng::TransportState state() const noexcept override {
        if (failed_) {
            return eng::TransportState::failed;
        }
        return open_ ? eng::TransportState::open : eng::TransportState::closed;
    }
    eng::Result<std::vector<eng::MidiEndpointDescriptor>> enumerate() override {
        using R = eng::Result<std::vector<eng::MidiEndpointDescriptor>>;
        return s_.enumerateFails ? R::failure({eng::MidiErrorCode::backend_unavailable, "no MIDI service"})
                                 : R::success(s_.endpoints);
    }
    eng::Result<void> open(const eng::MidiConnectionRequest& request) override {
        if (failed_) {
            return eng::Result<void>::failure({eng::MidiErrorCode::invalid_state, "close before retry"});
        }
        if (s_.openFails) {
            failed_ = s_.keepFailedState;
            return eng::Result<void>::failure(
                {eng::MidiErrorCode::open_failure, "port in use", "midiInOpen", 4});
        }
        s_.opened = request;
        open_ = true;
        return eng::Result<void>::success();
    }
    eng::Result<void> close() override {
        ++s_.closes;
        failed_ = false;
        open_ = false;
        return eng::Result<void>::success();
    }
    eng::Result<void> send(const eng::NativeMidiMessage& message) override {
        if (s_.sendFails) {
            return eng::Result<void>::failure({s_.sendError, "send refused"});
        }
        const auto& bytes = std::get<eng::Midi1NativeMessage>(message.data).bytes;
        s_.sent.push_back(bytes);
        if (s_.onSend) {
            s_.onSend(bytes);
        }
        return eng::Result<void>::success();
    }
    void set_message_handler(eng::MidiMessageHandler) override {}
    void set_stream_event_handler(eng::MidiStreamEventHandler handler) override {
        if (handler) {
            s_.stream = std::move(handler); // a late call after close is allowed by the contract
        }
    }
    void set_endpoint_change_handler(eng::EndpointChangeHandler handler) override {
        if (handler) {
            s_.changes = std::move(handler);
        }
    }

private:
    Script& s_;
    bool open_ = false;
    bool failed_ = false;
};

struct Rig {
    Script script;
    EngineMidiPort port{std::make_unique<ScriptedTransport>(script), "scripted"};
};

} // namespace

TEST_CASE("the port lists inputs and outputs apart and keeps the list when the system fails",
          "[device][midi]") {
    Rig r;
    CHECK(r.port.inputs().empty());
    REQUIRE(r.port.refresh());
    CHECK(r.port.inputs() == std::vector<std::string>{"K5000 In", "Other In"});
    CHECK(r.port.outputs() == std::vector<std::string>{"K5000 Out"});
    r.script.enumerateFails = true;
    CHECK_FALSE(r.port.refresh());
    CHECK(r.port.lastError() == "no MIDI service");
    CHECK(r.port.inputs().size() == 2);
}

TEST_CASE("opening names exactly the chosen ports and a refusal leaves nothing open", "[device][midi]") {
    Rig r;
    REQUIRE(r.port.refresh());
    CHECK_FALSE(r.port.open(std::nullopt, std::nullopt));
    CHECK_FALSE(r.port.open(5, 0));
    CHECK_FALSE(r.port.isOpen());

    r.script.openFails = true;
    CHECK_FALSE(r.port.open(0, 0));
    CHECK(r.port.lastError() == "port in use (midiInOpen 4)");
    CHECK_FALSE(r.port.isOpen());
    std::vector<std::uint8_t> in;
    CHECK(r.port.poll(in) == PortStatus::NotOpen);
    CHECK(r.port.send(std::vector<std::uint8_t>{0xF0, 0xF7}) == PortStatus::NotOpen);

    r.script.openFails = false;
    REQUIRE(r.port.open(1, 0));
    CHECK(r.script.opened.receive_route == r.script.endpoints[1].identity);
    CHECK(r.script.opened.transmit_route == r.script.endpoints[2].identity);
    CHECK(r.port.canSend());
    CHECK(r.port.canReceive());

    // Input only: receiving works, sending is refused before the engine sees it.
    REQUIRE(r.port.open(0, std::nullopt));
    // One close for the refused open above (the engine needs it to recover),
    // one for the connection this open replaced.
    CHECK(r.script.closes == 2);
    CHECK_FALSE(r.script.opened.transmit_route.has_value());
    CHECK_FALSE(r.port.canSend());
    CHECK(r.port.send(std::vector<std::uint8_t>{0xF0, 0xF7}) == PortStatus::NotOpen);
    CHECK(r.script.sent.empty());
    r.port.close();
    CHECK_FALSE(r.port.isOpen());
    CHECK(r.script.closes == 3);
}

TEST_CASE("bytes arrive in order across engine messages and are handed over once", "[device][midi]") {
    Rig r;
    REQUIRE(r.port.refresh());
    REQUIRE(r.port.open(0, 0));
    r.script.deliver({0xF0, 0x40, 0x00});
    r.script.deliver({0x20, 0xF7});
    std::vector<std::uint8_t> in{0x01};
    CHECK(r.port.poll(in) == PortStatus::Ok);
    CHECK(in == std::vector<std::uint8_t>{0x01, 0xF0, 0x40, 0x00, 0x20, 0xF7}); // appended
    in.clear();
    CHECK(r.port.poll(in) == PortStatus::Ok);
    CHECK(in.empty());

    // What arrived before a port was opened again does not leak into the new connection.
    r.script.deliver({0xF0, 0x01});
    REQUIRE(r.port.open(0, 0));
    CHECK(r.port.poll(in) == PortStatus::Ok);
    CHECK(in.empty());
}

TEST_CASE("data the engine reports as lost is an error, never a shorter dump", "[device][midi]") {
    Rig r;
    REQUIRE(r.port.refresh());
    REQUIRE(r.port.open(0, 0));
    r.script.deliver({0xF0, 0x40});
    r.script.lose("input queue overflow");
    r.script.deliver({0x00, 0xF7});
    std::vector<std::uint8_t> in;
    CHECK(r.port.poll(in) == PortStatus::Error);
    CHECK(in.empty());
    CHECK(r.port.lastError() == "MIDI data was lost on the way in: input queue overflow");
    CHECK(r.port.poll(in) == PortStatus::Ok); // reported once; the port works on
    CHECK(in.empty());

    eng::EndpointChange gone;
    gone.kind = eng::EndpointChangeKind::disappeared;
    gone.identity = r.script.endpoints[1].identity; // another port: not ours
    r.script.changes(gone);
    CHECK(r.port.poll(in) == PortStatus::Ok);
    gone.identity = r.script.endpoints[0].identity;
    r.script.changes(gone);
    CHECK(r.port.poll(in) == PortStatus::Disconnected);
}

TEST_CASE("losing the output ends sending, not receiving", "[device][midi]") {
    Rig r;
    REQUIRE(r.port.refresh());
    REQUIRE(r.port.open(0, 0));
    eng::EndpointChange gone;
    gone.kind = eng::EndpointChangeKind::selected_route_unavailable;
    gone.identity = r.script.endpoints[2].identity; // the output
    r.script.changes(gone);

    r.script.deliver({0xF0, 0x40, 0xF7});
    std::vector<std::uint8_t> in;
    CHECK(r.port.poll(in) == PortStatus::Ok);
    CHECK(in == std::vector<std::uint8_t>{0xF0, 0x40, 0xF7});
    CHECK(r.port.send(std::vector<std::uint8_t>{0xF0, 0xF7}) == PortStatus::Disconnected);
    CHECK(r.port.lastError() == "the MIDI output went away");
    CHECK(r.script.sent.empty());

    // And the input alone: sending still works.
    REQUIRE(r.port.open(0, 0));
    gone.identity = r.script.endpoints[0].identity;
    r.script.changes(gone);
    CHECK(r.port.poll(in) == PortStatus::Disconnected);
    CHECK(r.port.send(std::vector<std::uint8_t>{0xF0, 0xF7}) == PortStatus::Ok);
}

TEST_CASE("send failures keep their meaning", "[device][midi]") {
    Rig r;
    REQUIRE(r.port.refresh());
    REQUIRE(r.port.open(0, 0));
    const std::vector<std::uint8_t> frame{0xF0, 0x7E, 0x00, 0x06, 0x01, 0xF7};
    CHECK(r.port.send(frame) == PortStatus::Ok);
    CHECK(r.script.sent == std::vector<std::vector<std::uint8_t>>{frame});
    r.script.sendFails = true;
    CHECK(r.port.send(frame) == PortStatus::Error);
    CHECK(r.port.lastError() == "send refused");
    r.script.sendError = eng::MidiErrorCode::transport_disconnected;
    CHECK(r.port.send(frame) == PortStatus::Disconnected);
}

TEST_CASE("the MIDI port can reopen after an engine failure that requires close", "[device][midi]") {
    Rig r;
    REQUIRE(r.port.refresh());
    r.script.keepFailedState = true; // WinMM requires close() to leave failed.
    r.script.openFails = true;
    REQUIRE_FALSE(r.port.open(0, 0));

    r.script.openFails = false;
    CHECK(r.port.open(1, 0));
}

TEST_CASE("a late loss callback belongs to the old MIDI connection", "[device][midi]") {
    Rig r;
    REQUIRE(r.port.refresh());
    REQUIRE(r.port.open(0, 0));
    const auto oldHandler = r.script.stream;
    r.port.close();
    REQUIRE(r.port.open(1, 0));

    eng::MidiStreamEvent late;
    eng::MidiDataLossEvent loss;
    loss.detail = "old input failed";
    late.payload = loss;
    oldHandler(late);
    const std::vector<std::uint8_t> frame{0xF0, 0x40, 0xF7};
    r.script.deliver(frame);

    std::vector<std::uint8_t> in;
    REQUIRE(r.port.poll(in) == PortStatus::Ok);
    CHECK(in == frame);
}

TEST_CASE("the K5000 protocol runs over the engine port in real time", "[device][midi]") {
    Rig r;
    REQUIRE(r.port.refresh());
    REQUIRE(r.port.open(0, 0));
    const auto patch = test::makeSingle("Lead", {{true, 0}});
    r.script.onSend = [&](const std::vector<std::uint8_t>& sent) {
        if (sent == sysex::oneSingleRequest(3, sysex::SingleBank::D, 41)) {
            const auto reply = sysex::encodeOneSingle(3, sysex::SingleBank::D, 41, patch).frame;
            const auto half = static_cast<std::ptrdiff_t>(reply.size() / 2);
            r.script.deliver({reply.begin(), reply.begin() + half});
            r.script.deliver({reply.begin() + half, reply.end()});
        }
    };
    SteadyClock clock;
    SessionOptions options;
    options.channel = 3;
    options.oneDump.timeoutMs = 300;
    options.oneDump.idleTimeoutMs = 300;
    K5000Session session(r.port, clock, options);
    const SinglesReply got = session.requestSingle(sysex::SingleBank::D, 41);
    REQUIRE(got.outcome == RequestOutcome::Received);
    REQUIRE(got.decoded.singles.size() == 1);
    CHECK(got.decoded.singles[0].single.rawPayload == patch);

    const SinglesReply none = session.requestSingle(sysex::SingleBank::D, 42);
    CHECK(none.outcome == RequestOutcome::NoReply);
}
