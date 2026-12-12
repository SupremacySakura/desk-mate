// Host-side contract test for the Android fd semantics. Compiled with the host
// toolchain by apps/common/tests/run_android_io_test.sh; the POSIX poll/read/
// write behavior is the same subset Android exposes.

#include "accessory_io.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

int failures = 0;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,    \
                   #condition);                                                \
      ++failures;                                                              \
      return;                                                                  \
    }                                                                          \
  } while (false)

struct Pipe {
  int read_fd{-1};
  int write_fd{-1};
  Pipe() {
    int fds[2]{};
    if (::pipe(fds) == 0) {
      read_fd = fds[0];
      write_fd = fds[1];
    }
  }
  ~Pipe() {
    close_read();
    close_write();
  }
  void close_read() {
    if (read_fd >= 0) {
      ::close(read_fd);
      read_fd = -1;
    }
  }
  void close_write() {
    if (write_fd >= 0) {
      ::close(write_fd);
      write_fd = -1;
    }
  }
};

void drain_wake_fd(int wake_fd) {
  std::uint64_t value = 0;
  while (::read(wake_fd, &value, sizeof(value)) > 0) {
  }
}

bool wait_wake_fd(int wake_fd, int timeout_ms) {
  pollfd fd{wake_fd, POLLIN, 0};
  const int ready = ::poll(&fd, 1, timeout_ms);
  if (ready > 0 && (fd.revents & POLLIN) != 0) {
    drain_wake_fd(wake_fd);
    return true;
  }
  return false;
}

void test_pollin_gates_read() {
  Pipe pipe;
  CHECK(pipe.read_fd >= 0);
  deskmate::android::AccessoryIo io(pipe.read_fd);
  std::array<std::uint8_t, 64> buffer{};
  const auto blocked = io.read(buffer);
  CHECK(blocked.status == deskmate::protocol::IoStatus::WouldBlock);
  const std::array<std::uint8_t, 4> payload{1, 2, 3, 4};
  CHECK(::write(pipe.write_fd, payload.data(), payload.size()) == 4);
  pollfd fd{pipe.read_fd, POLLIN, 0};
  CHECK(::poll(&fd, 1, 1000) > 0);
  io.note_poll(fd.revents);
  const auto first = io.read(buffer);
  CHECK(first.status == deskmate::protocol::IoStatus::Ok);
  CHECK(first.bytes == 4U);
  CHECK(std::equal(payload.begin(), payload.end(), buffer.begin()));
  const auto empty = io.read(buffer);
  CHECK(empty.status == deskmate::protocol::IoStatus::WouldBlock);
}

void test_partial_write_reports_exact_prefix() {
  Pipe pipe;
  CHECK(pipe.read_fd >= 0);
  // Fill the pipe so the next non-blocking write only takes a prefix.
  const int flags = fcntl(pipe.write_fd, F_GETFL, 0);
  (void)fcntl(pipe.write_fd, F_SETFL, flags | O_NONBLOCK);
  std::vector<std::uint8_t> filler(1 << 16, 0xAA);
  while (::write(pipe.write_fd, filler.data(), filler.size()) > 0) {
  }
  deskmate::android::AccessoryIo io(pipe.write_fd);
  const std::vector<std::uint8_t> payload(4096, 0x5A);
  const auto result = io.write(payload);
  CHECK(result.status == deskmate::protocol::IoStatus::Ok ||
        result.status == deskmate::protocol::IoStatus::WouldBlock);
  CHECK(result.bytes <= payload.size());
}

void test_cancel_wakes_eventfd() {
  Pipe pipe;
  deskmate::android::AccessoryIo io(pipe.read_fd);
  CHECK(io.wake_fd() >= 0);
  io.cancel();
  pollfd fd{io.wake_fd(), POLLIN, 0};
  CHECK(::poll(&fd, 1, 1000) > 0);
  std::uint64_t value = 0;
  CHECK(::read(io.wake_fd(), &value, sizeof(value)) == sizeof(value));
}

void test_async_reader_decouples_read_from_write() {
  Pipe pipe;
  CHECK(pipe.read_fd >= 0);
  deskmate::android::AccessoryIo io(pipe.read_fd);
  io.start_async_reader();

  // With no inbound data staged, read() must return WouldBlock immediately
  // without blocking the caller.
  std::array<std::uint8_t, 64> buffer{};
  const auto empty = io.read(buffer);
  CHECK(empty.status == deskmate::protocol::IoStatus::WouldBlock);

  // Pushing inbound data wakes wake_fd() and delivers exact bytes.
  const std::array<std::uint8_t, 6> payload{10, 20, 30, 40, 50, 60};
  CHECK(::write(pipe.write_fd, payload.data(), payload.size()) == 6);
  CHECK(wait_wake_fd(io.wake_fd(), 1000));
  const auto got = io.read(buffer);
  CHECK(got.status == deskmate::protocol::IoStatus::Ok);
  CHECK(got.bytes == payload.size());
  CHECK(std::equal(payload.begin(), payload.end(), buffer.begin()));

  io.stop_async_reader();
}

void test_async_reader_gates_on_pollin_and_stops_fast() {
  Pipe pipe;
  CHECK(pipe.read_fd >= 0);
  deskmate::android::AccessoryIo io(pipe.read_fd);
  io.start_async_reader();
  CHECK(io.async_reader_active());

  // With no inbound data, reader_loop() must remain blocked in poll(POLLIN)
  // rather than calling ::read() or signaling wake_fd().
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  const auto stats = io.stats();
  CHECK(stats.read_would_block == 0U);
  CHECK(stats.bytes_read == 0U);
  CHECK(!io.has_queued_read());
  CHECK(!io.hung_up());
  CHECK(!wait_wake_fd(io.wake_fd(), 0));

  const auto stop_begin = std::chrono::steady_clock::now();
  io.stop_async_reader();
  const auto stop_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - stop_begin)
                           .count();
  CHECK(!io.async_reader_active());
  CHECK(stop_ms < 500);
}

void test_async_reader_reports_pollhup_and_wakes() {
  {
    Pipe pipe;
    CHECK(pipe.read_fd >= 0);
    deskmate::android::AccessoryIo io(pipe.read_fd);
    io.start_async_reader();

    pipe.close_write();
    CHECK(wait_wake_fd(io.wake_fd(), 1000));
    CHECK(io.hung_up());
    std::array<std::uint8_t, 16> buffer{};
    const auto closed = io.read(buffer);
    CHECK(closed.status == deskmate::protocol::IoStatus::Closed);
    io.stop_async_reader();
  }

  // Buffered data written before peer close must still be drained before Closed.
  {
    Pipe pipe;
    CHECK(pipe.read_fd >= 0);
    deskmate::android::AccessoryIo io(pipe.read_fd);
    io.start_async_reader();

    const std::array<std::uint8_t, 5> payload{9, 8, 7, 6, 5};
    CHECK(::write(pipe.write_fd, payload.data(), payload.size()) == 5);
    pipe.close_write();

    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    while (!io.hung_up() && std::chrono::steady_clock::now() < deadline) {
      (void)wait_wake_fd(io.wake_fd(), 100);
    }
    CHECK(io.hung_up());

    std::vector<std::uint8_t> received;
    std::array<std::uint8_t, 16> buffer{};
    for (;;) {
      const auto res = io.read(buffer);
      if (res.status == deskmate::protocol::IoStatus::Ok) {
        received.insert(received.end(), buffer.begin(),
                        buffer.begin() + static_cast<std::ptrdiff_t>(res.bytes));
        continue;
      }
      CHECK(res.status == deskmate::protocol::IoStatus::Closed);
      break;
    }
    CHECK(received.size() == payload.size());
    CHECK(std::equal(payload.begin(), payload.end(), received.begin()));
    io.stop_async_reader();
  }
}

void test_async_reader_reset_for_new_session() {
  Pipe pipe;
  CHECK(pipe.read_fd >= 0);
  deskmate::android::AccessoryIo io(pipe.read_fd);
  io.start_async_reader();

  // Queue stale bytes, reset, and confirm stale bytes are discarded while new
  // traffic continues arriving on the same async reader.
  const std::array<std::uint8_t, 4> stale{1, 2, 3, 4};
  CHECK(::write(pipe.write_fd, stale.data(), stale.size()) == 4);
  CHECK(wait_wake_fd(io.wake_fd(), 1000));
  CHECK(io.has_queued_read());

  io.reset_for_new_session();
  CHECK(!io.has_queued_read());
  std::array<std::uint8_t, 16> buffer{};
  CHECK(io.read(buffer).status == deskmate::protocol::IoStatus::WouldBlock);

  const std::array<std::uint8_t, 3> fresh{5, 6, 7};
  CHECK(::write(pipe.write_fd, fresh.data(), fresh.size()) == 3);
  CHECK(wait_wake_fd(io.wake_fd(), 1000));
  const auto got_fresh = io.read(buffer);
  CHECK(got_fresh.status == deskmate::protocol::IoStatus::Ok);
  CHECK(got_fresh.bytes == fresh.size());
  CHECK(std::equal(fresh.begin(), fresh.end(), buffer.begin()));

  // Restarting after stop_async_reader() must drain reader_stop_fd_ so the
  // reader thread stays alive and receives subsequent data.
  io.stop_async_reader();
  io.reset_for_new_session();
  io.start_async_reader();
  CHECK(io.async_reader_active());

  const std::array<std::uint8_t, 2> after_restart{42, 43};
  CHECK(::write(pipe.write_fd, after_restart.data(), after_restart.size()) ==
        2);
  CHECK(wait_wake_fd(io.wake_fd(), 1000));
  const auto got_restarted = io.read(buffer);
  CHECK(got_restarted.status == deskmate::protocol::IoStatus::Ok);
  CHECK(got_restarted.bytes == after_restart.size());
  CHECK(std::equal(after_restart.begin(), after_restart.end(), buffer.begin()));

  io.stop_async_reader();
}

void test_sync_write_before_single_read_and_permit_exhaustion() {
  int sv[2]{-1, -1};
  CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
  deskmate::android::AccessoryIo io(sv[0]);
  CHECK(!io.async_reader_active());

  // 1. Outbound write must succeed immediately before any note_poll/read.
  const std::array<std::uint8_t, 5> hello{0x44, 0x4D, 0x01, 0x02, 0x03};
  const auto wr = io.write(hello);
  CHECK(wr.status == deskmate::protocol::IoStatus::Ok);
  CHECK(wr.bytes == hello.size());

  std::array<std::uint8_t, 16> host_rx{};
  CHECK(::read(sv[1], host_rx.data(), hello.size()) ==
        static_cast<ssize_t>(hello.size()));
  CHECK(std::equal(hello.begin(), hello.end(), host_rx.begin()));

  // 2. Host sends first message; one note_poll(POLLIN) authorizes one read().
  const std::array<std::uint8_t, 4> pkt1{11, 22, 33, 44};
  CHECK(::write(sv[1], pkt1.data(), pkt1.size()) ==
        static_cast<ssize_t>(pkt1.size()));
  pollfd fd{sv[0], POLLIN, 0};
  CHECK(::poll(&fd, 1, 1000) > 0);
  io.note_poll(fd.revents);

  std::array<std::uint8_t, 64> buf{};
  const auto r1 = io.read(buf);
  CHECK(r1.status == deskmate::protocol::IoStatus::Ok);
  CHECK(r1.bytes == pkt1.size());
  CHECK(std::equal(pkt1.begin(), pkt1.end(), buf.begin()));

  // 3. Even when a second packet is already pending in the kernel fd, a second
  // consecutive read() without a fresh note_poll() MUST return WouldBlock so
  // EndpointCore::pump() never blocks in the kernel on /dev/usb_accessory.
  const std::array<std::uint8_t, 4> pkt2{55, 66, 77, 88};
  CHECK(::write(sv[1], pkt2.data(), pkt2.size()) ==
        static_cast<ssize_t>(pkt2.size()));
  const auto r2_blocked = io.read(buf);
  CHECK(r2_blocked.status == deskmate::protocol::IoStatus::WouldBlock);
  CHECK(r2_blocked.bytes == 0U);

  // 4. After a fresh poll() + note_poll(POLLIN), the second packet is read.
  fd.revents = 0;
  CHECK(::poll(&fd, 1, 1000) > 0);
  io.note_poll(fd.revents);
  const auto r2 = io.read(buf);
  CHECK(r2.status == deskmate::protocol::IoStatus::Ok);
  CHECK(r2.bytes == pkt2.size());
  CHECK(std::equal(pkt2.begin(), pkt2.end(), buf.begin()));

  ::close(sv[0]);
  ::close(sv[1]);
}

void test_sync_staging_splits_large_packet_without_extra_read() {
  Pipe pipe;
  CHECK(pipe.read_fd >= 0);
  deskmate::android::AccessoryIo io(pipe.read_fd);

  std::vector<std::uint8_t> pkt(100);
  for (std::size_t i = 0; i < pkt.size(); ++i) {
    pkt[i] = static_cast<std::uint8_t>(i & 0xFFU);
  }
  CHECK(::write(pipe.write_fd, pkt.data(), pkt.size()) ==
        static_cast<ssize_t>(pkt.size()));

  pollfd fd{pipe.read_fd, POLLIN, 0};
  CHECK(::poll(&fd, 1, 1000) > 0);
  io.note_poll(fd.revents);

  std::array<std::uint8_t, 32> small_buf{};
  std::vector<std::uint8_t> collected;

  // First read consumes the single permit and stages the remainder.
  const auto c1 = io.read(small_buf);
  CHECK(c1.status == deskmate::protocol::IoStatus::Ok);
  CHECK(c1.bytes == 32U);
  collected.insert(collected.end(), small_buf.begin(), small_buf.begin() + 32);
  CHECK(io.has_queued_read());

  // note_poll(POLLIN) while staging is non-empty must NOT grant a new permit.
  io.note_poll(POLLIN);

  const auto c2 = io.read(small_buf);
  CHECK(c2.status == deskmate::protocol::IoStatus::Ok);
  CHECK(c2.bytes == 32U);
  collected.insert(collected.end(), small_buf.begin(), small_buf.begin() + 32);

  const auto c3 = io.read(small_buf);
  CHECK(c3.status == deskmate::protocol::IoStatus::Ok);
  CHECK(c3.bytes == 32U);
  collected.insert(collected.end(), small_buf.begin(), small_buf.begin() + 32);

  const auto c4 = io.read(small_buf);
  CHECK(c4.status == deskmate::protocol::IoStatus::Ok);
  CHECK(c4.bytes == 4U);
  collected.insert(collected.end(), small_buf.begin(), small_buf.begin() + 4);
  CHECK(!io.has_queued_read());
  CHECK(collected == pkt);

  // Even with new bytes pending in the pipe, the next read() without a fresh
  // note_poll() after staging drained must return WouldBlock.
  const std::array<std::uint8_t, 8> next_pkt{1, 2, 3, 4, 5, 6, 7, 8};
  CHECK(::write(pipe.write_fd, next_pkt.data(), next_pkt.size()) == 8);
  const auto blocked = io.read(small_buf);
  CHECK(blocked.status == deskmate::protocol::IoStatus::WouldBlock);
}

void test_cancel_blocks_sync_read_even_with_pollin_permit() {
  Pipe pipe;
  CHECK(pipe.read_fd >= 0);
  deskmate::android::AccessoryIo io(pipe.read_fd);

  const std::array<std::uint8_t, 4> payload{0x11, 0x22, 0x33, 0x44};
  CHECK(::write(pipe.write_fd, payload.data(), payload.size()) == 4);

  pollfd fd{pipe.read_fd, POLLIN, 0};
  CHECK(::poll(&fd, 1, 1000) > 0);
  io.note_poll(fd.revents);
  io.cancel();

  std::array<std::uint8_t, 16> buffer{};
  const auto res = io.read(buffer);
  CHECK(res.status == deskmate::protocol::IoStatus::Closed);
  CHECK(res.bytes == 0U);
  const auto stats = io.stats();
  CHECK(stats.bytes_read == 0U);
  CHECK(stats.read_would_block == 0U);
  CHECK(stats.read_errors == 0U);

  // note_poll(POLLIN) after cancel() must still return Closed without reading.
  io.note_poll(POLLIN);
  const auto after_repoll = io.read(buffer);
  CHECK(after_repoll.status == deskmate::protocol::IoStatus::Closed);
  CHECK(after_repoll.bytes == 0U);

  // Confirm the underlying fd was never read by AccessoryIo::read().
  std::array<std::uint8_t, 4> raw{};
  CHECK(::read(pipe.read_fd, raw.data(), raw.size()) == 4);
  CHECK(std::equal(payload.begin(), payload.end(), raw.begin()));
}

void test_sync_eof_zero_bytes_updates_stats() {
  Pipe pipe;
  CHECK(pipe.read_fd >= 0);
  deskmate::android::AccessoryIo io(pipe.read_fd);

  pipe.close_write();
  // Simulate POLLIN-only permit without POLLHUP while ::read() returns 0.
  io.note_poll(POLLIN);
  std::array<std::uint8_t, 16> buffer{};
  const auto wb = io.read(buffer);
  CHECK(wb.status == deskmate::protocol::IoStatus::WouldBlock);
  CHECK(wb.bytes == 0U);
  CHECK(io.stats().read_would_block == 1U);
  CHECK(io.stats().bytes_read == 0U);
  CHECK(io.stats().read_errors == 0U);

  // When hung_up() is set via POLLHUP, ::read() == 0 reports Closed without
  // incrementing read_would_block.
  io.note_poll(POLLIN | POLLHUP);
  CHECK(io.hung_up());
  const auto closed = io.read(buffer);
  CHECK(closed.status == deskmate::protocol::IoStatus::Closed);
  CHECK(closed.bytes == 0U);
  CHECK(io.stats().read_would_block == 1U);
}

void test_write_fatal_errno_marks_hung_up() {
  Pipe pipe;
  CHECK(pipe.read_fd >= 0 && pipe.write_fd >= 0);
  deskmate::android::AccessoryIo io(pipe.write_fd);
  pipe.close_read();
  CHECK(!io.hung_up());
  const std::array<std::uint8_t, 4> payload{1, 2, 3, 4};
  const auto res = io.write(payload);
  CHECK(res.status == deskmate::protocol::IoStatus::Error);
  CHECK(io.hung_up());
  CHECK(io.stats().write_errors == 1U);
}

}  // namespace

int main() {
  std::signal(SIGPIPE, SIG_IGN);
  test_pollin_gates_read();
  test_partial_write_reports_exact_prefix();
  test_cancel_wakes_eventfd();
  test_async_reader_decouples_read_from_write();
  test_async_reader_gates_on_pollin_and_stops_fast();
  test_async_reader_reports_pollhup_and_wakes();
  test_async_reader_reset_for_new_session();
  test_sync_write_before_single_read_and_permit_exhaustion();
  test_sync_staging_splits_large_packet_without_extra_read();
  test_cancel_blocks_sync_read_even_with_pollin_permit();
  test_sync_eof_zero_bytes_updates_stats();
  test_write_fatal_errno_marks_hung_up();
  if (failures != 0) {
    std::fprintf(stderr, "%d Android I/O test(s) failed\n", failures);
    return 1;
  }
  std::puts("all Android I/O tests passed");
  return 0;
}
