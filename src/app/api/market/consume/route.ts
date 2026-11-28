import { NextResponse } from 'next/server';
import { consumePlayerItem } from '@/lib/marketplace';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

export async function POST(request: Request) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const { itemSlug, count = 1 } = body;

    if (!itemSlug) {
      return attachSessionCookie(
        NextResponse.json({ success: false, error: 'itemSlug is required' }, { status: 400 }),
        session
      );
    }

    const result = await consumePlayerItem(session.playerId, itemSlug, Number(count));
    if (!result.success) {
      return attachSessionCookie(
        NextResponse.json({ success: false, error: result.error || 'Failed to consume item' }, { status: 400 }),
        session
      );
    }

    return attachSessionCookie(
      NextResponse.json({
        success: true,
        remainingQuantity: result.remainingQuantity,
      }),
      session
    );
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Error consuming marketplace item';
    return NextResponse.json({ success: false, error: message }, { status: 500 });
  }
}
