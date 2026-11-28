// ─── Stripe Hosted Checkout Portal Route Handler ───
// Uses signed HttpOnly session identity and configured SITE_URL (never trusts Origin header).

import { NextResponse } from 'next/server';
import Stripe from 'stripe';
import { STRIPE_BUNDLES } from '@/lib/marketplaceTypes';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

function getConfiguredSiteUrl(): string {
  const configured = (process.env.NEXT_PUBLIC_SITE_URL || process.env.SITE_URL || '').trim();
  if (configured) {
    try {
      const parsed = new URL(configured);
      if (parsed.protocol === 'https:' || parsed.protocol === 'http:') {
        return parsed.origin;
      }
    } catch {
      // Fall through to safe default
    }
  }
  return 'http://localhost:3000';
}

export async function POST(request: Request) {
  try {
    const sessionUser = getOrCreateSession(request);
    const body = await request.json();
    const { bundleId } = body as { bundleId?: string };

    if (!bundleId) {
      return attachSessionCookie(
        NextResponse.json({ success: false, error: 'bundleId is required' }, { status: 400 }),
        sessionUser
      );
    }

    const bundle = STRIPE_BUNDLES.find((b) => b.id === bundleId);
    if (!bundle) {
      return attachSessionCookie(
        NextResponse.json({ success: false, error: `Unknown store bundle: ${bundleId}` }, { status: 400 }),
        sessionUser
      );
    }

    const stripeApiKey = process.env.STRIPE_SECRET_KEY;
    if (!stripeApiKey || stripeApiKey.trim() === '') {
      return attachSessionCookie(
        NextResponse.json(
          { success: false, error: 'STRIPE_SECRET_KEY is not configured on the server.' },
          { status: 500 }
        ),
        sessionUser
      );
    }

    const siteUrl = getConfiguredSiteUrl();

    try {
      const stripe = new Stripe(stripeApiKey);
      const session = await stripe.checkout.sessions.create({
        mode: 'payment',
        line_items: [
          {
            price_data: {
              currency: 'usd',
              product_data: {
                name: bundle.name,
                description: bundle.description || bundle.badge || 'Junior Astronaut live-service entitlement',
              },
              unit_amount: bundle.usdPriceCents,
            },
            quantity: 1,
          },
        ],
        metadata: {
          bundleId: bundle.id,
          playerId: sessionUser.playerId,
          mcAmount: bundle.mcAmount.toString(),
          isBattlePass: bundle.isBattlePass ? 'true' : 'false',
        },
        success_url: `${siteUrl}/store?payment=success&bundleId=${encodeURIComponent(bundle.id)}&session_id={CHECKOUT_SESSION_ID}`,
        cancel_url: `${siteUrl}/store?payment=cancelled`,
      });

      return attachSessionCookie(
        NextResponse.json({
          success: true,
          checkoutUrl: session.url,
          url: session.url,
        }),
        sessionUser
      );
    } catch (stripeErr) {
      console.error('Stripe checkout error:', stripeErr);
      const errorMsg = stripeErr instanceof Error ? stripeErr.message : 'Stripe checkout failed';
      return attachSessionCookie(
        NextResponse.json({ success: false, error: errorMsg }, { status: 400 }),
        sessionUser
      );
    }
  } catch (err) {
    console.error('Error initiating checkout session:', err);
    const message = err instanceof Error ? err.message : 'Checkout initiation failed';
    return NextResponse.json({ success: false, error: message }, { status: 500 });
  }
}
