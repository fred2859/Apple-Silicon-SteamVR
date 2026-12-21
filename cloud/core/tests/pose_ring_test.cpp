#include <steamvr_cloud/core/pose_ring.hpp>

#include <array>
#include <cassert>
#include <chrono>
#include <limits>
#include <memory>
#include <thread>

#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace steamvr_cloud::core;
using Status = PoseRingStatus;

namespace {

PoseBytes message(std::uint64_t sequence) {
    PoseMessage pose;
    pose.header.sequence = sequence;
    PoseBytes bytes;
    assert(encode_pose(pose, bytes) == WireError::none);
    return bytes;
}

void check_wrap_and_backpressure() {
    PoseRingCursor producer;
    PoseRingCursor consumer;
    std::array<PoseBytes, 2> slots{};
    PoseRingWriter writer(slots, producer, consumer);
    PoseRingReader reader(slots, producer, consumer);

    auto bytes = message(42);
    assert(reader.pop(bytes) == Status::empty && bytes == message(42));
    assert(writer.push(message(1)) == Status::ok);
    assert(writer.push(message(2)) == Status::ok);
    assert(writer.push(message(3)) == Status::full);
    assert(reader.pop(bytes) == Status::ok && bytes == message(1));
    assert(writer.push(message(3)) == Status::ok);
    assert(reader.pop(bytes) == Status::ok && bytes == message(2));
    assert(reader.pop(bytes) == Status::ok && bytes == message(3));
    assert(reader.pop(bytes) == Status::empty);

    assert(writer.push(message(4)) == Status::ok);
    consumer.published.store(2);
    assert(writer.push(message(5)) == Status::invalid_cursor);
    consumer.published.store(3);
    producer.published.store(6);
    assert(reader.pop(bytes) == Status::invalid_cursor && bytes == message(3));

    PoseRingWriter invalid(slots, producer, producer);
    assert(invalid.push(bytes) == Status::invalid_layout);
    PoseRingReader empty({}, producer, consumer);
    assert(empty.pop(bytes) == Status::invalid_layout);
}

void check_sequence_exhaustion() {
    PoseRingCursor producer;
    PoseRingCursor consumer;
    constexpr auto last = std::numeric_limits<std::uint64_t>::max();
    producer.published.store(last - 1);
    consumer.published.store(last - 1);
    std::array<PoseBytes, 1> slots{};
    PoseRingWriter writer(slots, producer, consumer);
    PoseRingReader reader(slots, producer, consumer);

    auto bytes = message(last);
    assert(writer.push(bytes) == Status::ok);
    assert(writer.push(bytes) == Status::sequence_exhausted);
    assert(reader.pop(bytes) == Status::ok && bytes == message(last));
    assert(reader.pop(bytes) == Status::empty);
    assert(consumer.published.load() == last);
    assert(producer.published.load() == last);
}

void check_threaded_publication() {
    constexpr auto count = 50'000;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    PoseRingCursor producer;
    PoseRingCursor consumer;
    std::array<PoseBytes, 19> slots{};
    PoseRingReader reader(slots, producer, consumer);
    std::jthread worker([&] {
        PoseRingWriter writer(slots, producer, consumer);
        for (std::uint64_t sequence = 1; sequence <= count; ++sequence) {
            const auto bytes = message(sequence);
            auto status = writer.push(bytes);
            while (status == Status::full) {
                assert(std::chrono::steady_clock::now() < deadline);
                std::this_thread::yield();
                status = writer.push(bytes);
            }
            assert(status == Status::ok);
        }
    });
    for (std::uint64_t sequence = 1; sequence <= count; ++sequence) {
        PoseBytes bytes{};
        auto status = reader.pop(bytes);
        while (status == Status::empty) {
            assert(std::chrono::steady_clock::now() < deadline);
            std::this_thread::yield();
            status = reader.pop(bytes);
        }
        assert(status == Status::ok && bytes == message(sequence));
    }
}

void check_process_mappings() {
    const auto page_size = sysconf(_SC_PAGESIZE);
    assert(page_size >= 4096);
    const auto bytes = static_cast<std::size_t>(page_size);
    auto* base = static_cast<std::byte*>(
        mmap(nullptr, bytes * 3, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
    assert(base != MAP_FAILED);
    auto* producer = std::construct_at(reinterpret_cast<PoseRingCursor*>(base));
    auto* consumer = std::construct_at(reinterpret_cast<PoseRingCursor*>(base + bytes));
    auto* slot_array = std::construct_at(reinterpret_cast<std::array<PoseBytes, 2>*>(base + bytes * 2));
    const std::span<PoseBytes> slots(*slot_array);
    PoseRingWriter writer(slots, *producer, *consumer);

    assert(writer.push(message(1)) == Status::ok);
    assert(writer.push(message(2)) == Status::ok);
    const auto pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        assert(mprotect(base, bytes, PROT_READ) == 0);
        assert(mprotect(base + bytes * 2, bytes, PROT_READ) == 0);
        PoseRingReader reader(slots, *producer, *consumer);
        PoseBytes received;
        assert(reader.pop(received) == Status::ok && received == message(1));
        assert(reader.pop(received) == Status::ok && received == message(2));
        assert(reader.pop(received) == Status::empty);
        _exit(0);
    }

    assert(mprotect(base + bytes, bytes, PROT_READ) == 0);
    int status{};
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    assert(consumer->published.load() == 2);
    assert(writer.push(message(3)) == Status::ok);
    assert(munmap(base, bytes * 3) == 0);
}

} // namespace

int main() {
    check_wrap_and_backpressure();
    check_sequence_exhaustion();
    check_threaded_publication();
    check_process_mappings();
}
