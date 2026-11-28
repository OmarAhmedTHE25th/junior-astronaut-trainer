// ─── Cloud Auto-Save API Route Handler (Session-Bound) ───

import { NextRequest, NextResponse } from 'next/server';
import { getActiveMission, saveActiveMission, deleteActiveMission } from '@/lib/storageAdapter';
import { getSession, getOrCreateSession, attachSessionCookie } from '@/lib/session';
import type { GameState } from '@/lib/types';

export async function GET(request: NextRequest) {
  try {
    const session = getSession(request);
    if (!session) {
      return NextResponse.json({ success: false, error: 'Authentication required' }, { status: 401 });
    }

    const save = await getActiveMission(session.playerId);
    return NextResponse.json({ success: true, save });
  } catch {
    return NextResponse.json({ success: false, error: 'Failed to fetch save' }, { status: 500 });
  }
}

export async function POST(request: NextRequest) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const { state } = body as { state?: GameState };

    if (!state) {
      return attachSessionCookie(
        NextResponse.json({ success: false, error: 'Missing state' }, { status: 400 }),
        session
      );
    }

    await saveActiveMission(session.playerId, state);
    return attachSessionCookie(NextResponse.json({ success: true }), session);
  } catch {
    return NextResponse.json({ success: false, error: 'Failed to auto-save' }, { status: 500 });
  }
}

export async function DELETE(request: NextRequest) {
  try {
    const session = getSession(request);
    if (!session) {
      return NextResponse.json(
        { success: false, error: 'Verified session required to delete save' },
        { status: 401 }
      );
    }

    await deleteActiveMission(session.playerId);
    return NextResponse.json({ success: true });
  } catch {
    return NextResponse.json({ success: false, error: 'Failed to delete save' }, { status: 500 });
  }
}
