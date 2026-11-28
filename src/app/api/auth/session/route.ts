import { NextResponse } from 'next/server';
import { getOrCreateSession, attachSessionCookie } from '@/lib/session';

export async function GET(request: Request) {
  const session = getOrCreateSession(request);
  const res = NextResponse.json({
    success: true,
    authenticated: true,
    publicHandle: session.publicHandle,
    astronautId: session.astronautId,
  });
  return attachSessionCookie(res, session);
}
