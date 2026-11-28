import { NextResponse } from 'next/server';
import { executePurchase, executeStorePurchase } from '@/lib/marketplace';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

export async function POST(request: Request) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const { buyerName, listingId, itemSlug, quantityToBuy, quantity } = body;
    const finalQty = Number(quantityToBuy || quantity || 1);

    // Direct Supply Store purchase (always charged, never free grant)
    if (itemSlug) {
      const result = await executeStorePurchase({
        playerId: session.playerId,
        itemSlug,
        quantity: finalQty,
        isGrant: false,
      });
      return attachSessionCookie(NextResponse.json(result), session);
    }

    // Peer-to-peer listing purchase
    if (!listingId || !finalQty) {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: 'listingId and quantityToBuy are required' },
          { status: 400 }
        ),
        session
      );
    }

    const result = await executePurchase({
      buyerId: session.playerId,
      buyerName: typeof buyerName === 'string' && buyerName.trim() ? buyerName.trim().slice(0, 24) : session.publicHandle,
      listingId,
      quantityToBuy: finalQty,
    });

    return attachSessionCookie(NextResponse.json({ success: true, ...result }), session);
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Purchase failed';
    return NextResponse.json({ success: false, error: message }, { status: 400 });
  }
}
