#pragma once

#include "jamt/protocol.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace jamt {

// ============================================================================
// Crash-Safe Galactic Marketplace WAL & In-Memory Order Book
// Ports escrow locking & 5% Colony Trade Tax from src/lib/marketplace.ts.
// Every state mutation appends a CRC32C-sealed 48-byte WalTradeRecord and
// commits via batched fdatasync() for SIGKILL durability.
// ============================================================================
struct MarketListingEntry {
    uint32_t listing_id = 0;
    uint32_t seller_id = 0;
    uint32_t item_id = 0;
    uint32_t quantity_remaining = 0;
    uint32_t unit_price = 0;
    bool     active = false;
};

struct TradeExecResult {
    bool     ok = false;
    uint32_t total_price = 0;
    uint16_t tax_paid = 0;
    uint64_t lsn = 0;
};

class WalLedger {
public:
    static constexpr uint32_t kTaxPercent = 5U; // 5% Mars Colony Trade Tax

    explicit WalLedger(std::string wal_path);
    ~WalLedger();

    WalLedger(const WalLedger&) = delete;
    WalLedger& operator=(const WalLedger&) = delete;

    // Open WAL file and replay all valid CRC32C records (truncating torn SIGKILL tails)
    bool open_and_recover();
    void close();

    // Seed wallet credits & inventory (WAL-logged)
    bool credit_wallet(uint32_t player_id, uint32_t amount, bool sync_now = true);
    bool seed_inventory(uint32_t player_id, uint32_t item_id, uint32_t quantity, bool sync_now = true);

    // Escrow-lock seller inventory & publish listing
    uint32_t create_listing(uint32_t seller_id, uint32_t item_id, uint32_t quantity,
                            uint32_t unit_price, bool sync_now = true);

    // Execute atomic buy with 5% Colony Trade Tax
    TradeExecResult execute_buy(uint32_t buyer_id, uint32_t listing_id, uint32_t quantity,
                                bool sync_now = true);

    // Cancel active listing and return escrowed inventory to seller
    bool cancel_listing(uint32_t seller_id, uint32_t listing_id, bool sync_now = true);

    // Explicitly flush pending WAL buffer with fdatasync()
    bool flush_wal();

    // Read-only state queries
    [[nodiscard]] uint64_t wallet_balance(uint32_t player_id) const;
    [[nodiscard]] uint32_t inventory_qty(uint32_t player_id, uint32_t item_id) const;
    [[nodiscard]] uint64_t total_tax_collected() const noexcept { return total_tax_collected_; }
    [[nodiscard]] uint64_t last_lsn() const noexcept { return next_lsn_ - 1ULL; }
    [[nodiscard]] uint32_t last_fdatasync_us() const noexcept {
        return last_fdatasync_us_.load(std::memory_order_relaxed);
    }

private:
    static uint64_t inv_key(uint32_t player_id, uint32_t item_id) noexcept {
        return (static_cast<uint64_t>(player_id) << 32U) | static_cast<uint64_t>(item_id);
    }

    bool append_record_locked(WalTradeRecord& rec, bool sync_now);
    void apply_record_locked(const WalTradeRecord& rec);

    std::string wal_path_;
    int         fd_ = -1;
    uint64_t    next_lsn_ = 1;
    uint32_t    next_listing_id_ = 1;
    uint64_t    total_tax_collected_ = 0;

    mutable std::mutex                                 mu_;
    std::unordered_map<uint32_t, uint64_t>             wallets_;
    std::unordered_map<uint64_t, uint32_t>             inventory_;
    std::unordered_map<uint32_t, MarketListingEntry>   listings_;
    std::vector<WalTradeRecord>                        pending_batch_;
    std::atomic<uint32_t>                              last_fdatasync_us_{0};
};

} // namespace jamt
