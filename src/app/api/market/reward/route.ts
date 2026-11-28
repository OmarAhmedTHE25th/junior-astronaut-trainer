import { NextResponse } from 'next/server';
import { computeAndAwardMissionReward } from '@/lib/marketplace';
import { awardPetXp } from '@/lib/battleRoyale';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

export async function POST(request: Request) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const {
      planetId = 'mars',
      victory = false,
      solsSurvived = 0,
      score = 0,
      petId,
      credits,
    } = body as {
      planetId?: string;
      victory?: boolean;
      solsSurvived?: number;
      score?: number;
      petId?: string;
      credits?: number;
    };

    // Reject open/arbitrary client-supplied credit grant exploits
    if (typeof credits === 'number' && credits > 300) {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: 'Client-specified credit amounts are not accepted' },
          { status: 403 }
        ),
        session
      );
    }

    const rewardResult = await computeAndAwardMissionReward({
      playerId: session.playerId,
      planetId,
      victory: Boolean(victory),
      solsSurvived: Number(solsSurvived) || 0,
      score: Number(score) || 0,
    });

    if (!rewardResult.success) {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: rewardResult.error },
          { status: 429 }
        ),
        session
      );
    }

    // Server-computed bounded pet XP (max 60 XP per mission)
    let petResult = null;
    if (petId && typeof petId === 'string') {
      const serverPetXp = victory ? 50 : 20;
      petResult = await awardPetXp(session.playerId, petId, serverPetXp);
    }

    return attachSessionCookie(
      NextResponse.json({
        success: true,
        newBalance: rewardResult.newBalance,
        creditsAwarded: rewardResult.creditsAwarded,
        petResult,
      }),
      session
    );
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Error rewarding mission completion credits';
    return NextResponse.json({ success: false, error: message }, { status: 500 });
  }
}
