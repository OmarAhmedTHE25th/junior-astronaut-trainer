// ─── Stripe Webhook Handler (Fail-Closed Signature Verification & DB Idempotency) ───

import { NextResponse } from 'next/server';
import Stripe from 'stripe';
import {
  recordStripeEventOnce,
  rewardPlayerCredits,
  setPlayerVipStatus,
} from '@/lib/marketplace';

export async function POST(request: Request) {
  try {
    const signature = request.headers.get('stripe-signature');
    const webhookSecret = process.env.STRIPE_WEBHOOK_SECRET;
    const stripeApiKey = process.env.STRIPE_SECRET_KEY;

    // Fail closed ALWAYS: missing secret or missing signature -> reject
    if (!webhookSecret || !stripeApiKey) {
      return NextResponse.json(
        { error: 'Stripe webhook is not configured on the server' },
        { status: 503 }
      );
    }

    if (!signature) {
      return NextResponse.json(
        { error: 'Missing stripe-signature header' },
        { status: 400 }
      );
    }

    const stripe = new Stripe(stripeApiKey);
    const rawBody = await request.text();

    let event: Stripe.Event;
    try {
      event = stripe.webhooks.constructEvent(rawBody, signature, webhookSecret);
    } catch (err) {
      console.error('Webhook signature verification failed:', err);
      return NextResponse.json(
        { error: 'Webhook signature verification failed' },
        { status: 400 }
      );
    }

    if (event.type === 'checkout.session.completed') {
      const session = event.data.object as Stripe.Checkout.Session;

      // Only grant entitlements for sessions whose payment is actually paid
      if (session.payment_status !== 'paid') {
        return NextResponse.json({
          received: true,
          skipped: true,
          reason: `Payment status is ${session.payment_status}, not paid`,
        });
      }

      // DB-backed idempotency (replaces in-memory Set)
      const isFirstTime = await recordStripeEventOnce(event.id, session.id);
      if (!isFirstTime) {
        return NextResponse.json({ received: true, alreadyProcessed: true });
      }

      const metadata = session.metadata || {};
      const { playerId, mcAmount, isBattlePass } = metadata;

      if (playerId && mcAmount) {
        const credits = Math.floor(Number(mcAmount));
        if (Number.isFinite(credits) && credits > 0 && credits <= 50_000) {
          await rewardPlayerCredits(playerId, credits);
        }
      }

      if (playerId && isBattlePass === 'true') {
        await setPlayerVipStatus(playerId, true);
      }
    }

    return NextResponse.json({ received: true });
  } catch (err) {
    console.error('Stripe webhook processing error:', err);
    return NextResponse.json({ error: 'Webhook handler error' }, { status: 500 });
  }
}
