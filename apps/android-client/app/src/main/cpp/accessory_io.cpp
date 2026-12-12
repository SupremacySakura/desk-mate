#include "accessory_io.hpp"

#include <android/log.h>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <utility>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#if defined(__ANDROID__)
#include <pthread.h>
#include <sys/resource.h>
#endif

#if defined(__ANDROID__) || defined(__linux__)
#include <sys/eventfd.h>
#define DESKMATE_HAS_EVENTFD 1
#else
#define DESKMATE_HAS_EVENTFD 0
#endif

#define LOG_TAG "DeskMateAccessory"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace deskmate::android {
namespace {

constexpr std::size_t kMinReadSize = 1024;
constexpr std::size_t kMaxRxBufferedBytes = 4U * 1024U * 1024U;
constexpr int kReaderPollTimeoutMs = 50;

void close_fd(int& fd) {
  if (fd >= 0) {
    ::close(fd);
    fd = -1;
  }
}

void write_signal_fd(int fd) {
  if (fd >= 0) {
    const std::uint64_t value = 1;
    const ssize_t written = ::write(fd, &value, sizeof(value));
    (void)written;
  }
}

#if !DESKMATE_HAS_EVENTFD
void create_signal_pipe(int& read_fd, int& write_fd) {
  int fds[2]{-1, -1};
  if (::pipe(fds) == 0) {
    for (int& fd : fds) {
      const int flags = fcntl(fd, F_GETFL, 0);
      if (flags >= 0) {
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
      }
      (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    }
    read_fd = fds[0];
    write_fd = fds[1];
  }
}
#endif

}  // namespace

AccessoryIo::AccessoryIo(int descriptor) : descriptor_(descriptor) {
  if (descriptor_ >= 0) {
    const int flags = fcntl(descriptor_, F_GETFL, 0);
    if (flags >= 0) {
      (void)fcntl(descriptor_, F_SETFL, flags | O_NONBLOCK);
    }
  }
#if DESKMATE_HAS_EVENTFD
  wake_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  reader_stop_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
#else
  create_signal_pipe(wake_fd_, wake_write_fd_);
  create_signal_pipe(reader_stop_fd_, reader_stop_write_fd_);
#endif
  staging_.resize(read_size_.load(std::memory_order_relaxed));
}

AccessoryIo::~AccessoryIo() {
  stop_async_reader();
  close_fd(wake_fd_);
  close_fd(wake_write_fd_);
  close_fd(reader_stop_fd_);
  close_fd(reader_stop_write_fd_);
}

void AccessoryIo::start_async_reader() {
  if (descriptor_ < 0 || async_reader_.load(std::memory_order_acquire)) {
    return;
  }
  if (reader_thread_.joinable()) {
    reader_thread_.join();
  }
  drain_reader_stop();
  stop_reader_.store(false, std::memory_order_release);
  reader_exited_.store(false, std::memory_order_release);
  async_reader_.store(true, std::memory_order_release);
  reader_thread_ = std::thread([this] { reader_loop(); });
}

void AccessoryIo::stop_async_reader() {
  stop_reader_.store(true, std::memory_order_release);
  cancelled_.store(true, std::memory_order_release);
  signal_reader_stop();
  rx_cv_.notify_all();
  if (reader_thread_.joinable()) {
    reader_thread_.join();
  }
  async_reader_.store(false, std::memory_order_release);
}

void AccessoryIo::signal_reader_stop() {
#if DESKMATE_HAS_EVENTFD
  write_signal_fd(reader_stop_fd_);
#else
  write_signal_fd(reader_stop_write_fd_);
#endif
}

void AccessoryIo::drain_reader_stop() {
  if (reader_stop_fd_ < 0) {
    return;
  }
#if DESKMATE_HAS_EVENTFD
  std::uint64_t value = 0;
  while (::read(reader_stop_fd_, &value, sizeof(value)) > 0) {
  }
#else
  std::uint8_t scratch[64];
  while (::read(reader_stop_fd_, scratch, sizeof(scratch)) > 0) {
  }
#endif
}

bool AccessoryIo::has_queued_read() const {
  if (!async_reader_.load(std::memory_order_acquire)) {
    std::lock_guard lock(mutex_);
    return staged_offset_ < staged_length_;
  }
  std::lock_guard lock(rx_mutex_);
  return !rx_queue_.empty();
}

void AccessoryIo::reset_for_new_session() noexcept {
  cancelled_.store(false, std::memory_order_release);
  read_permits_.store(0, std::memory_order_release);
  {
    std::lock_guard lock(mutex_);
    staged_offset_ = 0;
    staged_length_ = 0;
  }
  {
    std::lock_guard lock(rx_mutex_);
    rx_queue_.clear();
    rx_head_offset_ = 0;
    rx_buffered_bytes_ = 0;
    rx_fatal_error_ = false;
  }
  rx_cv_.notify_all();
  if (async_reader_.load(std::memory_order_acquire) &&
      reader_exited_.load(std::memory_order_acquire) &&
      !stop_reader_.load(std::memory_order_acquire) &&
      !hung_up_.load(std::memory_order_acquire) && descriptor_ >= 0) {
    if (reader_thread_.joinable()) {
      reader_thread_.join();
    }
    drain_reader_stop();
    reader_exited_.store(false, std::memory_order_release);
    reader_thread_ = std::thread([this] { reader_loop(); });
  }
}

void AccessoryIo::wake() {
#if DESKMATE_HAS_EVENTFD
  write_signal_fd(wake_fd_);
#else
  write_signal_fd(wake_write_fd_);
#endif
}

void AccessoryIo::cancel() {
  cancelled_.store(true, std::memory_order_release);
  rx_cv_.notify_all();
  wake();
}

void AccessoryIo::note_poll(int revents) {
  // POLLIN authorizes exactly one message read in synchronous mode when no
  // staged bytes remain.
  if (!async_reader_.load(std::memory_order_acquire) &&
      (revents & POLLIN) != 0) {
    std::lock_guard lock(mutex_);
    if (staged_offset_ == staged_length_) {
      read_permits_.store(1, std::memory_order_release);
    }
  }
  if ((revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
    hung_up_.store(true, std::memory_order_release);
  }
}

void AccessoryIo::reader_loop() {
#if defined(__ANDROID__)
  (void)pthread_setname_np(pthread_self(), "dm-usb-reader");
  (void)setpriority(PRIO_PROCESS, 0, -8);
#endif
  std::vector<std::uint8_t> buffer(read_size_.load(std::memory_order_relaxed));

  while (!stop_reader_.load(std::memory_order_acquire)) {
    {
      std::unique_lock lock(rx_mutex_);
      rx_cv_.wait(lock, [this] {
        return stop_reader_.load(std::memory_order_acquire) ||
               rx_buffered_bytes_ < kMaxRxBufferedBytes;
      });
      if (stop_reader_.load(std::memory_order_acquire)) {
        break;
      }
    }

    const std::size_t attempt = read_size_.load(std::memory_order_relaxed);
    if (buffer.size() != attempt) {
      buffer.resize(attempt);
    }

    // HarmonyOS f_accessory (also used by Huawei ZhuoYiTong) blocks inside
    // read() when no data is pending, even with O_NONBLOCK. Gate every read()
    // on poll(POLLIN) and include reader_stop_fd_ so stop_async_reader() wakes
    // immediately without waiting on a blocked read().
    pollfd fds[2] = {
        {descriptor_, POLLIN, 0},
        {reader_stop_fd_, POLLIN, 0},
    };
    const nfds_t nfds = reader_stop_fd_ >= 0 ? 2 : 1;
    const int pr = ::poll(fds, nfds, kReaderPollTimeoutMs);
    if (stop_reader_.load(std::memory_order_acquire) ||
        (nfds == 2 && (fds[1].revents & POLLIN) != 0)) {
      drain_reader_stop();
      break;
    }
    if (pr < 0) {
      if (errno == EINTR) {
        continue;
      }
      const int error = errno;
      read_errors_.fetch_add(1, std::memory_order_relaxed);
      LOGE("async poll failed errno=%d (%s)", error, std::strerror(error));
      {
        std::lock_guard lock(rx_mutex_);
        rx_fatal_error_ = true;
      }
      reader_exited_.store(true, std::memory_order_release);
      wake();
      break;
    }
    if (pr == 0) {
      continue;
    }
    if ((fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0 &&
        (fds[0].revents & POLLIN) == 0) {
      hung_up_.store(true, std::memory_order_release);
      reader_exited_.store(true, std::memory_order_release);
      wake();
      break;
    }
    if ((fds[0].revents & POLLIN) == 0) {
      continue;
    }

    const ssize_t bytes = ::read(descriptor_, buffer.data(), attempt);
    if (bytes > 0) {
      const auto count = static_cast<std::size_t>(bytes);
      bytes_read_.fetch_add(count, std::memory_order_relaxed);
      std::vector<std::uint8_t> chunk(buffer.data(), buffer.data() + count);
      {
        std::lock_guard lock(rx_mutex_);
        rx_buffered_bytes_ += count;
        rx_queue_.push_back(std::move(chunk));
      }
      wake();
      continue;
    }

    if (bytes == 0) {
      if ((fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) != 0) {
        hung_up_.store(true, std::memory_order_release);
        reader_exited_.store(true, std::memory_order_release);
        wake();
        break;
      }
      continue;
    }

    const int error = errno;
    if (error == EAGAIN || error == EWOULDBLOCK) {
      read_would_block_.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    if (error == EINTR) {
      if (stop_reader_.load(std::memory_order_acquire) ||
          cancelled_.load(std::memory_order_acquire)) {
        break;
      }
      continue;
    }
    if (error == EINVAL &&
        read_size_.load(std::memory_order_relaxed) > kMinReadSize) {
      const std::size_t next = std::max(
          kMinReadSize, read_size_.load(std::memory_order_relaxed) / 2U);
      read_size_.store(next, std::memory_order_release);
      continue;
    }
    if (error == EIO || error == ENODEV || error == EPIPE || error == EBADF) {
      hung_up_.store(true, std::memory_order_release);
    }
    read_errors_.fetch_add(1, std::memory_order_relaxed);
    LOGE("async read failed errno=%d (%s)", error, std::strerror(error));
    {
      std::lock_guard lock(rx_mutex_);
      rx_fatal_error_ = true;
    }
    reader_exited_.store(true, std::memory_order_release);
    wake();
    break;
  }
  reader_exited_.store(true, std::memory_order_release);
}

deskmate::protocol::IoResult AccessoryIo::read(
    std::span<std::uint8_t> destination) {
  if (descriptor_ < 0 || destination.empty()) {
    return {descriptor_ < 0 ? deskmate::protocol::IoStatus::Closed
                            : deskmate::protocol::IoStatus::WouldBlock,
            0};
  }
  if (async_reader_.load(std::memory_order_acquire)) {
    std::size_t copied = 0;
    bool notify_reader = false;
    bool fatal = false;
    bool hung = false;
    {
      std::lock_guard lock(rx_mutex_);
      while (copied < destination.size() && !rx_queue_.empty()) {
        auto& front = rx_queue_.front();
        const std::size_t avail = front.size() - rx_head_offset_;
        const std::size_t take = std::min(destination.size() - copied, avail);
        std::memcpy(destination.data() + copied,
                    front.data() + rx_head_offset_, take);
        copied += take;
        rx_head_offset_ += take;
        rx_buffered_bytes_ -= take;
        if (rx_head_offset_ >= front.size()) {
          rx_queue_.pop_front();
          rx_head_offset_ = 0;
        }
      }
      notify_reader = copied > 0 && rx_buffered_bytes_ < kMaxRxBufferedBytes;
      if (copied == 0) {
        fatal = rx_fatal_error_;
        hung = hung_up_.load(std::memory_order_acquire);
      }
    }
    if (notify_reader) {
      rx_cv_.notify_one();
    }
    if (copied > 0) {
      return {deskmate::protocol::IoStatus::Ok, copied};
    }
    if (fatal || hung) {
      return {hung ? deskmate::protocol::IoStatus::Closed
                   : deskmate::protocol::IoStatus::Error,
              0};
    }
    read_would_block_.fetch_add(1, std::memory_order_relaxed);
    return {deskmate::protocol::IoStatus::WouldBlock, 0};
  }

  if (cancelled_.load(std::memory_order_acquire)) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  {
    std::lock_guard lock(mutex_);
    if (staged_offset_ < staged_length_) {
      const std::size_t take =
          std::min(destination.size(), staged_length_ - staged_offset_);
      std::memcpy(destination.data(), staging_.data() + staged_offset_, take);
      staged_offset_ += take;
      if (staged_offset_ == staged_length_) {
        staged_offset_ = 0;
        staged_length_ = 0;
      }
      return {deskmate::protocol::IoStatus::Ok, take};
    }
  }
  if (read_permits_.load(std::memory_order_acquire) <= 0) {
    if (hung_up_.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    read_would_block_.fetch_add(1, std::memory_order_relaxed);
    return {deskmate::protocol::IoStatus::WouldBlock, 0};
  }
  read_permits_.fetch_sub(1, std::memory_order_acq_rel);

  for (;;) {
    if (cancelled_.load(std::memory_order_acquire)) {
      return {deskmate::protocol::IoStatus::Closed, 0};
    }
    const std::size_t attempt = read_size_.load(std::memory_order_relaxed);
    const bool direct = destination.size() >= attempt;
    if (!direct) {
      std::lock_guard lock(mutex_);
      if (staging_.size() != attempt) {
        staging_.resize(attempt);
      }
    }
    std::uint8_t* target = direct ? destination.data() : staging_.data();
    const ssize_t bytes = ::read(descriptor_, target, attempt);
    if (bytes > 0) {
      bytes_read_.fetch_add(static_cast<std::uint64_t>(bytes),
                            std::memory_order_relaxed);
      if (direct) {
        return {deskmate::protocol::IoStatus::Ok,
                static_cast<std::size_t>(bytes)};
      }
      std::lock_guard lock(mutex_);
      staged_length_ = static_cast<std::size_t>(bytes);
      const std::size_t take =
          std::min(staged_length_, destination.size());
      std::memcpy(destination.data(), staging_.data(), take);
      staged_offset_ = take;
      if (staged_offset_ == staged_length_) {
        staged_offset_ = 0;
        staged_length_ = 0;
      }
      return {deskmate::protocol::IoStatus::Ok, take};
    }
    if (bytes == 0) {
      if (hung_up_.load(std::memory_order_acquire)) {
        return {deskmate::protocol::IoStatus::Closed, 0};
      }
      read_would_block_.fetch_add(1, std::memory_order_relaxed);
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    const int error = errno;
    if (error == EAGAIN || error == EWOULDBLOCK) {
      read_would_block_.fetch_add(1, std::memory_order_relaxed);
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    if (error == EINTR) {
      if (cancelled_.load(std::memory_order_acquire)) {
        return {deskmate::protocol::IoStatus::Closed, 0};
      }
      continue;
    }
    if (error == EINVAL && read_size_.load(std::memory_order_relaxed) > kMinReadSize) {
      const std::size_t next =
          std::max(kMinReadSize, read_size_.load(std::memory_order_relaxed) / 2U);
      read_size_.store(next, std::memory_order_release);
      std::lock_guard lock(mutex_);
      if (staging_.size() != next) {
        staging_.resize(next);
      }
      continue;
    }
    if (error == EIO || error == ENODEV || error == EPIPE) {
      hung_up_.store(true, std::memory_order_release);
    }
    read_errors_.fetch_add(1, std::memory_order_relaxed);
    LOGE("read failed errno=%d (%s)", error, std::strerror(error));
    return {deskmate::protocol::IoStatus::Error, 0};
  }
}

deskmate::protocol::IoResult AccessoryIo::write(
    std::span<const std::uint8_t> source) {
  if (descriptor_ < 0) {
    return {deskmate::protocol::IoStatus::Closed, 0};
  }
  if (source.empty()) {
    return {deskmate::protocol::IoStatus::Ok, 0};
  }
  const ssize_t bytes = ::write(descriptor_, source.data(), source.size());
  if (bytes > 0) {
    bytes_written_.fetch_add(static_cast<std::uint64_t>(bytes),
                             std::memory_order_relaxed);
    if (static_cast<std::size_t>(bytes) < source.size()) {
      partial_writes_.fetch_add(1, std::memory_order_relaxed);
    }
    return {deskmate::protocol::IoStatus::Ok, static_cast<std::size_t>(bytes)};
  }
  if (bytes < 0) {
    const int error = errno;
    if (error == EAGAIN || error == EWOULDBLOCK || error == EINTR) {
      write_would_block_.fetch_add(1, std::memory_order_relaxed);
      return {deskmate::protocol::IoStatus::WouldBlock, 0};
    }
    if (error == EIO || error == ENODEV || error == EPIPE || error == EBADF) {
      hung_up_.store(true, std::memory_order_release);
    }
    write_errors_.fetch_add(1, std::memory_order_relaxed);
    LOGE("write failed errno=%d (%s)", error, std::strerror(error));
    return {deskmate::protocol::IoStatus::Error, 0};
  }
  return {deskmate::protocol::IoStatus::WouldBlock, 0};
}

AccessoryIo::Stats AccessoryIo::stats() const {
  Stats copy;
  copy.bytes_read = bytes_read_.load(std::memory_order_relaxed);
  copy.bytes_written = bytes_written_.load(std::memory_order_relaxed);
  copy.read_errors = read_errors_.load(std::memory_order_relaxed);
  copy.write_errors = write_errors_.load(std::memory_order_relaxed);
  copy.read_would_block = read_would_block_.load(std::memory_order_relaxed);
  copy.write_would_block = write_would_block_.load(std::memory_order_relaxed);
  copy.partial_writes = partial_writes_.load(std::memory_order_relaxed);
  copy.read_buffer_bytes = read_size_.load(std::memory_order_relaxed);
  return copy;
}

}  // namespace deskmate::android
