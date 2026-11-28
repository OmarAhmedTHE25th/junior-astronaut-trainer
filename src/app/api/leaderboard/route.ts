// ─── Global Leaderboard API Route Handler ───
// Server-side anti-cheat run validation, session identity, rate limiting, and
// public handle redaction (never leaks internal playerIds).

import { NextRequest, NextResponse } from 'next/server';
import { getLeaderboard, saveLeaderboardEntry, deleteActiveMission } from '@/lib/storageAdapter';
import { calculateScore, checkVictory } from '@/lib/gameEngine';
import { validateSubmittedRunState } from '@/lib/leaderboardValidator';
import { getOrCreateSession, attachSessionCookie, toPublicHandle } from '@/lib/session';
import type { GameState, LeaderboardEntry } from '@/lib/types';

const submitCooldowns = new Map<string, number>();
const SUBMIT_COOLDOWN_MS = 10_000;

export async function GET(request: NextRequest) {
  try {
    const { searchParams } = new URL(request.url);
    const difficulty = searchParams.get('difficulty') || 'all';
    const limit = parseInt(searchParams.get('limit') || '25', 10);

    const result = await getLeaderboard(difficulty, Math.min(Math.max(1, limit || 25), 50));

    // Strip internal cadetId from public leaderboard responses; expose publicHandle instead
    const sanitizedEntries = result.entries.map((entry) => ({
      ...entry,
      cadetId: toPublicHandle(entry.cadetId, entry.callsign),
      publicHandle: toPublicHandle(entry.cadetId, entry.callsign),
    }));

    return NextResponse.json({
      success: true,
      entries: sanitizedEntries,
      isCloudStorage: result.isCloudStorage,
      storageType: result.storageType,
    });
  } catch {
    return NextResponse.json(
      { success: false, error: 'Failed to fetch leaderboard' },
      { status: 500 }
    );
  }
}

export async function POST(request: NextRequest) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const { callsign, avatar, finalState, badgesCount } = body as {
      callsign?: string;
      avatar?: string;
      finalState?: GameState;
      badgesCount?: number;
    };

    if (!callsign || !finalState) {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: 'Missing required run telemetry fields' },
          { status: 400 }
        ),
        session
      );
    }

    // Per-session submission rate limit
    const now = Date.now();
    const lastSubmit = submitCooldowns.get(session.playerId) || 0;
    if (now - lastSubmit < SUBMIT_COOLDOWN_MS) {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: 'Leaderboard submission rate limit exceeded' },
          { status: 429 }
        ),
        session
      );
    }

    // Validate submitted run telemetry against physical & state-machine invariants
    const validation = validateSubmittedRunState(finalState);
    if (!validation.valid) {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: `Rejected forged or invalid run state: ${validation.reason}` },
          { status: 400 }
        ),
        session
      );
    }

    submitCooldowns.set(session.playerId, now);

    const authoritativeScore = Math.min(5000, Math.max(0, calculateScore(finalState)));
    const isVerifiedVictory = checkVictory(finalState);

    const entry: LeaderboardEntry = {
      cadetId: session.playerId,
      callsign: callsign.trim().toUpperCase().substring(0, 16),
      avatar: typeof avatar === 'string' ? avatar.slice(0, 8) : '🚀',
      difficulty: finalState.difficulty || 'commander',
      solsSurvived: Math.min(finalState.sol, 30),
      score: authoritativeScore,
      badgesCount: typeof badgesCount === 'number' ? Math.max(0, Math.min(20, Math.floor(badgesCount))) : 0,
      timestamp: Date.now(),
      verified: true,
    };

    const saveResult = await saveLeaderboardEntry(entry);

    // Clean up active save slot since this mission is concluded
    await deleteActiveMission(session.playerId);

    return attachSessionCookie(
      NextResponse.json({
        success: true,
        rank: saveResult.rank,
        score: authoritativeScore,
        isVictory: isVerifiedVictory,
        publicHandle: session.publicHandle,
        isCloudStorage: saveResult.isCloudStorage,
        storageType: saveResult.storageType,
      }),
      session
    );
  } catch {
    return NextResponse.json(
      { success: false, error: 'Failed to submit score to leaderboard' },
      { status: 500 }
    );
  }
}
