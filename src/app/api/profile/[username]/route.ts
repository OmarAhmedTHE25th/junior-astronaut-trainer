import { NextResponse } from 'next/server';
import { getOrCreateCommanderProfile } from '@/lib/battleRoyale';
import { toPublicHandle } from '@/lib/session';

export async function GET(
  _request: Request,
  context: { params: Promise<{ username: string }> }
) {
  try {
    const { username } = await context.params;
    const cleanUser = decodeURIComponent(username || '').trim();
    const lookupKey = `pub-${cleanUser.toLowerCase().replace(/[^a-z0-9]/g, '-')}`;
    const profile = await getOrCreateCommanderProfile(lookupKey, cleanUser);

    // Strip internal playerId from public commander pages; expose publicHandle instead
    const { playerId: _redacted, ...publicFields } = profile;
    void _redacted;

    return NextResponse.json({
      success: true,
      profile: {
        ...publicFields,
        publicHandle: toPublicHandle(lookupKey, profile.username),
      },
    });
  } catch (err) {
    const message = err instanceof Error ? err.message : 'Failed to fetch commander profile';
    return NextResponse.json({ success: false, error: message }, { status: 500 });
  }
}
