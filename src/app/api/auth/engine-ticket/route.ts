import { NextResponse } from 'next/server';
import { getOrCreateSession, attachSessionCookie, issueEngineAuthTicket } from '@/lib/session';

export async function GET(request: Request) {
  const session = getOrCreateSession(request);
  const ticket = issueEngineAuthTicket(session, 60);
  const res = NextResponse.json({
    success: true,
    ...ticket,
  });
  return attachSessionCookie(res, session);
}
