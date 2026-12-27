#pragma once

#include "deskmate_cabi.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>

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
  ~SurfaceLease() { release(); }
  SurfaceLease(const SurfaceLease&) = delete;
  SurfaceLease& operator=(const SurfaceLease&) = delete;
  SurfaceLease(SurfaceLease&& other) noexcept
      : handle_(std::exchange(other.handle_, nullptr)) {}
  SurfaceLease& operator=(SurfaceLease&& other) noexcept {
    if (this != &other) {
      release();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  void release() noexcept {
    if (handle_ != nullptr) {
      dm_surface_lease_release(handle_);
      dm_surface_lease_free(handle_);
      handle_ = nullptr;
    }
  }
  [[nodiscard]] bool holds_reference() const noexcept {
    return handle_ != nullptr && dm_surface_lease_holds_reference(handle_);
  }
  [[nodiscard]] bool can_render() const noexcept {
    return handle_ != nullptr && dm_surface_lease_can_render(handle_);
  }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return handle_ != nullptr ? dm_surface_lease_generation(handle_) : 0;
  }

 private:
  friend class SurfaceOwner;
  explicit SurfaceLease(DmSurfaceLease* handle) noexcept : handle_(handle) {}
  DmSurfaceLease* handle_{nullptr};
};

class SurfaceOwner {
 public:
  explicit SurfaceOwner(SurfaceReferenceOps* reference_ops = nullptr)
      : raw_ops_(reference_ops), handle_(make_handle(reference_ops)) {}
  explicit SurfaceOwner(std::shared_ptr<SurfaceReferenceOps> reference_ops)
      : owned_ops_(std::move(reference_ops)),
        raw_ops_(owned_ops_.get()),
        handle_(make_handle(raw_ops_)) {}
  ~SurfaceOwner() {
    if (handle_ != nullptr) {
      dm_surface_owner_free(handle_);
    }
  }
  SurfaceOwner(const SurfaceOwner&) = delete;
  SurfaceOwner& operator=(const SurfaceOwner&) = delete;

  [[nodiscard]] std::uint64_t attach() {
    return dm_surface_owner_attach(handle_);
  }
  void invalidate() noexcept { dm_surface_owner_invalidate(handle_); }
  [[nodiscard]] bool available() const noexcept {
    return dm_surface_owner_available(handle_);
  }
  [[nodiscard]] std::uint64_t generation() const noexcept {
    return dm_surface_owner_generation(handle_);
  }
  [[nodiscard]] std::size_t reference_count() const noexcept {
    return dm_surface_owner_reference_count(handle_);
  }
  [[nodiscard]] std::optional<SurfaceLease> acquire() {
    DmSurfaceLease* lease = dm_surface_owner_acquire(handle_);
    if (lease == nullptr) {
      return std::nullopt;
    }
    return SurfaceLease(lease);
  }
  [[nodiscard]] bool can_render(std::uint64_t generation) const noexcept {
    return dm_surface_owner_can_render(handle_, generation);
  }

  [[nodiscard]] const DmSurfaceOwner* cabi_handle() const noexcept {
    return handle_;
  }

 private:
  static DmSurfaceOwner* make_handle(SurfaceReferenceOps* ops) {
    DmSurfaceRefOpsVTable vt{};
    if (ops != nullptr) {
      vt.ctx = ops;
      vt.add_reference = [](void* ctx) {
        static_cast<SurfaceReferenceOps*>(ctx)->add_reference();
      };
      vt.remove_reference = [](void* ctx) {
        static_cast<SurfaceReferenceOps*>(ctx)->remove_reference();
      };
    }
    return dm_surface_owner_new(vt);
  }

  std::shared_ptr<SurfaceReferenceOps> owned_ops_;
  SurfaceReferenceOps* raw_ops_{nullptr};
  DmSurfaceOwner* handle_{nullptr};
};

class BorrowedAccessoryFd {
 public:
  explicit BorrowedAccessoryFd(int descriptor) noexcept
      : descriptor_(descriptor) {}
  ~BorrowedAccessoryFd() = default;
  BorrowedAccessoryFd(const BorrowedAccessoryFd&) = delete;
  BorrowedAccessoryFd& operator=(const BorrowedAccessoryFd&) = delete;
  BorrowedAccessoryFd(BorrowedAccessoryFd&& other) noexcept
      : descriptor_(std::exchange(other.descriptor_, -1)) {}
  BorrowedAccessoryFd& operator=(BorrowedAccessoryFd&& other) noexcept {
    if (this != &other) {
      descriptor_ = std::exchange(other.descriptor_, -1);
    }
    return *this;
  }

  void invalidate() noexcept { descriptor_ = -1; }
  [[nodiscard]] int borrow_fd() const noexcept { return descriptor_; }
  [[nodiscard]] bool valid() const noexcept { return descriptor_ >= 0; }

 private:
  int descriptor_{-1};
};

}  // namespace deskmate::protocol
