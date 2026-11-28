import { NextRequest, NextResponse } from 'next/server';
import https from 'node:https';

const ALLOWED_HOSTS = [
  'images-assets.nasa.gov',
  'images-api.nasa.gov',
  'mars.nasa.gov',
  'upload.wikimedia.org',
];

const MAX_IMAGE_BYTES = 10 * 1024 * 1024; // 10 MB hard cap
const MAX_REDIRECTS = 3;

function isAllowedImageUrl(rawUrl: string): URL | null {
  try {
    const parsed = new URL(rawUrl);
    if (parsed.protocol !== 'https:') return null;
    const host = parsed.hostname.toLowerCase();
    const ok = ALLOWED_HOSTS.some((h) => host === h || host.endsWith(`.${h}`));
    return ok ? parsed : null;
  } catch {
    return null;
  }
}

function detectImageMimeType(buf: Buffer): string | null {
  if (buf.length < 12) return null;
  // JPEG: FF D8 FF
  if (buf[0] === 0xff && buf[1] === 0xd8 && buf[2] === 0xff) return 'image/jpeg';
  // PNG: 89 50 4E 47 0D 0A 1A 0A
  if (buf[0] === 0x89 && buf[1] === 0x50 && buf[2] === 0x4e && buf[3] === 0x47) return 'image/png';
  // GIF: GIF87a / GIF89a
  if (buf[0] === 0x47 && buf[1] === 0x49 && buf[2] === 0x46 && buf[3] === 0x38) return 'image/gif';
  // WebP: RIFF....WEBP
  if (
    buf[0] === 0x52 && buf[1] === 0x49 && buf[2] === 0x46 && buf[3] === 0x46 &&
    buf[8] === 0x57 && buf[9] === 0x45 && buf[10] === 0x42 && buf[11] === 0x50
  ) {
    return 'image/webp';
  }
  return null;
}

export async function GET(req: NextRequest) {
  const url = req.nextUrl.searchParams.get('url');
  if (!url) {
    return new NextResponse('Missing url parameter', { status: 400 });
  }

  const initialParsed = isAllowedImageUrl(url);
  if (!initialParsed) {
    return new NextResponse('Unauthorized host or protocol', { status: 403 });
  }

  try {
    const { buffer, mimeType } = await new Promise<{ buffer: Buffer; mimeType: string }>((resolve, reject) => {
      const fetchUrl = (targetUrl: URL, redirectsRemaining: number) => {
        const request = https.get(targetUrl.toString(), { family: 4, timeout: 8000 }, (res) => {
          // Re-validate allowlist on EVERY redirect hop
          if (res.statusCode && res.statusCode >= 300 && res.statusCode < 400 && res.headers.location) {
            res.resume();
            if (redirectsRemaining <= 0) {
              reject(new Error('Too many redirects'));
              return;
            }
            const nextResolved = new URL(res.headers.location, targetUrl).toString();
            const nextAllowed = isAllowedImageUrl(nextResolved);
            if (!nextAllowed) {
              reject(new Error('Redirect target host is not allowed'));
              return;
            }
            fetchUrl(nextAllowed, redirectsRemaining - 1);
            return;
          }

          if (res.statusCode !== 200) {
            res.resume();
            reject(new Error(`Upstream returned ${res.statusCode}`));
            return;
          }

          const contentType = (res.headers['content-type'] || '').toLowerCase();
          if (contentType && !contentType.startsWith('image/')) {
            res.resume();
            reject(new Error('Upstream response is not an image'));
            return;
          }

          const contentLen = Number(res.headers['content-length'] || 0);
          if (Number.isFinite(contentLen) && contentLen > MAX_IMAGE_BYTES) {
            res.destroy();
            reject(new Error('Image exceeds maximum allowed size'));
            return;
          }

          const chunks: Buffer[] = [];
          let totalBytes = 0;

          res.on('data', (chunk: Buffer) => {
            totalBytes += chunk.length;
            if (totalBytes > MAX_IMAGE_BYTES) {
              res.destroy();
              reject(new Error('Image exceeds maximum allowed size'));
              return;
            }
            chunks.push(chunk);
          });

          res.on('end', () => {
            const full = Buffer.concat(chunks);
            const detectedMime = detectImageMimeType(full);
            if (!detectedMime) {
              reject(new Error('Payload failed image magic-byte verification'));
              return;
            }
            resolve({ buffer: full, mimeType: detectedMime });
          });

          res.on('error', reject);
        });

        request.on('error', reject);
        request.on('timeout', () => {
          request.destroy();
          reject(new Error('Request timed out'));
        });
      };

      fetchUrl(initialParsed, MAX_REDIRECTS);
    });

    return new NextResponse(new Uint8Array(buffer), {
      status: 200,
      headers: {
        'Content-Type': mimeType,
        'Cache-Control': 'public, max-age=604800, immutable',
        'X-Content-Type-Options': 'nosniff',
      },
    });
  } catch (err: unknown) {
    const message = err instanceof Error ? err.message : 'Unknown error';
    console.error('Image proxy error:', message);
    const status = message.includes('not allowed') ? 403 : 502;
    return new NextResponse(`Failed to fetch image: ${message}`, { status });
  }
}
