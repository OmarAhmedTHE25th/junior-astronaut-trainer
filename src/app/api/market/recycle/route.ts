import { NextResponse } from 'next/server';
import { executeRecycleItem } from '@/lib/marketplace';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

export async function POST(request: Request) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const { itemSlug, quantity } = body;

    if (!itemSlug || !quantity) {
      return attachSessionCookie(
        NextResponse.json({ success: false, error: 'itemSlug and quantity are required' }, { status: 400 }),
        session
      );
    }

    const result = await executeRecycleItem({
      playerId: session.playerId,
      itemSlug,
      quantity: Number(quantity),
    });

    return attachSessionCookie(NextResponse.json(result), session);
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Recycle failed';
    return NextResponse.json({ success: false, error: message }, { status: 400 });
  }
}
