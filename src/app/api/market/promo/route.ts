import { NextResponse } from 'next/server';
import { redeemPromoCode } from '@/lib/marketplace';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

export async function POST(request: Request) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const { code = '' } = body as { code?: string };

    const result = await redeemPromoCode(session.playerId, code);
    return attachSessionCookie(NextResponse.json(result), session);
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Error redeeming promo code';
    return NextResponse.json({ success: false, error: message }, { status: 400 });
  }
}
