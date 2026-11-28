// ─── Cadet Profile API Route Handler (Session-Bound) ───
// All reads, updates, and destructive deletes are bound exclusively to the
// signed HttpOnly session cookie.

import { NextRequest, NextResponse } from 'next/server';
import { getCloudProfile, saveCloudProfile, deleteCadetCloudData, isNeonConfigured } from '@/lib/storageAdapter';
import { getSession, getOrCreateSession, attachSessionCookie } from '@/lib/session';
import type { CadetProfile } from '@/lib/types';

export async function GET(request: NextRequest) {
  try {
    const session = getSession(request);
    if (!session) {
      return NextResponse.json({ success: false, error: 'Authentication required' }, { status: 401 });
    }

    const profile = await getCloudProfile(session.playerId);
    if (!profile) {
      return NextResponse.json({ success: false, error: 'Profile not found' }, { status: 404 });
    }

    return NextResponse.json({
      success: true,
      profile: {
        ...profile,
        cadetId: session.publicHandle, // Never echo internal secret ID
        publicHandle: session.publicHandle,
      },
      isCloud: isNeonConfigured(),
    });
  } catch (err) {
    console.error('Error fetching cadet profile:', err);
    return NextResponse.json({ success: false, error: 'Failed to fetch cadet profile' }, { status: 500 });
  }
}

export async function POST(request: NextRequest) {
  try {
    const session = getOrCreateSession(request);
    const body = await request.json();
    const { profile } = body as { profile?: CadetProfile };

    if (!profile || !profile.callsign) {
      return attachSessionCookie(
        NextResponse.json({ success: false, error: 'Invalid profile payload' }, { status: 400 }),
        session
      );
    }

    // Bind profile exclusively to the session owner (ignore any client-supplied cadetId)
    const boundProfile: CadetProfile = {
      ...profile,
      cadetId: session.playerId,
      callsign: profile.callsign.trim().toUpperCase().slice(0, 16),
    };

    await saveCloudProfile(boundProfile);

    return attachSessionCookie(
      NextResponse.json({
        success: true,
        profile: {
          ...boundProfile,
          cadetId: session.publicHandle,
          publicHandle: session.publicHandle,
        },
        isCloud: isNeonConfigured(),
      }),
      session
    );
  } catch (err) {
    console.error('Error updating cadet profile:', err);
    return NextResponse.json({ success: false, error: 'Failed to save cadet profile' }, { status: 500 });
  }
}

export async function DELETE(request: NextRequest) {
  try {
    // Destructive route strictly requires an existing verified session cookie
    const session = getSession(request);
    if (!session) {
      return NextResponse.json(
        { success: false, error: 'Verified session required to delete profile' },
        { status: 401 }
      );
    }

    await deleteCadetCloudData(session.playerId);

    return NextResponse.json({
      success: true,
      message: `Cadet data for ${session.publicHandle} purged from cloud storage.`,
      isCloud: isNeonConfigured(),
    });
  } catch (err) {
    console.error('Error deleting cadet profile:', err);
    return NextResponse.json({ success: false, error: 'Failed to delete cadet data' }, { status: 500 });
  }
}
