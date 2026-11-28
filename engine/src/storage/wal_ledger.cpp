#include "jamt/wal_ledger.hpp"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace jamt {

namespace {

inline uint64_t monotonic_ns() noexcept {
    struct timespec ts {};
#ifdef CLOCK_MONOTONIC_RAW
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ULL + static_cast<uint64_t>(ts.tv_nsec);
}

bool write_all(int fd, const void* buf, std::size_t len) noexcept {
    const auto* p = reinterpret_cast<const uint8_t*>(buf);
    while (len > 0U) {
        const ssize_t w = ::write(fd, p, len);
        if (w > 0) {
            p += w;
            len -= static_cast<std::size_t>(w);
        } else if (w < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

} // namespace

WalLedger::WalLedger(std::string wal_path) : wal_path_(std::move(wal_path)) {}

WalLedger::~WalLedger() {
    close();
}

bool WalLedger::open_and_recover() {
    std::lock_guard<std::mutex> lk(mu_);
    if (fd_ >= 0) return true;

    fd_ = ::open(wal_path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd_ < 0) return false;

    wallets_.clear();
    inventory_.clear();
    listings_.clear();
    pending_batch_.clear();
    next_lsn_ = 1;
    next_listing_id_ = 1;
    total_tax_collected_ = 0;

    // Replay all intact 48-byte CRC32C-verified WAL records
    off_t valid_offset = 0;
    WalTradeRecord rec{};
    while (true) {
        const ssize_t r = ::pread(fd_, &rec, sizeof(rec), valid_offset);
        if (r == 0) break;
        if (r != static_cast<ssize_t>(sizeof(rec))) {
            // Truncated tail from abrupt SIGKILL — truncate cleanly
            if (::ftruncate(fd_, valid_offset) != 0) {
                return false;
            }
            break;
        }
        if (!verify_wal_record(rec) || rec.lsn != next_lsn_) {
            // Corrupt tail record from torn write — truncate cleanly
            if (::ftruncate(fd_, valid_offset) != 0) {
                return false;
            }
            break;
        }
        apply_record_locked(rec);
        ++next_lsn_;
        valid_offset += static_cast<off_t>(sizeof(rec));
    }

    (void)::lseek(fd_, valid_offset, SEEK_SET);
    return true;
}

void WalLedger::close() {
    std::lock_guard<std::mutex> lk(mu_);
    if (fd_ >= 0) {
        if (!pending_batch_.empty()) {
            (void)write_all(fd_, pending_batch_.data(),
                            pending_batch_.size() * sizeof(WalTradeRecord));
            pending_batch_.clear();
            (void)::fdatasync(fd_);
        }
        ::close(fd_);
        fd_ = -1;
    }
}

void WalLedger::apply_record_locked(const WalTradeRecord& rec) {
    const auto op = static_cast<WalOpType>(rec.op_type);
    switch (op) {
        case WalOpType::CreditWallet:
            wallets_[rec.buyer_id] += static_cast<uint64_t>(rec.unit_price);
            break;
        case WalOpType::SeedInventory:
            inventory_[inv_key(rec.seller_id, rec.item_id)] += rec.quantity;
            break;
        case WalOpType::CreateListing: {
            const uint64_t sk = inv_key(rec.seller_id, rec.item_id);
            if (inventory_[sk] >= rec.quantity) {
                inventory_[sk] -= rec.quantity;
            }
            MarketListingEntry e{};
            e.listing_id         = rec.listing_id;
            e.seller_id          = rec.seller_id;
            e.item_id            = rec.item_id;
            e.quantity_remaining = rec.quantity;
            e.unit_price         = rec.unit_price;
            e.active             = true;
            listings_[rec.listing_id] = e;
            if (rec.listing_id >= next_listing_id_) {
                next_listing_id_ = rec.listing_id + 1U;
            }
            break;
        }
        case WalOpType::ExecuteBuy: {
            auto it = listings_.find(rec.listing_id);
            if (it == listings_.end() || !it->second.active) break;
            MarketListingEntry& listing = it->second;
            const uint64_t total_price =
                static_cast<uint64_t>(rec.quantity) * static_cast<uint64_t>(rec.unit_price);
            const uint64_t seller_payout = total_price - static_cast<uint64_t>(rec.tax_paid);

            wallets_[rec.buyer_id]  -= total_price;
            wallets_[rec.seller_id] += seller_payout;
            inventory_[inv_key(rec.buyer_id, rec.item_id)] += rec.quantity;
            total_tax_collected_ += static_cast<uint64_t>(rec.tax_paid);

            listing.quantity_remaining -= rec.quantity;
            if (listing.quantity_remaining == 0U) {
                listing.active = false;
            }
            break;
        }
        case WalOpType::CancelListing: {
            auto it = listings_.find(rec.listing_id);
            if (it == listings_.end() || !it->second.active) break;
            MarketListingEntry& listing = it->second;
            inventory_[inv_key(listing.seller_id, listing.item_id)] += listing.quantity_remaining;
            listing.quantity_remaining = 0;
            listing.active = false;
            break;
        }
    }
}

bool WalLedger::append_record_locked(WalTradeRecord& rec, bool sync_now) {
    if (fd_ < 0) return false;
    rec.lsn          = next_lsn_++;
    rec.timestamp_ns = monotonic_ns();
    seal_wal_record(rec);
    pending_batch_.push_back(rec);

    if (sync_now || pending_batch_.size() >= 64U) {
        const uint64_t t0 = monotonic_ns();
        const bool ok = write_all(fd_, pending_batch_.data(),
                                  pending_batch_.size() * sizeof(WalTradeRecord));
        if (!ok) return false;
        pending_batch_.clear();
        if (::fdatasync(fd_) != 0) return false;
        const uint64_t t1 = monotonic_ns();
        last_fdatasync_us_.store(static_cast<uint32_t>((t1 - t0) / 1000ULL),
                                 std::memory_order_relaxed);
    }
    return true;
}

bool WalLedger::flush_wal() {
    std::lock_guard<std::mutex> lk(mu_);
    if (fd_ < 0) return false;
    if (pending_batch_.empty()) return true;
    const uint64_t t0 = monotonic_ns();
    if (!write_all(fd_, pending_batch_.data(), pending_batch_.size() * sizeof(WalTradeRecord))) {
        return false;
    }
    pending_batch_.clear();
    if (::fdatasync(fd_) != 0) return false;
    const uint64_t t1 = monotonic_ns();
    last_fdatasync_us_.store(static_cast<uint32_t>((t1 - t0) / 1000ULL),
                             std::memory_order_relaxed);
    return true;
}

bool WalLedger::credit_wallet(uint32_t player_id, uint32_t amount, bool sync_now) {
    std::lock_guard<std::mutex> lk(mu_);
    WalTradeRecord rec{};
    rec.buyer_id   = player_id;
    rec.unit_price = amount;
    rec.op_type    = static_cast<uint8_t>(WalOpType::CreditWallet);
    if (!append_record_locked(rec, sync_now)) return false;
    apply_record_locked(rec);
    return true;
}

bool WalLedger::seed_inventory(uint32_t player_id, uint32_t item_id, uint32_t quantity, bool sync_now) {
    std::lock_guard<std::mutex> lk(mu_);
    WalTradeRecord rec{};
    rec.seller_id = player_id;
    rec.item_id   = item_id;
    rec.quantity  = quantity;
    rec.op_type   = static_cast<uint8_t>(WalOpType::SeedInventory);
    if (!append_record_locked(rec, sync_now)) return false;
    apply_record_locked(rec);
    return true;
}

uint32_t WalLedger::create_listing(uint32_t seller_id, uint32_t item_id, uint32_t quantity,
                                   uint32_t unit_price, bool sync_now) {
    std::lock_guard<std::mutex> lk(mu_);
    if (quantity == 0U || unit_price == 0U) return 0U;
    const uint64_t sk = inv_key(seller_id, item_id);
    if (inventory_[sk] < quantity) return 0U;

    const uint32_t lid = next_listing_id_++;
    WalTradeRecord rec{};
    rec.listing_id = lid;
    rec.seller_id  = seller_id;
    rec.item_id    = item_id;
    rec.quantity   = quantity;
    rec.unit_price = unit_price;
    rec.op_type    = static_cast<uint8_t>(WalOpType::CreateListing);
    if (!append_record_locked(rec, sync_now)) return 0U;
    apply_record_locked(rec);
    return lid;
}

TradeExecResult WalLedger::execute_buy(uint32_t buyer_id, uint32_t listing_id, uint32_t quantity,
                                       bool sync_now) {
    std::lock_guard<std::mutex> lk(mu_);
    TradeExecResult res{};
    if (quantity == 0U) return res;

    auto it = listings_.find(listing_id);
    if (it == listings_.end() || !it->second.active) return res;
    const MarketListingEntry& listing = it->second;
    if (listing.seller_id == buyer_id) return res;
    if (listing.quantity_remaining < quantity) return res;

    const uint64_t total_price =
        static_cast<uint64_t>(quantity) * static_cast<uint64_t>(listing.unit_price);
    if (wallets_[buyer_id] < total_price) return res;

    const uint16_t tax = static_cast<uint16_t>((total_price * kTaxPercent) / 100ULL);

    WalTradeRecord rec{};
    rec.listing_id = listing_id;
    rec.buyer_id   = buyer_id;
    rec.seller_id  = listing.seller_id;
    rec.item_id    = listing.item_id;
    rec.quantity   = quantity;
    rec.unit_price = listing.unit_price;
    rec.tax_paid   = tax;
    rec.op_type    = static_cast<uint8_t>(WalOpType::ExecuteBuy);

    if (!append_record_locked(rec, sync_now)) return res;
    apply_record_locked(rec);

    res.ok          = true;
    res.total_price = static_cast<uint32_t>(total_price);
    res.tax_paid    = tax;
    res.lsn         = rec.lsn;
    return res;
}

bool WalLedger::cancel_listing(uint32_t seller_id, uint32_t listing_id, bool sync_now) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = listings_.find(listing_id);
    if (it == listings_.end() || !it->second.active || it->second.seller_id != seller_id) {
        return false;
    }

    WalTradeRecord rec{};
    rec.listing_id = listing_id;
    rec.seller_id  = seller_id;
    rec.item_id    = it->second.item_id;
    rec.quantity   = it->second.quantity_remaining;
    rec.op_type    = static_cast<uint8_t>(WalOpType::CancelListing);

    if (!append_record_locked(rec, sync_now)) return false;
    apply_record_locked(rec);
    return true;
}

uint64_t WalLedger::wallet_balance(uint32_t player_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = wallets_.find(player_id);
    return (it == wallets_.end()) ? 0ULL : it->second;
}

uint32_t WalLedger::inventory_qty(uint32_t player_id, uint32_t item_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = inventory_.find(inv_key(player_id, item_id));
    return (it == inventory_.end()) ? 0U : it->second;
}

} // namespace jamt
