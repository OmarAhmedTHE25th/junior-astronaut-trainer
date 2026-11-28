#include "jamt/flight_recorder.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace jamt {

FlightRecorder::FlightRecorder(std::string path, std::size_t slab_bytes)
    : path_(std::move(path)),
      slab_bytes_((slab_bytes / sizeof(AstronautTelemetryFrame)) * sizeof(AstronautTelemetryFrame)) {}

FlightRecorder::~FlightRecorder() {
    close();
}

bool FlightRecorder::open() {
    if (mapped_ != nullptr) return true;
    if (slab_bytes_ < sizeof(AstronautTelemetryFrame)) return false;

    fd_ = ::open(path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd_ < 0) return false;

#ifdef __linux__
    // Pre-allocate 64 MB sparse/contiguous extent; fall back to ftruncate if FS lacks fallocate
    if (::posix_fallocate(fd_, 0, static_cast<off_t>(slab_bytes_)) != 0) {
        if (::ftruncate(fd_, static_cast<off_t>(slab_bytes_)) != 0) {
            ::close(fd_);
            fd_ = -1;
            return false;
        }
    }
#else
    if (::ftruncate(fd_, static_cast<off_t>(slab_bytes_)) != 0) {
        ::close(fd_);
        fd_ = -1;
        return false;
    }
#endif

    void* ptr = ::mmap(nullptr, slab_bytes_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
    if (ptr == MAP_FAILED) {
        ::close(fd_);
        fd_ = -1;
        return false;
    }

    mapped_ = reinterpret_cast<AstronautTelemetryFrame*>(ptr);

    // Recover existing record count if reopening a non-empty flight recorder slab
    std::size_t recovered = 0;
    const std::size_t cap = max_records();
    while (recovered < cap && mapped_[recovered].tick != 0ULL &&
           verify_telemetry_frame(mapped_[recovered])) {
        ++recovered;
    }
    record_count_.store(recovered, std::memory_order_release);
    return true;
}

void FlightRecorder::close() {
    if (mapped_ != nullptr) {
        (void)::msync(mapped_, slab_bytes_, MS_SYNC);
        (void)::munmap(mapped_, slab_bytes_);
        mapped_ = nullptr;
    }
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool FlightRecorder::append(const AstronautTelemetryFrame& frame) noexcept {
    if (mapped_ == nullptr) return false;
    const std::size_t idx = record_count_.load(std::memory_order_relaxed);
    if (idx >= max_records()) {
        return false;
    }
    mapped_[idx] = frame;
    record_count_.store(idx + 1U, std::memory_order_release);
    return true;
}

bool FlightRecorder::seek_tick(uint64_t target_tick, AstronautTelemetryFrame& out) const noexcept {
    if (mapped_ == nullptr) return false;
    const std::size_t n = record_count_.load(std::memory_order_acquire);
    if (n == 0U) return false;

    // O(log N) binary search over monotonic tick field
    std::size_t lo = 0;
    std::size_t hi = n;
    while (lo < hi) {
        const std::size_t mid = lo + ((hi - lo) >> 1U);
        if (mapped_[mid].tick < target_tick) {
            lo = mid + 1U;
        } else {
            hi = mid;
        }
    }

    std::size_t pick = (lo < n) ? lo : (n - 1U);
    if (pick > 0 && mapped_[pick].tick != target_tick) {
        // Choose closest preceding tick if exact tick was shed
        if (mapped_[pick].tick > target_tick) {
            --pick;
        }
    }
    out = mapped_[pick];
    return verify_telemetry_frame(out);
}

void FlightRecorder::sync(bool async) noexcept {
    if (mapped_ == nullptr) return;
    const std::size_t bytes = write_offset_bytes();
    if (bytes == 0U) return;
    (void)::msync(mapped_, bytes, async ? MS_ASYNC : MS_SYNC);
}

} // namespace jamt
