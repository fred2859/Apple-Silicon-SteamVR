#include <steamvr_cloud/darwin_ipc/protocol.hpp>

#include <array>
#include <cstdlib>
#include <iostream>

using namespace steamvr_cloud;
using namespace steamvr_cloud::darwin_ipc;

namespace {

#define CHECK(expression) do { \
    if (!(expression)) { \
        std::cerr << __FILE__ << ':' << __LINE__ << ": " << #expression << '\n'; \
        std::abort(); \
    } \
} while (false)

void wire() {
    const std::array metadata{std::byte{0x12}, std::byte{0x34}};
    const Request expected{Kind::register_slot, 0x0102030405060708, 2, 3, 4, 5, metadata};
    std::vector<std::byte> frame;
    CHECK(encode(expected, frame) == Status::ok);
    CHECK(frame.size() == 54);
    CHECK(frame[0] == std::byte{0x53} && frame[1] == std::byte{0x56} &&
          frame[2] == std::byte{0x52} && frame[3] == std::byte{0x43});
    CHECK(frame[4] == std::byte{1} && frame[8] == std::byte{3} &&
          frame[12] == std::byte{54});
    CHECK(frame[16] == std::byte{8} && frame[23] == std::byte{1});
    CHECK(frame[24] == std::byte{2} && frame[32] == std::byte{3} && frame[40] == std::byte{4});
    CHECK(frame[48] == std::byte{5} && frame[52] == metadata[0] && frame[53] == metadata[1]);
    Request decoded{};
    CHECK(decode(frame, decoded) == Status::ok);
    CHECK(decoded.kind == expected.kind && decoded.session == expected.session &&
          decoded.epoch == expected.epoch && decoded.sequence == expected.sequence &&
          decoded.host_ns == expected.host_ns && decoded.selector == expected.selector &&
          decoded.metadata.size() == 2 && decoded.metadata[1] == metadata[1]);
    for (std::size_t length = 0; length < frame.size(); ++length) {
        CHECK(decode(std::span(frame).first(length), decoded) == Status::invalid_wire);
    }
    const auto mutate = [&frame](std::size_t offset, std::byte value) {
        auto bytes = frame;
        bytes[offset] = value;
        return bytes;
    };
    CHECK(decode(mutate(6, std::byte{1}), decoded) == Status::unsupported_version);
    CHECK(decode(mutate(8, std::byte{7}), decoded) == Status::invalid_wire);
    CHECK(decode(mutate(10, std::byte{1}), decoded) == Status::invalid_wire);
    CHECK(decode(mutate(15, std::byte{255}), decoded) == Status::invalid_wire);
    CHECK(decode(mutate(48, std::byte{16}), decoded) == Status::invalid_wire);
    CHECK(decoded.session == expected.session);
    const std::array<std::byte, max_metadata + 1> oversized{};
    auto invalid = expected;
    invalid.metadata = oversized;
    CHECK(encode(invalid, frame) == Status::invalid_wire && frame.size() == 54);
}

void ownership() {
    PeerGate gate(Route::index_native);
    Request open{Kind::open, 42, 10, 1, 1, 2, {}};
    CHECK(gate.check(1, open) == Status::wrong_peer);
    open.selector = 1;
    CHECK(gate.check(0, open) == Status::wrong_peer);
    CHECK(gate.check(1, open) == Status::ok);
    CHECK(gate.check(2, open) == Status::ok); // rejected delegate never commits the claim
    CHECK(gate.commit(1, open) == Status::ok);
    CHECK(gate.check(2, open) == Status::busy);

    Request submission{Kind::submit_slot, 42, 10, 3, 2, 1, {}};
    CHECK(gate.check(1, submission) == Status::wrong_phase);
    CHECK(gate.check(2, submission) == Status::wrong_peer);
    Request registration{Kind::register_slot, 42, 10, 2, 2, 1, {}};
    CHECK(gate.check(1, registration) == Status::ok);
    CHECK(gate.commit(1, registration) == Status::ok);
    CHECK(gate.check(1, registration) == Status::replay);
    registration.sequence = 4;
    CHECK(gate.check(1, registration) == Status::wrong_phase);
    CHECK(gate.check(1, submission) == Status::ok);
    CHECK(gate.commit(1, submission) == Status::ok);
    auto release = submission;
    release.kind = Kind::release_slot;
    release.sequence = 5;
    CHECK(gate.check(1, release) == Status::ok);
    CHECK(gate.commit(1, release) == Status::ok);
    submission.sequence = 6;
    CHECK(gate.check(1, submission) == Status::ok);
    CHECK(gate.disconnect(2).peer == 0);
    const auto disconnected = gate.disconnect(1);
    CHECK(disconnected.peer == 1 && disconnected.session == 42 && disconnected.epoch == 10);
    CHECK(gate.disconnect(1).peer == 0);
    CHECK(gate.check(1, submission) == Status::wrong_peer);
    CHECK(gate.check(2, open) == Status::stale_epoch);
    ++open.epoch;
    CHECK(gate.check(2, open) == Status::ok);
    CHECK(gate.commit(2, open) == Status::ok);
    CHECK(gate.check(2, submission) == Status::stale_epoch);
    ++submission.epoch;
    CHECK(gate.check(2, submission) == Status::wrong_phase);
    const Request close{Kind::close, 42, 11, 7, 1, 0, {}};
    CHECK(gate.check(2, close) == Status::ok);
    CHECK(gate.commit(2, close) == Status::ok);
    CHECK(gate.disconnect(2).peer == 0);
    CHECK(gate.check(1, open) == Status::stale_epoch);
}

} // namespace

int main() {
    wire();
    ownership();
    std::cout << "Darwin control wire and ownership checks passed\n";
}
