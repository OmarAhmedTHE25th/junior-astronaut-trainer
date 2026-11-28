// ─── Junior Astronaut Mission Trainer – Zero-Copy Binary WebSocket Telemetry Client ───
// Connects directly to the C++20 Linux epoll jamt-engine daemon (ws.binaryType = "arraybuffer").
// Zero JSON.parse() on the hot path: decodes 16-byte PacketHeader, 64-byte AstronautTelemetryFrame,
// and 64-byte EngineMetricsPayload via DataView with Castagnoli CRC32C verification and
// automatic NACK retransmission recovery for NASA DONKI SEU bit-flip faults.

'use client';

import { useEffect, useState } from 'react';

export const PROTOCOL_MAGIC = 0x4a414d54; // "JAMT"

export const enum Opcode {
  TelemetryFrame = 0x0001,
  BRSectorDelta = 0x0002,
  WalTradeRecord = 0x0003,
  CommandOpCard = 0x0004,
  SeekTick = 0x0005,
  SeekTickReply = 0x0006,
  NackRetransmit = 0x0007,
  EngineMetrics = 0x0008,
  DonkiHazardEvent = 0x0009,
  Ping = 0x000a,
  Pong = 0x000b,
  UartOverride = 0x000c,
  AuthTicket = 0x000d,
}

export interface DecodedTelemetryFrame {
  tick: number;
  timestampNs: bigint;
  astronautId: number;
  score: number;
  power: number;
  oxygen: number;
  shielding: number;
  morale: number;
  sol: number;
  debuffFlags: number;
  deltaMask: number;
  sectorX: number;
  sectorY: number;
  stormLevel: number;
  alive: boolean;
  planetId: number;
  seq: number;
  crc32c: number;
}

export interface DecodedEngineMetrics {
  tick: number;
  p50TickNs: number;
  p99TickNs: number;
  p999TickNs: number;
  cmdRingDepth: number;
  cmdRingCapacity: number;
  activeAstronauts: number;
  mmapWriteOffset: number;
  walFdatasyncUs: number;
  seuFlipsInjected: number;
  seuNacksRecovered: number;
  pgQueueDepth: number;
  donkiStormLevel: number;
  uartConnected: boolean;
  connectedClients: number;
}

export interface BinaryTelemetrySnapshot {
  status: 'connected' | 'connecting' | 'offline';
  wsUrl: string;
  latestFrame: DecodedTelemetryFrame | null;
  latestSeekReply: DecodedTelemetryFrame | null;
  metrics: DecodedEngineMetrics | null;
  framesReceived: number;
  localSeuDetections: number;
  localNacksSent: number;
  lastSeekLatencyMs: number | null;
}

// ── Castagnoli CRC32C (poly 0x82F63B78) — bit-identical to C++20 SSE4.2 _mm_crc32_u64 ──
const CRC32C_TABLE = new Uint32Array(256);
for (let i = 0; i < 256; i++) {
  let c = i;
  for (let j = 0; j < 8; j++) {
    c = (c & 1) !== 0 ? (c >>> 1) ^ 0x82f63b78 : c >>> 1;
  }
  CRC32C_TABLE[i] = c >>> 0;
}

export function crc32c(bytes: Uint8Array, offset = 0, length = bytes.length - offset): number {
  let crc = 0xffffffff;
  const end = offset + length;
  for (let i = offset; i < end; i++) {
    crc = (crc >>> 8) ^ CRC32C_TABLE[(crc ^ bytes[i]) & 0xff];
  }
  return (crc ^ 0xffffffff) >>> 0;
}

export function decodeTelemetryFrame(view: DataView, byteOffset: number): DecodedTelemetryFrame {
  const tick = Number(view.getBigUint64(byteOffset + 0, true));
  const timestampNs = view.getBigUint64(byteOffset + 8, true);
  const astronautId = view.getUint32(byteOffset + 16, true);
  const score = view.getUint32(byteOffset + 20, true);
  const power = view.getInt32(byteOffset + 24, true) / 65536;
  const oxygen = view.getInt32(byteOffset + 28, true) / 65536;
  const shielding = view.getInt32(byteOffset + 32, true) / 65536;
  const morale = view.getInt32(byteOffset + 36, true) / 65536;
  const sol = view.getUint16(byteOffset + 40, true);
  const debuffFlags = view.getUint16(byteOffset + 42, true);
  const deltaMask = view.getUint16(byteOffset + 44, true);
  const sectorX = view.getUint8(byteOffset + 46);
  const sectorY = view.getUint8(byteOffset + 47);
  const stormLevel = view.getUint8(byteOffset + 48);
  const alive = view.getUint8(byteOffset + 49) !== 0;
  const planetId = view.getUint8(byteOffset + 50);
  const seq = view.getUint32(byteOffset + 52, true);
  const crc = view.getUint32(byteOffset + 56, true);

  return {
    tick,
    timestampNs,
    astronautId,
    score,
    power,
    oxygen,
    shielding,
    morale,
    sol,
    debuffFlags,
    deltaMask,
    sectorX,
    sectorY,
    stormLevel,
    alive,
    planetId,
    seq,
    crc32c: crc,
  };
}

export function decodeEngineMetrics(view: DataView, byteOffset: number): DecodedEngineMetrics {
  return {
    tick: Number(view.getBigUint64(byteOffset + 0, true)),
    p50TickNs: view.getUint32(byteOffset + 8, true),
    p99TickNs: view.getUint32(byteOffset + 12, true),
    p999TickNs: view.getUint32(byteOffset + 16, true),
    cmdRingDepth: view.getUint32(byteOffset + 20, true),
    cmdRingCapacity: view.getUint32(byteOffset + 24, true),
    activeAstronauts: view.getUint32(byteOffset + 28, true),
    mmapWriteOffset: Number(view.getBigUint64(byteOffset + 32, true)),
    walFdatasyncUs: view.getUint32(byteOffset + 40, true),
    seuFlipsInjected: view.getUint32(byteOffset + 44, true),
    seuNacksRecovered: view.getUint32(byteOffset + 48, true),
    pgQueueDepth: view.getUint32(byteOffset + 52, true),
    donkiStormLevel: view.getUint8(byteOffset + 56),
    uartConnected: view.getUint8(byteOffset + 57) !== 0,
    connectedClients: view.getUint16(byteOffset + 58, true),
  };
}

function buildPacket(opcode: Opcode, seq: number, payload: Uint8Array): ArrayBuffer {
  const buf = new ArrayBuffer(16 + payload.byteLength);
  const view = new DataView(buf);
  view.setUint32(0, PROTOCOL_MAGIC, true);
  view.setUint16(4, opcode, true);
  view.setUint16(6, payload.byteLength, true);
  view.setUint32(8, seq, true);
  view.setUint32(12, crc32c(payload), true);
  new Uint8Array(buf, 16).set(payload);
  return buf;
}

type Listener = (snapshot: BinaryTelemetrySnapshot) => void;

export class BinaryTelemetryClient {
  private ws: WebSocket | null = null;
  private reconnectTimer: ReturnType<typeof setTimeout> | null = null;
  private listeners = new Set<Listener>();
  private txSeq = 0;
  private seekSentAtMs = 0;
  private destroyed = false;

  private snapshot: BinaryTelemetrySnapshot;

  constructor(wsUrl?: string) {
    const resolvedUrl =
      wsUrl ||
      (typeof process !== 'undefined' && process.env.NEXT_PUBLIC_ENGINE_WS_URL) ||
      'ws://127.0.0.1:8080';

    this.snapshot = {
      status: 'offline',
      wsUrl: resolvedUrl,
      latestFrame: null,
      latestSeekReply: null,
      metrics: null,
      framesReceived: 0,
      localSeuDetections: 0,
      localNacksSent: 0,
      lastSeekLatencyMs: null,
    };
  }

  public getSnapshot(): BinaryTelemetrySnapshot {
    return this.snapshot;
  }

  public isConnected(): boolean {
    return this.snapshot.status === 'connected';
  }

  public subscribe(listener: Listener): () => void {
    this.listeners.add(listener);
    listener(this.snapshot);
    if (!this.ws && !this.reconnectTimer && typeof window !== 'undefined') {
      this.connect();
    }
    return () => {
      this.listeners.delete(listener);
    };
  }

  private emit(): void {
    const copy = { ...this.snapshot };
    for (const fn of this.listeners) {
      fn(copy);
    }
  }

  public connect(): void {
    if (typeof window === 'undefined' || this.destroyed) return;
    if (this.ws && (this.ws.readyState === WebSocket.OPEN || this.ws.readyState === WebSocket.CONNECTING)) {
      return;
    }

    this.snapshot.status = 'connecting';
    this.emit();

    try {
      const ws = new WebSocket(this.snapshot.wsUrl);
      ws.binaryType = 'arraybuffer';
      this.ws = ws;

      ws.onopen = () => {
        if (this.ws !== ws) return;
        this.snapshot.status = 'connected';
        this.emit();
        void this.authenticateConnection();
      };

      ws.onmessage = (ev: MessageEvent) => {
        if (ev.data instanceof ArrayBuffer) {
          this.handleBinaryBuffer(ev.data);
        }
      };

      ws.onerror = () => {
        // Handled cleanly in onclose with backoff reconnect
      };

      ws.onclose = () => {
        if (this.ws === ws) {
          this.ws = null;
        }
        this.snapshot.status = 'offline';
        this.emit();
        if (!this.destroyed && this.listeners.size > 0 && !this.reconnectTimer) {
          this.reconnectTimer = setTimeout(() => {
            this.reconnectTimer = null;
            this.connect();
          }, 4000);
        }
      };
    } catch {
      this.snapshot.status = 'offline';
      this.emit();
    }
  }

  private handleBinaryBuffer(buf: ArrayBuffer): void {
    if (buf.byteLength < 16) return;
    const view = new DataView(buf);
    const magic = view.getUint32(0, true);
    if (magic !== PROTOCOL_MAGIC) return;

    const opcode = view.getUint16(4, true) as Opcode;
    const payloadLen = view.getUint16(6, true);
    if (buf.byteLength < 16 + payloadLen) return;

    const bytes = new Uint8Array(buf);

    if (opcode === Opcode.TelemetryFrame && payloadLen === 64) {
      // Verify 64-byte frame internal Castagnoli CRC32C over bytes [0..56)
      const computed = crc32c(bytes, 16, 56);
      const expected = view.getUint32(16 + 56, true);
      const seq = view.getUint32(16 + 52, true);

      if (computed !== expected) {
        // DONKI G3-G4 Single-Event Upset (SEU) bit-flip detected!
        this.snapshot.localSeuDetections += 1;
        this.sendNack(seq, computed);
        this.emit();
        return;
      }

      this.snapshot.latestFrame = decodeTelemetryFrame(view, 16);
      this.snapshot.framesReceived += 1;
      this.emit();
    } else if (opcode === Opcode.SeekTickReply && payloadLen === 64) {
      const computed = crc32c(bytes, 16, 56);
      const expected = view.getUint32(16 + 56, true);
      if (computed === expected) {
        this.snapshot.latestSeekReply = decodeTelemetryFrame(view, 16);
        if (this.seekSentAtMs > 0) {
          this.snapshot.lastSeekLatencyMs = Number((performance.now() - this.seekSentAtMs).toFixed(3));
        }
        this.emit();
      }
    } else if (opcode === Opcode.EngineMetrics && payloadLen === 64) {
      const computed = crc32c(bytes, 16, 60);
      const expected = view.getUint32(16 + 60, true);
      if (computed === expected) {
        this.snapshot.metrics = decodeEngineMetrics(view, 16);
        this.emit();
      }
    }
  }

  private async authenticateConnection(): Promise<void> {
    if (!this.ws || this.ws.readyState !== WebSocket.OPEN) return;
    try {
      const res = await fetch('/api/auth/engine-ticket', { credentials: 'same-origin' });
      if (!res.ok) return;
      const data = (await res.json()) as { success?: boolean; ticketHex?: string };
      if (!data.success || !data.ticketHex || data.ticketHex.length !== 56) return;
      if (!this.ws || this.ws.readyState !== WebSocket.OPEN) return;
      const payload = new Uint8Array(28);
      for (let i = 0; i < 28; i++) {
        payload[i] = parseInt(data.ticketHex.slice(i * 2, i * 2 + 2), 16);
      }
      this.ws.send(buildPacket(Opcode.AuthTicket, ++this.txSeq, payload));
    } catch {
      // Non-fatal: read-only telemetry still streams without command auth
    }
  }

  public sendNack(badSeq: number, computedCrc: number): void {
    if (!this.ws || this.ws.readyState !== WebSocket.OPEN) return;
    const payload = new Uint8Array(8);
    const dv = new DataView(payload.buffer);
    dv.setUint32(0, badSeq, true);
    dv.setUint32(4, computedCrc, true);
    this.ws.send(buildPacket(Opcode.NackRetransmit, ++this.txSeq, payload));
    this.snapshot.localNacksSent += 1;
  }

  public sendSeekTick(targetTick: number, astronautId = 0): void {
    if (!this.ws || this.ws.readyState !== WebSocket.OPEN) return;
    const payload = new Uint8Array(16);
    const dv = new DataView(payload.buffer);
    dv.setBigUint64(0, BigInt(Math.max(1, Math.floor(targetTick))), true);
    dv.setUint32(8, astronautId, true);
    dv.setUint32(12, 0, true);
    this.seekSentAtMs = performance.now();
    this.ws.send(buildPacket(Opcode.SeekTick, ++this.txSeq, payload));
  }

  public sendOpCard(astronautId: number, cardIndex: number, specialtyId = 0, boostMask = 0): void {
    if (!this.ws || this.ws.readyState !== WebSocket.OPEN) return;
    const payload = new Uint8Array(8);
    const dv = new DataView(payload.buffer);
    dv.setUint32(0, astronautId, true);
    dv.setUint16(4, cardIndex, true);
    dv.setUint8(6, specialtyId);
    dv.setUint8(7, boostMask);
    this.ws.send(buildPacket(Opcode.CommandOpCard, ++this.txSeq, payload));
  }

  public destroy(): void {
    this.destroyed = true;
    if (this.reconnectTimer) {
      clearTimeout(this.reconnectTimer);
      this.reconnectTimer = null;
    }
    if (this.ws) {
      this.ws.close();
      this.ws = null;
    }
    this.listeners.clear();
  }
}

let singletonClient: BinaryTelemetryClient | null = null;

export function getBinaryTelemetryClient(): BinaryTelemetryClient {
  if (!singletonClient) {
    singletonClient = new BinaryTelemetryClient();
  }
  return singletonClient;
}

export function useBinaryTelemetry(): {
  snapshot: BinaryTelemetrySnapshot;
  seekTick: (targetTick: number) => void;
  sendOpCard: (cardIndex: number, specialtyId?: number, boostMask?: number) => void;
  reconnect: () => void;
} {
  const client = getBinaryTelemetryClient();
  const [snapshot, setSnapshot] = useState<BinaryTelemetrySnapshot>(() => client.getSnapshot());

  useEffect(() => {
    return client.subscribe(setSnapshot);
  }, [client]);

  return {
    snapshot,
    seekTick: (targetTick: number) => client.sendSeekTick(targetTick, 0),
    sendOpCard: (cardIndex: number, specialtyId = 0, boostMask = 0) =>
      client.sendOpCard(0, cardIndex, specialtyId, boostMask),
    reconnect: () => client.connect(),
  };
}
