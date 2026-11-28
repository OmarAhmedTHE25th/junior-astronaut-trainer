// ─── Economy, Identity, Leaderboard & Edge Security Verification Suite ───
// Run against a local Next.js server: node --test tests/economy-security.test.mjs

import test from 'node:test';
import assert from 'node:assert/strict';

const BASE = process.env.TEST_BASE_URL || 'http://127.0.0.1:3000';

function extractCookie(res) {
  const setCookie = res.headers.get('set-cookie');
  if (!setCookie) return '';
  return setCookie.split(';')[0];
}

test('Phase 1.1: Stripe webhook fails closed when signature is missing', async () => {
  const res = await fetch(`${BASE}/api/stripe/webhook`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({
      id: 'evt_forged_1',
      type: 'checkout.session.completed',
      data: { object: { id: 'cs_forged_1', payment_status: 'paid', metadata: { playerId: 'victim', mcAmount: '999999', isBattlePass: 'true' } } },
    }),
  });
  assert.ok(res.status === 400 || res.status === 503, `Expected 400/503, got ${res.status}`);
});

test('Phase 1.3: store-buy rejects isGrant=true free item exploit', async () => {
  const res = await fetch(`${BASE}/api/market/store-buy`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ itemSlug: 'oxygen-canister', quantity: 50, isGrant: true }),
  });
  assert.equal(res.status, 403);
});

test('Phase 1.4: DEVTEST26 god-mode promo code is rejected', async () => {
  const res = await fetch(`${BASE}/api/market/promo`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ code: 'DEVTEST26' }),
  });
  assert.equal(res.status, 400);
});

test('Phase 1.5: wallet POST rejects client VIP toggle and reward rejects huge client credits', async () => {
  const vipRes = await fetch(`${BASE}/api/market/wallet`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ isFiveStarGeneral: true }),
  });
  assert.equal(vipRes.status, 403);

  const rewRes = await fetch(`${BASE}/api/market/reward`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ credits: 999999 }),
  });
  assert.equal(rewRes.status, 403);
});

test('Phase 2: Signed HttpOnly session isolates saves and blocks unauthenticated deletes', async () => {
  // Mint session A
  const sessRes = await fetch(`${BASE}/api/auth/session`);
  assert.equal(sessRes.status, 200);
  const cookieA = extractCookie(sessRes);
  assert.ok(cookieA.startsWith('jat_session='), 'Expected jat_session cookie');
  const setCookieRaw = sessRes.headers.get('set-cookie') || '';
  assert.match(setCookieRaw, /HttpOnly/i);

  // Unauthenticated second browser cannot read save, delete save, or delete profile
  const noAuthSaveGet = await fetch(`${BASE}/api/save?cadetId=someone-else`);
  assert.equal(noAuthSaveGet.status, 401);

  const noAuthSaveDel = await fetch(`${BASE}/api/save?cadetId=someone-else`, { method: 'DELETE' });
  assert.equal(noAuthSaveDel.status, 401);

  const noAuthProfDel = await fetch(`${BASE}/api/profile?cadetId=someone-else`, { method: 'DELETE' });
  assert.equal(noAuthProfDel.status, 401);
});

test('Phase 3.1: Parallel promo hammering awards MARS2026 exactly once', async () => {
  const sessRes = await fetch(`${BASE}/api/auth/session`);
  const cookie = extractCookie(sessRes);

  const beforeWallet = await (await fetch(`${BASE}/api/market/wallet`, { headers: { cookie } })).json();
  const startBalance = beforeWallet.creditsBalance;

  const attempts = await Promise.all(
    Array.from({ length: 5 }, () =>
      fetch(`${BASE}/api/market/promo`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json', cookie },
        body: JSON.stringify({ code: 'MARS2026' }),
      }).then((r) => r.json())
    )
  );

  const successes = attempts.filter((a) => a.success === true);
  assert.equal(successes.length, 1, `Expected exactly 1 winner under parallel hammer, got ${successes.length}`);

  const afterWallet = await (await fetch(`${BASE}/api/market/wallet`, { headers: { cookie } })).json();
  assert.equal(afterWallet.creditsBalance, startBalance + 500);
});

test('Phase 4: Hand-forged perfect finalState is rejected by leaderboard', async () => {
  const sessRes = await fetch(`${BASE}/api/auth/session`);
  const cookie = extractCookie(sessRes);

  const forgedRes = await fetch(`${BASE}/api/leaderboard`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json', cookie },
    body: JSON.stringify({
      callsign: 'HACKER',
      finalState: {
        phase: 'victory',
        sol: 30,
        maxSol: 30,
        planetId: 'mars',
        difficulty: 'pioneer',
        power: 100,
        oxygen: 100,
        shielding: 100,
        morale: 100,
        score: 999999,
        telemetryHistory: [],
        log: [],
      },
    }),
  });
  assert.equal(forgedRes.status, 400);
});

test('Phase 5: Image proxy blocks disallowed hosts and omits wildcard CORS', async () => {
  const badRes = await fetch(`${BASE}/api/image-proxy?url=${encodeURIComponent('https://evil.example.com/x.jpg')}`);
  assert.equal(badRes.status, 403);
  assert.equal(badRes.headers.get('access-control-allow-origin'), null);
});
