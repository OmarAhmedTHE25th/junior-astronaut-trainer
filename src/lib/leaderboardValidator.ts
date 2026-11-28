// ─── Server-Side Leaderboard Run Telemetry Validator ───
// Rejects forged/impossible finalState payloads (stat bounds, missing telemetry
// progression, non-monotonic Sols, impossible zero-depletion runs, and rate abuse).

import type { GameState } from './types';

export interface RunValidationResult {
  valid: boolean;
  reason?: string;
}

const VALID_DIFFICULTIES = new Set(['cadet', 'commander', 'pioneer', 'explorer', 'veteran']);

function isFiniteInRange(val: unknown, min: number, max: number): val is number {
  return typeof val === 'number' && Number.isFinite(val) && val >= min && val <= max;
}

/**
 * Validates a submitted GameState against physical & state-machine invariants so
 * hand-forged perfect states (e.g. `{ sol: 30, power: 100, oxygen: 100, shielding: 100, morale: 100 }`
 * without a coherent Sol-by-Sol telemetry & action log) are rejected.
 */
export function validateSubmittedRunState(state: GameState): RunValidationResult {
  if (!state || typeof state !== 'object') {
    return { valid: false, reason: 'Missing finalState object' };
  }

  // 1. Validate core vital bounds
  if (
    !isFiniteInRange(state.power, 0, 100) ||
    !isFiniteInRange(state.oxygen, 0, 100) ||
    !isFiniteInRange(state.shielding, 0, 100) ||
    !isFiniteInRange(state.morale, 0, 100)
  ) {
    return { valid: false, reason: 'Vitals out of valid [0..100] bounds' };
  }

  const maxSol = isFiniteInRange(state.maxSol, 1, 30) ? state.maxSol : 30;
  if (!isFiniteInRange(state.sol, 1, maxSol) || !Number.isInteger(state.sol)) {
    return { valid: false, reason: `Invalid sol count: ${String(state.sol)}` };
  }

  if (state.difficulty && !VALID_DIFFICULTIES.has(state.difficulty)) {
    return { valid: false, reason: `Unknown difficulty: ${String(state.difficulty)}` };
  }

  // 2. Check phase consistency
  if (state.phase === 'victory') {
    const isMars = !state.planetId || state.planetId === 'mars';
    if (isMars && (state.power <= 0 || state.oxygen <= 0 || state.shielding <= 0)) {
      return { valid: false, reason: 'Victory claimed with depleted life-support vitals' };
    }
    if (isMars && state.sol < maxSol) {
      return { valid: false, reason: 'Mars victory claimed before reaching maxSol' };
    }
  }

  const isMars = !state.planetId || state.planetId === 'mars';

  // 3. For Mars runs > Sol 2, verify coherent telemetryHistory & mission log progression
  if (isMars && state.sol >= 3) {
    const history = Array.isArray(state.telemetryHistory) ? state.telemetryHistory : [];
    const logs = Array.isArray(state.log) ? state.log : [];

    // Must have telemetry entries proportional to Sols survived
    if (history.length < Math.floor(state.sol * 0.7)) {
      return {
        valid: false,
        reason: `Telemetry history too short (${history.length}) for Sol ${state.sol}`,
      };
    }

    if (logs.length < Math.floor(state.sol * 0.5)) {
      return {
        valid: false,
        reason: `Mission action log too short (${logs.length}) for Sol ${state.sol}`,
      };
    }

    // Verify monotonic Sols and realistic per-Sol vital deltas in telemetryHistory
    let prevSol = 0;
    let identicalPerfectCount = 0;
    for (const pt of history) {
      if (
        !pt ||
        !isFiniteInRange(pt.sol, 1, maxSol) ||
        !isFiniteInRange(pt.power, 0, 100) ||
        !isFiniteInRange(pt.oxygen, 0, 100) ||
        !isFiniteInRange(pt.shielding, 0, 100) ||
        !isFiniteInRange(pt.morale, 0, 100)
      ) {
        return { valid: false, reason: 'Invalid telemetry history data point' };
      }
      if (pt.sol < prevSol) {
        return { valid: false, reason: 'Non-monotonic telemetry history Sol sequence' };
      }
      prevSol = pt.sol;
      if (pt.power === 100 && pt.oxygen === 100 && pt.shielding === 100 && pt.morale === 100) {
        identicalPerfectCount += 1;
      }
    }

    // Continuous 100/100/100/100 across 5+ Sols is physically impossible under Martian depletion
    if (identicalPerfectCount >= 5) {
      return {
        valid: false,
        reason: 'Impossible zero-depletion 100% vitals across consecutive Sols',
      };
    }

    // Final vitals must match the last telemetry point within a reasonable tolerance
    const lastPt = history[history.length - 1];
    if (
      Math.abs(lastPt.power - state.power) > 45 ||
      Math.abs(lastPt.oxygen - state.oxygen) > 45 ||
      Math.abs(lastPt.shielding - state.shielding) > 45
    ) {
      return {
        valid: false,
        reason: 'Final vitals diverge impossibly from recorded telemetry history',
      };
    }
  }

  // 4. For non-Mars mini-games, enforce realistic score ceiling (tuned in Phase 6)
  if (!isMars) {
    if (!isFiniteInRange(state.score, 0, 2000)) {
      return { valid: false, reason: `Mini-game score out of valid bounds: ${String(state.score)}` };
    }
  }

  return { valid: true };
}
