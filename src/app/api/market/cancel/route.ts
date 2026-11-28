import { NextResponse } from 'next/server';
import { cancelListing } from '@/lib/marketplace';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

export async function POST(request: Request) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const { listingId } = body;

    if (!listingId) {
      return attachSessionCookie(
        NextResponse.json({ success: false, error: 'listingId is required' }, { status: 400 }),
        session
      );
    }

    const result = await cancelListing({
      sellerId: session.playerId,
      listingId,
    });

    return attachSessionCookie(NextResponse.json(result), session);
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Cancel listing failed';
    return NextResponse.json({ success: false, error: message }, { status: 400 });
  }
}
