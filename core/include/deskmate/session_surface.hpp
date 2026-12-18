#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace deskmate::protocol {

class SurfaceReferenceOps {
 public:
  SurfaceReferenceOps() = default;
  SurfaceReferenceOps(const SurfaceReferenceOps&) = delete;
  SurfaceReferenceOps& operator=(const SurfaceReferenceOps&) = delete;
  virtual ~SurfaceReferenceOps() = default;

  virtual void add_reference() = 0;
  virtual void remove_reference() = 0;
};

class SurfaceOwner;

class SurfaceLease {
 public:
  SurfaceLease() = default;
  ~SurfaceLease();
  SurfaceLease(const SurfaceLease&) = delete;
  SurfaceLease& operator=(const SurfaceLease&) = delete;
  SurfaceLease(SurfaceLease&& other) noexcept;
  SurfaceLease& operator=(SurfaceLease&& other) noexcept;

  void release() noexcept;
  [[nodiscard]] bool holds_reference() const noexcept;
  [[nodiscard]] bool can_render() const noexcept;
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return generation_;
  }

 private:
  friend class SurfaceOwner;
  struct State;
  SurfaceLease(std::shared_ptr<State> state, std::uint64_t generation);

  std::shared_ptr<State> state_;
  std::uint64_t generation_{};
  bool released_{true};
};

class SurfaceOwner {
 public:
  explicit SurfaceOwner(SurfaceReferenceOps* reference_ops = nullptr);
  explicit SurfaceOwner(std::shared_ptr<SurfaceReferenceOps> reference_ops);
  ~SurfaceOwner();
  SurfaceOwner(const SurfaceOwner&) = delete;
  SurfaceOwner& operator=(const SurfaceOwner&) = delete;

  [[nodiscard]] std::uint64_t attach();
  void invalidate() noexcept;
  [[nodiscard]] bool available() const noexcept;
  [[nodiscard]] std::uint64_t generation() const noexcept;
  [[nodiscard]] std::size_t reference_count() const noexcept;
  [[nodiscard]] std::optional<SurfaceLease> acquire();
  [[nodiscard]] bool can_render(std::uint64_t generation) const noexcept;

 private:
  struct State;
  std::shared_ptr<State> state_;
};

// ArkTS owns the USBAccessoryHandle; C++ only borrows the descriptor for the
// lifetime of a session and must never close it (ADR 0004). This type therefore
// has no close path: it can be invalidated but never releases the descriptor.
class BorrowedAccessoryFd {
 public:
  explicit BorrowedAccessoryFd(int descriptor) noexcept;
  ~BorrowedAccessoryFd() = default;
  BorrowedAccessoryFd(const BorrowedAccessoryFd&) = delete;
  BorrowedAccessoryFd& operator=(const BorrowedAccessoryFd&) = delete;
  BorrowedAccessoryFd(BorrowedAccessoryFd&& other) noexcept;
  BorrowedAccessoryFd& operator=(BorrowedAccessoryFd&& other) noexcept;

  // Stops lending the descriptor without closing it; the owner is untouched.
  void invalidate() noexcept;
  [[nodiscard]] int borrow_fd() const noexcept { return descriptor_; }
  [[nodiscard]] bool valid() const noexcept { return descriptor_ >= 0; }

 private:
  int descriptor_{-1};
};

}  // namespace deskmate::protocol
