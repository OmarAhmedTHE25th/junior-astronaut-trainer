import { NextResponse } from 'next/server';
import { createListing } from '@/lib/marketplace';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

export async function POST(request: Request) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const { sellerName, sellerAvatar, itemSlug, quantity, unitPrice, durationHours } = body;

    if (!itemSlug || !quantity || !unitPrice) {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: 'itemSlug, quantity, and unitPrice are required' },
          { status: 400 }
        ),
        session
      );
    }

    const listing = await createListing({
      sellerId: session.playerId,
      sellerName: typeof sellerName === 'string' && sellerName.trim() ? sellerName.trim().slice(0, 24) : session.publicHandle,
      sellerAvatar: typeof sellerAvatar === 'string' ? sellerAvatar.slice(0, 8) : '👨‍🚀',
      itemSlug,
      quantity: Number(quantity),
      unitPrice: Number(unitPrice),
      durationHours: durationHours ? Number(durationHours) : 48,
    });

    return attachSessionCookie(NextResponse.json({ success: true, listing }), session);
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Failed to create market listing';
    return NextResponse.json({ success: false, error: message }, { status: 400 });
  }
}
