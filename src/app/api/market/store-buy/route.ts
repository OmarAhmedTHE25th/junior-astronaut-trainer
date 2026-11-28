import { NextResponse } from 'next/server';
import { executeStorePurchase } from '@/lib/marketplace';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

export async function POST(request: Request) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const { itemSlug, quantity } = body as {
      itemSlug?: string;
      quantity?: number;
      isGrant?: unknown;
    };

    // Explicitly reject any client attempting to pass isGrant
    if ('isGrant' in body && body.isGrant) {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: 'Free grants are not permitted via store-buy' },
          { status: 403 }
        ),
        session
      );
    }

    if (!itemSlug || !quantity) {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: 'itemSlug and quantity are required' },
          { status: 400 }
        ),
        session
      );
    }

    const result = await executeStorePurchase({
      playerId: session.playerId,
      itemSlug,
      quantity: Number(quantity),
      isGrant: false,
    });

    return attachSessionCookie(NextResponse.json(result), session);
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Store purchase failed';
    return NextResponse.json({ success: false, error: message }, { status: 400 });
  }
}
