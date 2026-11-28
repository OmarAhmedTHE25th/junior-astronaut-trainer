import { NextResponse } from 'next/server';
import { ensurePlayerWallet, getPlayerInventory } from '@/lib/marketplace';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

export async function GET(request: Request) {
  try {
    const session = getOrCreateSession(request);

    const [wallet, inventory] = await Promise.all([
      ensurePlayerWallet(session.playerId),
      getPlayerInventory(session.playerId),
    ]);

    return attachSessionCookie(
      NextResponse.json({
        success: true,
        wallet: {
          creditsBalance: wallet.creditsBalance,
          isFiveStarGeneral: Boolean(wallet.isFiveStarGeneral),
          updatedAt: wallet.updatedAt,
          publicHandle: session.publicHandle,
        },
        creditsBalance: wallet.creditsBalance,
        isFiveStarGeneral: Boolean(wallet.isFiveStarGeneral),
        inventory,
      }),
      session
    );
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Failed to get wallet & inventory';
    return NextResponse.json({ success: false, error: message }, { status: 500 });
  }
}

export async function POST(request: Request) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json().catch(() => ({}));

    // Client-side VIP toggles are strictly forbidden; VIP is granted only via verified Stripe webhooks
    if ('isFiveStarGeneral' in body) {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: 'VIP status cannot be modified directly by clients' },
          { status: 403 }
        ),
        session
      );
    }

    const wallet = await ensurePlayerWallet(session.playerId);
    return attachSessionCookie(
      NextResponse.json({
        success: true,
        wallet: {
          creditsBalance: wallet.creditsBalance,
          isFiveStarGeneral: Boolean(wallet.isFiveStarGeneral),
          updatedAt: wallet.updatedAt,
          publicHandle: session.publicHandle,
        },
        creditsBalance: wallet.creditsBalance,
        isFiveStarGeneral: Boolean(wallet.isFiveStarGeneral),
      }),
      session
    );
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Failed to read wallet';
    return NextResponse.json({ success: false, error: message }, { status: 500 });
  }
}
