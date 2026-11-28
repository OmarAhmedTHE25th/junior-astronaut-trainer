-- ============================================================================
-- Phase 0: Live Neon PostgreSQL Audit & Remediation Script
-- Run read-only queries (Sections 1-3) first in Neon SQL Editor or psql.
-- Compare Section 2 against your Stripe Dashboard payments before resetting.
-- ============================================================================

-- 1. Wallets with suspiciously high balances (e.g., DEVTEST26 999,999 or open /api/market/reward)
SELECT player_id, credits_balance, is_five_star_general, updated_at
FROM player_wallets
WHERE credits_balance > 10000 OR credits_balance = 999999
ORDER BY credits_balance DESC;

-- 2. All VIP accounts (cross-check player_id against Stripe Checkout metadata)
SELECT player_id, credits_balance, is_five_star_general, updated_at
FROM player_wallets
WHERE is_five_star_general = TRUE
ORDER BY updated_at DESC;

-- 3. Inventory stacks likely granted via DEVTEST26 or isGrant=true
SELECT player_id, item_slug, quantity
FROM player_inventory
WHERE quantity >= 50
ORDER BY quantity DESC;

-- 4. Promo redemptions (check for DEVTEST26 abuse)
SELECT player_id, code, redeemed_at
FROM redeemed_promo_codes
WHERE code = 'DEVTEST26'
ORDER BY redeemed_at DESC;

-- ============================================================================
-- 5. REMEDIATION TEMPLATE (uncomment ONLY after verifying against Stripe!)
-- ============================================================================
-- BEGIN;
-- UPDATE player_wallets
-- SET credits_balance = 500, is_five_star_general = FALSE, updated_at = NOW()
-- WHERE player_id IN (
--   SELECT player_id FROM redeemed_promo_codes WHERE code = 'DEVTEST26'
-- );
-- DELETE FROM player_inventory
-- WHERE quantity >= 500;
-- COMMIT;
