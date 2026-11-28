// ─── Signed HttpOnly Session Identity & Engine Ticket Authority ───
// Provides cryptographically signed, tamper-proof anonymous player sessions.
// Player IDs are derived exclusively from the verified HttpOnly cookie and
// NEVER accepted from request bodies or query strings.

import crypto from 'node:crypto';
import { NextResponse } from 'next/server';

export const SESSION_COOKIE_NAME = 'jat_session';
const SESSION_MAX_AGE_SECONDS = 60 * 60 * 24 * 30; // 30 days

export interface PlayerSession {
  playerId: string;
  publicHandle: string;
  astronautId: number;
  issuedAt: number;
  isNew: boolean;
}

function getSessionSecret(): string {
  const envSecret = process.env.SESSION_SECRET || process.env.ENGINE_AUTH_SECRET;
  if (envSecret && envSecret.length >= 16) {
    return envSecret;
  }
  if (process.env.NODE_ENV === 'production') {
    throw new Error('SESSION_SECRET environment variable must be set in production (min 16 chars)');
  }
  // Deterministic local dev secret only — never used in production
  return 'jat-local-dev-only-session-secret-do-not-use-in-prod';
}

function hmacSign(payloadB64: string, secret: string): string {
  return crypto.createHmac('sha256', secret).update(payloadB64).digest('base64url');
}

function deriveAstronautId(playerId: string): number {
  const hash = crypto.createHash('sha256').update(playerId).digest();
  // Map deterministically into 0..999 slot range for jamt-engine
  return hash.readUInt32LE(0) % 1000;
}

function derivePublicHandle(playerId: string): string {
  const tag = crypto.createHash('sha256').update(`handle:${playerId}`).digest('hex').slice(0, 6).toUpperCase();
  return `CDR-${tag}`;
}

export function encodeSessionToken(session: Omit<PlayerSession, 'isNew'>): string {
  const payload = JSON.stringify({
    p: session.playerId,
    h: session.publicHandle,
    a: session.astronautId,
    i: session.issuedAt,
  });
  const payloadB64 = Buffer.from(payload, 'utf8').toString('base64url');
  const sig = hmacSign(payloadB64, getSessionSecret());
  return `${payloadB64}.${sig}`;
}

export function verifySessionToken(token: string | undefined | null): PlayerSession | null {
  if (!token || typeof token !== 'string') return null;
  const dotIdx = token.indexOf('.');
  if (dotIdx <= 0 || dotIdx === token.length - 1) return null;

  const payloadB64 = token.slice(0, dotIdx);
  const sig = token.slice(dotIdx + 1);

  let expectedSig: string;
  try {
    expectedSig = hmacSign(payloadB64, getSessionSecret());
  } catch {
    return null;
  }

  const sigBuf = Buffer.from(sig, 'utf8');
  const expBuf = Buffer.from(expectedSig, 'utf8');
  if (sigBuf.length !== expBuf.length || !crypto.timingSafeEqual(sigBuf, expBuf)) {
    return null;
  }

  try {
    const parsed = JSON.parse(Buffer.from(payloadB64, 'base64url').toString('utf8')) as {
      p?: string;
      h?: string;
      a?: number;
      i?: number;
    };
    if (!parsed.p || typeof parsed.p !== 'string' || !parsed.p.startsWith('usr_')) {
      return null;
    }
    return {
      playerId: parsed.p,
      publicHandle: typeof parsed.h === 'string' ? parsed.h : derivePublicHandle(parsed.p),
      astronautId: typeof parsed.a === 'number' ? parsed.a : deriveAstronautId(parsed.p),
      issuedAt: typeof parsed.i === 'number' ? parsed.i : Date.now(),
      isNew: false,
    };
  } catch {
    return null;
  }
}

export function parseCookieHeader(cookieHeader: string | null, name: string): string | null {
  if (!cookieHeader) return null;
  const parts = cookieHeader.split(';');
  for (const part of parts) {
    const trimmed = part.trim();
    if (trimmed.startsWith(`${name}=`)) {
      return decodeURIComponent(trimmed.slice(name.length + 1));
    }
  }
  return null;
}

/** Read and verify existing signed session without creating one (use for DELETE/protected ops). */
export function getSession(request: Request): PlayerSession | null {
  const token = parseCookieHeader(request.headers.get('cookie'), SESSION_COOKIE_NAME);
  return verifySessionToken(token);
}

/** Read existing signed session, or mint a new anonymous cryptographic identity. */
export function getOrCreateSession(request: Request): PlayerSession {
  const existing = getSession(request);
  if (existing) {
    return existing;
  }

  const playerId = `usr_${crypto.randomBytes(16).toString('hex')}`;
  return {
    playerId,
    publicHandle: derivePublicHandle(playerId),
    astronautId: deriveAstronautId(playerId),
    issuedAt: Date.now(),
    isNew: true,
  };
}

/** Attach signed HttpOnly cookie to a NextResponse if the session was newly minted. */
export function attachSessionCookie<T>(response: NextResponse<T>, session: PlayerSession): NextResponse<T> {
  if (!session.isNew) return response;

  const token = encodeSessionToken({
    playerId: session.playerId,
    publicHandle: session.publicHandle,
    astronautId: session.astronautId,
    issuedAt: session.issuedAt,
  });

  response.cookies.set({
    name: SESSION_COOKIE_NAME,
    value: token,
    httpOnly: true,
    sameSite: 'lax',
    secure: process.env.NODE_ENV === 'production',
    path: '/',
    maxAge: SESSION_MAX_AGE_SECONDS,
  });

  return response;
}

/**
 * Issue a short-lived (60s) signed ticket for the C++20 jamt-engine WebSocket gateway,
 * binding the connection to the session's authorized astronaut_id.
 * Format (32 bytes raw binary or hex): astronautId(4B LE) | expiresUnix(8B LE) | hmacSha256_trunc16(16B)
 */
export function issueEngineAuthTicket(session: PlayerSession, ttlSeconds = 60): {
  astronautId: number;
  expiresAt: number;
  ticketHex: string;
} {
  const secret = process.env.ENGINE_AUTH_SECRET || getSessionSecret();
  const expiresAt = Math.floor(Date.now() / 1000) + ttlSeconds;

  const payload = Buffer.alloc(12);
  payload.writeUInt32LE(session.astronautId >>> 0, 0);
  payload.writeBigUInt64LE(BigInt(expiresAt), 4);

  const mac = crypto.createHmac('sha256', secret).update(payload).digest().subarray(0, 16);
  const ticket = Buffer.concat([payload, mac]); // 28 bytes exact

  return {
    astronautId: session.astronautId,
    expiresAt,
    ticketHex: ticket.toString('hex'),
  };
}

/** Public-safe handle helper so internal playerIds never leak on leaderboards/profiles. */
export function toPublicHandle(rawId: string, callsign?: string): string {
  if (callsign && callsign.trim().length > 0) {
    return callsign.trim().toUpperCase().slice(0, 16);
  }
  return derivePublicHandle(rawId);
}
