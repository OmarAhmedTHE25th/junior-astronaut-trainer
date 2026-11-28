'use client';

import React, { useState } from 'react';
import { useBinaryTelemetry } from '@/lib/binaryTelemetryClient';

interface SystemsTelemetryDrawerProps {
  isOpen: boolean;
  onClose: () => void;
}

function formatNsToUs(ns: number): string {
  return `${(ns / 1000).toFixed(1)} µs`;
}

function formatBytes(bytes: number): string {
  if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
  if (bytes >= 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${bytes} B`;
}

export default function SystemsTelemetryDrawer({ isOpen, onClose }: SystemsTelemetryDrawerProps) {
  const { snapshot, seekTick, reconnect } = useBinaryTelemetry();
  const [seekInput, setSeekInput] = useState<string>('10');

  if (!isOpen) return null;

  const m = snapshot.metrics;
  const f = snapshot.latestFrame;
  const isLive = snapshot.status === 'connected';
  const ringPct =
    m && m.cmdRingCapacity > 0
      ? Math.min(100, Math.round((m.cmdRingDepth / m.cmdRingCapacity) * 100))
      : 0;
  const p99Pass = m ? m.p99TickNs < 1_000_000 : true;

  return (
    <section
      aria-label="C++20 Systems Telemetry Drawer"
      className="w-full bg-[#070B1A]/98 border-b border-cyan-500/40 px-3 sm:px-5 py-3 z-30 shadow-2xl shadow-black/60 font-mono text-xs text-slate-200"
    >
      <div className="max-w-7xl mx-auto space-y-3">
        {/* Top Status Row */}
        <div className="flex flex-wrap items-center justify-between gap-2 border-b border-white/10 pb-2">
          <div className="flex items-center gap-2.5">
            <span
              className={`w-2.5 h-2.5 rounded-full ${
                isLive
                  ? 'bg-emerald-400 animate-pulse shadow-[0_0_8px_#34d399]'
                  : snapshot.status === 'connecting'
                  ? 'bg-amber-400 animate-ping'
                  : 'bg-slate-500'
              }`}
            />
            <span className="font-heading font-extrabold text-cyan-300 tracking-wider uppercase text-xs sm:text-sm">
              JAMT-ENGINE // C++20 LINUX EPOLL TELEMETRY
            </span>
            <span
              className={`px-2 py-0.5 rounded text-[10px] font-bold uppercase border ${
                isLive
                  ? 'bg-emerald-500/15 text-emerald-300 border-emerald-400/40'
                  : 'bg-slate-800 text-slate-400 border-white/10'
              }`}
            >
              {isLive ? `LIVE • ${snapshot.wsUrl}` : `STANDBY • ${snapshot.wsUrl}`}
            </span>
          </div>

          <div className="flex items-center gap-2">
            {!isLive && (
              <button
                type="button"
                onClick={reconnect}
                className="px-2.5 py-1 rounded-lg bg-cyan-950/70 hover:bg-cyan-900/70 border border-cyan-400/40 text-cyan-200 text-[11px] font-bold cursor-pointer transition-colors"
              >
                ↻ Reconnect WS
              </button>
            )}
            <button
              type="button"
              onClick={onClose}
              className="px-2.5 py-1 rounded-lg bg-slate-800 hover:bg-slate-700 border border-white/15 text-slate-200 text-[11px] font-bold cursor-pointer transition-colors"
            >
              ✕ Collapse
            </button>
          </div>
        </div>

        {/* Metrics Grid */}
        <div className="grid grid-cols-2 md:grid-cols-3 lg:grid-cols-6 gap-2.5">
          {/* 1. Tick Latency Percentiles */}
          <div className="p-2.5 rounded-xl bg-[#0D132B] border border-cyan-500/25 space-y-1">
            <div className="flex items-center justify-between text-[10px] text-slate-400 uppercase">
              <span>SoA Tick Latency</span>
              <span className={p99Pass ? 'text-emerald-400 font-bold' : 'text-rose-400 font-bold'}>
                {p99Pass ? '<1ms' : 'HIGH'}
              </span>
            </div>
            <div className="text-sm font-bold text-cyan-300 tabular-nums">
              p99: {m ? formatNsToUs(m.p99TickNs) : '--'}
            </div>
            <div className="flex justify-between text-[10px] text-slate-400 tabular-nums">
              <span>p50: {m ? formatNsToUs(m.p50TickNs) : '--'}</span>
              <span>p99.9: {m ? formatNsToUs(m.p999TickNs) : '--'}</span>
            </div>
          </div>

          {/* 2. Lock-Free SPSC cmd_ring Occupancy */}
          <div className="p-2.5 rounded-xl bg-[#0D132B] border border-white/10 space-y-1">
            <div className="flex items-center justify-between text-[10px] text-slate-400 uppercase">
              <span>SPSC cmd_ring</span>
              <span className="text-cyan-300">{ringPct}%</span>
            </div>
            <div className="text-sm font-bold text-white tabular-nums">
              {m ? `${m.cmdRingDepth} / ${m.cmdRingCapacity}` : '-- / 65535'}
            </div>
            <div className="h-1.5 w-full rounded-full bg-black/60 overflow-hidden border border-white/10">
              <div
                className="h-full bg-cyan-400 transition-all duration-200"
                style={{ width: `${ringPct}%` }}
              />
            </div>
          </div>

          {/* 3. mmap Flight Recorder Offset */}
          <div className="p-2.5 rounded-xl bg-[#0D132B] border border-white/10 space-y-1">
            <div className="flex items-center justify-between text-[10px] text-slate-400 uppercase">
              <span>mmap Slab Offset</span>
              <span className="text-sky-300">64B/tick</span>
            </div>
            <div className="text-sm font-bold text-sky-300 tabular-nums">
              {m ? formatBytes(m.mmapWriteOffset) : '--'}
            </div>
            <div className="text-[10px] text-slate-400 tabular-nums">
              Tick #{m ? m.tick : f ? f.tick : 0} • {m ? m.activeAstronauts.toLocaleString() : '0'} units
            </div>
          </div>

          {/* 4. WAL fdatasync & PG Cold Queue */}
          <div className="p-2.5 rounded-xl bg-[#0D132B] border border-white/10 space-y-1">
            <div className="flex items-center justify-between text-[10px] text-slate-400 uppercase">
              <span>WAL fdatasync</span>
              <span className="text-emerald-300">CRC32C</span>
            </div>
            <div className="text-sm font-bold text-emerald-300 tabular-nums">
              {m ? `${m.walFdatasyncUs} µs` : '-- µs'}
            </div>
            <div className="text-[10px] text-slate-400 tabular-nums">
              PG Cold Queue: {m ? m.pgQueueDepth : 0}
            </div>
          </div>

          {/* 5. DONKI SEU Bit-Flip & CRC32C NACK Recovery */}
          <div className="p-2.5 rounded-xl bg-[#0D132B] border border-amber-500/30 space-y-1">
            <div className="flex items-center justify-between text-[10px] text-amber-300 uppercase">
              <span>DONKI SEU Chaos</span>
              <span className="px-1 rounded bg-amber-500/20 border border-amber-400/40 font-bold">
                G{m ? m.donkiStormLevel : 0}
              </span>
            </div>
            <div className="text-sm font-bold text-amber-300 tabular-nums">
              NACKs: {m ? m.seuNacksRecovered : snapshot.localNacksSent}
            </div>
            <div className="text-[10px] text-slate-400 tabular-nums">
              Flips: {m ? m.seuFlipsInjected : 0} • RX Det: {snapshot.localSeuDetections}
            </div>
          </div>

          {/* 6. Binary Wire Stats & Tiva-C UART Bridge */}
          <div className="p-2.5 rounded-xl bg-[#0D132B] border border-white/10 space-y-1">
            <div className="flex items-center justify-between text-[10px] text-slate-400 uppercase">
              <span>Wire &amp; TM4C123G</span>
              <span className={m?.uartConnected ? 'text-emerald-400 font-bold' : 'text-slate-500'}>
                {m?.uartConnected ? 'UART ON' : 'UART OFF'}
              </span>
            </div>
            <div className="text-sm font-bold text-white tabular-nums">
              {snapshot.framesReceived.toLocaleString()} frames
            </div>
            <div className="text-[10px] text-slate-400 tabular-nums">
              Clients: {m ? m.connectedClients : 0} • Zero-JSON
            </div>
          </div>
        </div>

        {/* Bottom O(log N) mmap SEEK_TICK Replay Bar */}
        <div className="flex flex-wrap items-center justify-between gap-2 pt-1 text-[11px]">
          <div className="flex items-center gap-2">
            <span className="text-cyan-400 font-bold uppercase">O(log N) SEEK_TICK Replay:</span>
            <input
              type="number"
              min={1}
              value={seekInput}
              onChange={(e) => setSeekInput(e.target.value)}
              className="w-24 px-2 py-1 rounded bg-black/60 border border-cyan-500/40 text-white font-mono text-xs focus:outline-none focus:border-cyan-300"
              aria-label="Target tick number for mmap replay"
            />
            <button
              type="button"
              disabled={!isLive}
              onClick={() => seekTick(Number(seekInput) || 1)}
              className={`px-3 py-1 rounded-lg font-bold border transition-colors ${
                isLive
                  ? 'bg-cyan-500/20 hover:bg-cyan-500/30 border-cyan-400/60 text-cyan-200 cursor-pointer'
                  : 'bg-slate-900 border-white/10 text-slate-500 cursor-not-allowed'
              }`}
            >
              Seek Mapped Slab
            </button>
          </div>

          <div className="text-slate-400 tabular-nums">
            {snapshot.latestSeekReply ? (
              <span className="text-emerald-300">
                ✓ Replay Tick #{snapshot.latestSeekReply.tick}: Pwr{' '}
                {snapshot.latestSeekReply.power.toFixed(1)}% / O2{' '}
                {snapshot.latestSeekReply.oxygen.toFixed(1)}% / Shld{' '}
                {snapshot.latestSeekReply.shielding.toFixed(1)}%
                {snapshot.lastSeekLatencyMs !== null ? ` (${snapshot.lastSeekLatencyMs} ms RTT)` : ''}
              </span>
            ) : (
              <span>
                {isLive
                  ? 'Binary WebSocket active (64-byte cache-line frames verified with Castagnoli CRC32C)'
                  : 'Start jamt-engine on port 8080 or set NEXT_PUBLIC_ENGINE_WS_URL to stream live kernel telemetry'}
              </span>
            )}
          </div>
        </div>
      </div>
    </section>
  );
}
