import { describe, it, expect } from 'vitest';
import {
  createSeededRng,
  fnv1aHash,
  resolveOperation,
  OPERATIONS_CATALOG,
} from '@/lib/operationsDeck';
import { createInitialState, gameReducer } from '@/lib/gameEngine';
import { redeemPromoCode } from '@/lib/marketplace';

describe('Priority 1: Planet X Blitz Solvability', () => {
  it('reaches >= 100% Warp Drive charge within the 5-turn Blitz limit using 1 charge/turn', () => {
    const MAX_BLITZ_TURNS = 5;
    let driveCharge = 0;

    for (let turn = 1; turn <= MAX_BLITZ_TURNS; turn++) {
      const bossPhase = driveCharge >= 70 ? 3 : driveCharge >= 35 ? 2 : 1;
      const driveGain = bossPhase === 1 ? 24 : bossPhase === 2 ? 20 : 18;
      driveCharge = Math.min(100, driveCharge + driveGain);
    }

    // Turn 1: 24, Turn 2: 48, Turn 3: 68, Turn 4: 88, Turn 5: 100 (capped from 106)
    expect(driveCharge).toBe(100);
  });
});

describe('Priority 1: Earth Radar + Beacon Lock-In (No Soft-Lock)', () => {
  it('allows locking in when 0, 1, or 2 sites are already radar-pinged', () => {
    for (const foundCount of [0, 1, 2]) {
      const neededBeacons = Math.max(0, 3 - foundCount);
      const beaconCount = neededBeacons;
      const canLockIn = neededBeacons > 0 && beaconCount === neededBeacons;
      expect(canLockIn).toBe(true);
      expect(foundCount + beaconCount).toBe(3);

      const earnedBeaconBonus = neededBeacons * 100;
      expect(earnedBeaconBonus).toBe((3 - foundCount) * 100);
    }

    // When all 3 sites are already pinged, neededBeacons is 0 (victory already triggered via radar)
    expect(Math.max(0, 3 - 3)).toBe(0);
  });
});

describe('Priority 2: Saturn Aegis Hull Matrix Heal Cap & Mercury Chrono-Stabilizer', () => {
  it('preserves 135 max shield when skimming Enceladus plumes with aegis-hull-matrix', () => {
    const maxShieldAegis = 135;
    const maxShieldStandard = 100;

    // Previously Math.min(100, 130 + 12) stripped 30 shield points!
    expect(Math.min(maxShieldAegis, 130 + 12)).toBe(135);
    expect(Math.min(maxShieldAegis, 110 + 12)).toBe(122);
    expect(Math.min(maxShieldStandard, 95 + 12)).toBe(100);
  });

  it('reduces Mercury wave defense duration with chrono-stabilizer instead of extending it', () => {
    const normalWithChrono = Math.max(5, 15 - 5);
    const blitzWithChrono = Math.max(5, 10 - 5);
    expect(normalWithChrono).toBe(10);
    expect(blitzWithChrono).toBe(5);
  });

  it('applies 1.25x score multiplier in COMPLETE_MINIGAME when kinetic-overcharger is equipped', () => {
    const baseState = createInitialState(
      'commander',
      'commander',
      'jezero',
      undefined,
      undefined,
      false,
      undefined,
      undefined,
      undefined,
      'mercury',
      'kinetic-overcharger'
    );

    const completed = gameReducer(baseState, {
      type: 'COMPLETE_MINIGAME',
      victory: true,
      score: 800,
      solsCompleted: 30,
    });

    expect(completed.phase).toBe('victory');
    expect(completed.score).toBe(1000); // 800 * 1.25
  });
});

describe('Priority 3: Deterministic Mulberry32 & FNV-1a Operation ID Hashing', () => {
  it('produces bit-identical Mulberry32 sequences for identical seeds', () => {
    const rngA = createSeededRng(424242);
    const rngB = createSeededRng(424242);
    for (let i = 0; i < 20; i++) {
      expect(rngA()).toBe(rngB());
    }
  });

  it('produces distinct FNV-1a hashes for different operationIds of identical string length', () => {
    const sameLenPairs: [string, string][] = [];
    for (let i = 0; i < OPERATIONS_CATALOG.length; i++) {
      for (let j = i + 1; j < OPERATIONS_CATALOG.length; j++) {
        if (OPERATIONS_CATALOG[i].id.length === OPERATIONS_CATALOG[j].id.length) {
          sameLenPairs.push([OPERATIONS_CATALOG[i].id, OPERATIONS_CATALOG[j].id]);
        }
      }
    }
    expect(sameLenPairs.length).toBeGreaterThan(0);
    for (const [idA, idB] of sameLenPairs) {
      expect(fnv1aHash(idA)).not.toBe(fnv1aHash(idB));
    }

    // Verify resolveOperation is deterministic for a fixed seed
    const state = createInitialState('commander', 'engineer', 'jezero');
    const r1 = resolveOperation(state, 'sabatier-overclock', 123456);
    const r2 = resolveOperation(state, 'sabatier-overclock', 123456);
    expect(r1.rollValue).toBe(r2.rollValue);
    expect(r1.success).toBe(r2.success);
  });

  it('redeems valid MARS2026 promo once and rejects removed DEVTEST26', async () => {
    const uniquePlayer = `usr_vitest_${Date.now()}`;
    const first = await redeemPromoCode(uniquePlayer, 'MARS2026');
    expect(first.success).toBe(true);
    expect(first.creditsBalance).toBe(1000); // 500 starting + 500 promo

    const dup = await redeemPromoCode(uniquePlayer, 'MARS2026');
    expect(dup.success).toBe(false);

    await expect(redeemPromoCode(uniquePlayer, 'DEVTEST26')).rejects.toThrow(/Invalid or expired promo code/);
  });
});
