import { useEffect, useRef } from 'react';
import type { RenderProfile } from './types';

interface PlayfieldPreviewProps {
  profile: RenderProfile;
  keyCount: number;
  mode?: number;
  onKeyCountChange?: (k: number) => void;
}

function noteColorForColumn(col: number, keys: number): string {
  if (keys % 2 === 1 && col === Math.floor(keys / 2)) {
    return '#facc15'; // center yellow (5K/7K/9K)
  }
  const dist = Math.min(col, keys - 1 - col);
  return dist % 2 === 0 ? '#f1f5f9' : '#38bdf8';
}

export default function PlayfieldPreview({ profile, keyCount, mode = 3, onKeyCountChange }: PlayfieldPreviewProps) {
  const canvasRef = useRef<HTMLCanvasElement | null>(null);

  useEffect(() => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const ctx = canvas.getContext('2d');
    if (!ctx) return;

    const dpr = window.devicePixelRatio || 1;
    const cw = 540;
    const ch = Math.max(240, Math.round(cw * (profile.height / Math.max(1, profile.width))));
    const clampedCh = Math.min(340, ch);
    canvas.width = cw * dpr;
    canvas.height = clampedCh * dpr;
    canvas.style.height = `${clampedCh}px`;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);

    // 1. Background + BG Dim
    const bgGrad = ctx.createLinearGradient(0, 0, cw, clampedCh);
    bgGrad.addColorStop(0, '#1b2952');
    bgGrad.addColorStop(0.5, '#3b1d52');
    bgGrad.addColorStop(1, '#152238');
    ctx.fillStyle = bgGrad;
    ctx.fillRect(0, 0, cw, clampedCh);

    // Decorative diagonal background lines (to visualize BG Dim)
    ctx.save();
    ctx.strokeStyle = 'rgba(255,255,255,0.08)';
    ctx.lineWidth = 2;
    for (let i = -clampedCh; i < cw + clampedCh; i += 28) {
      ctx.beginPath();
      ctx.moveTo(i, 0);
      ctx.lineTo(i + clampedCh * 0.7, clampedCh);
      ctx.stroke();
    }
    ctx.restore();

    // Apply bg_dim overlay
    ctx.fillStyle = `rgba(6, 8, 14, ${Math.min(1, Math.max(0, profile.bg_dim))})`;
    ctx.fillRect(0, 0, cw, clampedCh);

    // =========================================================================
    // MODE 1: osu!taiko (Lazer Horizontal Playfield Preview)
    // =========================================================================
    if (mode === 1) {
      const trackH = Math.round(clampedCh * 0.29);
      const trackY = Math.round(clampedCh * 0.44 - trackH * 0.5);
      const drumW = Math.round(trackH * 1.15);
      const trackX = 14 + drumW;
      const trackW = cw - trackX - 10;
      const centerY = trackY + trackH * 0.5;
      const targetX = trackX + Math.round(trackH * 0.52);

      // Horizontal Track Background
      ctx.fillStyle = `rgba(12, 16, 28, ${Math.min(0.95, Math.max(0.35, profile.lane_opacity))})`;
      ctx.fillRect(trackX, trackY, trackW, trackH);

      // Subtle center guide line
      ctx.strokeStyle = 'rgba(255, 255, 255, 0.08)';
      ctx.lineWidth = 1;
      ctx.beginPath();
      ctx.moveTo(trackX, centerY);
      ctx.lineTo(trackX + trackW, centerY);
      ctx.stroke();

      // Track top & bottom borders (warm amber/slate accent)
      ctx.strokeStyle = 'rgba(251, 191, 36, 0.45)';
      ctx.lineWidth = 1.5;
      ctx.beginPath();
      ctx.moveTo(trackX, trackY);
      ctx.lineTo(trackX + trackW, trackY);
      ctx.moveTo(trackX, trackY + trackH);
      ctx.lineTo(trackX + trackW, trackY + trackH);
      ctx.stroke();

      // Barlines (measure ticks)
      ctx.strokeStyle = 'rgba(226, 232, 240, 0.22)';
      ctx.lineWidth = 1.25;
      for (const bx of [targetX + 58, targetX + 168, targetX + 278, targetX + 388]) {
        if (bx < trackX + trackW - 4) {
          ctx.beginPath();
          ctx.moveTo(bx, trackY + 3);
          ctx.lineTo(bx, trackY + trackH - 3);
          ctx.stroke();
        }
      }

      // Left Input Drum Housing
      ctx.fillStyle = 'rgba(15, 20, 34, 0.94)';
      ctx.strokeStyle = 'rgba(251, 191, 36, 0.55)';
      ctx.lineWidth = 1.5;
      ctx.fillRect(14, trackY, drumW, trackH);
      ctx.strokeRect(14, trackY, drumW, trackH);

      // Input Drum Graphic (Kat outer rim + Don inner halves)
      const drumCx = 14 + drumW * 0.5;
      const drumCy = centerY;
      const drumR = trackH * 0.37;

      // Kat outer ring (left/right blue halves)
      ctx.beginPath();
      ctx.arc(drumCx, drumCy, drumR, 0, Math.PI * 2);
      ctx.fillStyle = 'rgba(56, 189, 248, 0.28)';
      ctx.fill();
      ctx.lineWidth = 3;
      ctx.strokeStyle = '#38bdf8';
      ctx.stroke();

      // Don inner circle (warm coral/red)
      ctx.beginPath();
      ctx.arc(drumCx, drumCy, drumR * 0.66, 0, Math.PI * 2);
      ctx.fillStyle = 'rgba(249, 115, 22, 0.85)';
      ctx.fill();
      ctx.lineWidth = 1.5;
      ctx.strokeStyle = '#fef3c7';
      ctx.stroke();

      // Split divider on drum (L/R hands)
      ctx.strokeStyle = 'rgba(15, 23, 42, 0.85)';
      ctx.lineWidth = 2;
      ctx.beginPath();
      ctx.moveTo(drumCx, drumCy - drumR);
      ctx.lineTo(drumCx, drumCy + drumR);
      ctx.stroke();

      // Hit Target Ring
      const baseR = Math.max(12, trackH * 0.24);
      ctx.save();
      ctx.beginPath();
      ctx.arc(targetX, centerY, baseR + 5, 0, Math.PI * 2);
      ctx.strokeStyle = 'rgba(251, 191, 36, 0.30)';
      ctx.lineWidth = 4;
      ctx.stroke();
      ctx.beginPath();
      ctx.arc(targetX, centerY, baseR + 1, 0, Math.PI * 2);
      ctx.fillStyle = 'rgba(255, 255, 255, 0.08)';
      ctx.fill();
      ctx.strokeStyle = 'rgba(248, 250, 252, 0.85)';
      ctx.lineWidth = 2.2;
      ctx.stroke();
      ctx.restore();

      // Sample Drumroll (amber pill)
      const rollX0 = targetX + 296;
      const rollX1 = Math.min(trackX + trackW - 22, targetX + 372);
      if (rollX1 > rollX0 + 18) {
        const rollR = baseR * 0.82;
        ctx.fillStyle = 'rgba(245, 158, 11, 0.72)';
        ctx.strokeStyle = '#fef3c7';
        ctx.lineWidth = 2;
        ctx.beginPath();
        ctx.arc(rollX0, centerY, rollR, Math.PI * 0.5, Math.PI * 1.5);
        ctx.arc(rollX1, centerY, rollR, -Math.PI * 0.5, Math.PI * 0.5);
        ctx.closePath();
        ctx.fill();
        ctx.stroke();
      }

      // Sample Taiko Notes (Don, Kat, Strong Don, Strong Kat)
      const taikoNotes: Array<{ dx: number; type: 'don' | 'kat'; strong?: boolean }> = [
        { dx: 42, type: 'don' },
        { dx: 84, type: 'kat' },
        { dx: 132, type: 'don', strong: true },
        { dx: 184, type: 'kat' },
        { dx: 222, type: 'kat' },
        { dx: 262, type: 'kat', strong: true },
      ];

      for (const n of taikoNotes) {
        const nx = targetX + n.dx;
        if (nx > trackX + trackW - 10) continue;
        const r = n.strong ? baseR * 1.28 : baseR;
        const fill = n.type === 'don' ? '#ef4444' : '#38bdf8';
        const glow = n.type === 'don' ? 'rgba(249, 115, 22, 0.45)' : 'rgba(56, 189, 248, 0.45)';

        // Horizontal motion blur trail (rightward) if enabled
        if (profile.mb_enabled) {
          const steps = Math.min(7, Math.max(2, Math.round(profile.mb_samples / 2)));
          const trailLen = 12 + profile.mb_intensity * 26;
          for (let s = steps; s >= 1; s--) {
            const frac = s / steps;
            ctx.beginPath();
            ctx.arc(nx + trailLen * frac, centerY, r * 0.94, 0, Math.PI * 2);
            ctx.fillStyle = fill;
            ctx.globalAlpha = (1 - frac) * 0.25 * profile.mb_intensity + 0.04;
            ctx.fill();
          }
          ctx.globalAlpha = 1;
        }

        if (n.strong) {
          ctx.beginPath();
          ctx.arc(nx, centerY, r + 4, 0, Math.PI * 2);
          ctx.fillStyle = glow;
          ctx.fill();
        }

        ctx.beginPath();
        ctx.arc(nx, centerY, r, 0, Math.PI * 2);
        ctx.fillStyle = fill;
        ctx.fill();
        ctx.lineWidth = n.strong ? 2.6 : 2;
        ctx.strokeStyle = '#f8fafc';
        ctx.stroke();

        // Gloss highlight
        ctx.beginPath();
        ctx.arc(nx - r * 0.22, centerY - r * 0.22, r * 0.26, 0, Math.PI * 2);
        ctx.fillStyle = 'rgba(255, 255, 255, 0.32)';
        ctx.fill();
      }

      // Taiko Horizontal HP / Clear Gauge above track
      if (profile.show_hp_bar) {
        const hpW = Math.min(280, trackW * 0.72);
        const hpX = trackX;
        const hpY = trackY - 16;
        ctx.fillStyle = 'rgba(15, 23, 42, 0.85)';
        ctx.fillRect(hpX, hpY, hpW, 8);
        const hpGrad = ctx.createLinearGradient(hpX, 0, hpX + hpW, 0);
        hpGrad.addColorStop(0, '#f97316');
        hpGrad.addColorStop(0.75, '#facc15');
        hpGrad.addColorStop(1, '#4ade80');
        ctx.fillStyle = hpGrad;
        ctx.fillRect(hpX + 1, hpY + 1, (hpW - 2) * 0.84, 6);
        // 80% Clear threshold tick
        ctx.fillStyle = '#ffffff';
        ctx.fillRect(hpX + hpW * 0.8, hpY - 2, 1.5, 12);
      }

      // Score & Accuracy (Top-Right)
      if (profile.show_score_acc) {
        ctx.textAlign = 'right';
        ctx.fillStyle = '#f8fafc';
        ctx.font = 'bold 14px monospace';
        ctx.fillText('00842190', cw - 12, 22);
        ctx.fillStyle = '#fbbf24';
        ctx.font = 'bold 11px monospace';
        ctx.fillText('99.12%', cw - 12, 36);
        ctx.textAlign = 'left';
      }

      // UR Bar (Bottom-Center)
      if (profile.show_ur_bar) {
        const urW = 190;
        const urX = (cw - urW) * 0.5;
        const urY = clampedCh - 14;
        ctx.fillStyle = 'rgba(5, 8, 15, 0.78)';
        ctx.fillRect(urX - 4, urY - 7, urW + 8, 14);
        ctx.fillStyle = 'rgba(248, 113, 113, 0.8)';
        ctx.fillRect(urX, urY - 1.5, urW, 3);
        ctx.fillStyle = 'rgba(250, 204, 21, 0.88)';
        ctx.fillRect(urX + urW * 0.18, urY - 1.5, urW * 0.64, 3);
        ctx.fillStyle = 'rgba(56, 189, 248, 0.95)';
        ctx.fillRect(urX + urW * 0.34, urY - 1.5, urW * 0.32, 3);
        ctx.fillStyle = '#ffffff';
        ctx.fillRect(urX + urW * 0.5 - 1, urY - 6, 2, 12);
      }

      // Judgement Counter (Bottom-Right above watermark)
      if (profile.show_judgement_counter) {
        const rows: Array<[string, string, string]> = [
          ['GREAT', '#fbbf24', '512'],
          ['OK', '#38bdf8', '14'],
          ['MISS', '#f87171', '1'],
        ];
        if (profile.show_early_late) {
          rows.push(['EARLY', '#60a5fa', '6'], ['LATE', '#fb923c', '8']);
        }
        const jcW = 78;
        const jcH = rows.length * 13 + 10;
        const jcX = cw - jcW - 10;
        const jcY = clampedCh - jcH - 22;
        ctx.fillStyle = 'rgba(15, 23, 42, 0.82)';
        ctx.strokeStyle = 'rgba(251, 191, 36, 0.40)';
        ctx.lineWidth = 1;
        ctx.fillRect(jcX, jcY, jcW, jcH);
        ctx.strokeRect(jcX, jcY, jcW, jcH);
        ctx.font = 'bold 8.5px monospace';
        rows.forEach(([lbl, clr, val], idx) => {
          const ry = jcY + 12 + idx * 13;
          ctx.fillStyle = clr;
          ctx.textAlign = 'left';
          ctx.fillText(lbl, jcX + 6, ry);
          ctx.fillStyle = '#e2e8f0';
          ctx.textAlign = 'right';
          ctx.fillText(val, jcX + jcW - 6, ry);
        });
        ctx.textAlign = 'left';
      }

      // Key Overlay (Bottom-Left: K D D K)
      if (profile.show_key_overlay) {
        const koX = 10;
        const koY = clampedCh - 46;
        ctx.fillStyle = 'rgba(15, 23, 42, 0.82)';
        ctx.strokeStyle = 'rgba(251, 191, 36, 0.45)';
        ctx.fillRect(koX, koY, 88, 34);
        ctx.strokeRect(koX, koY, 88, 34);
        ctx.fillStyle = '#fbbf24';
        ctx.font = 'bold 9px monospace';
        ctx.fillText('KPS: 14.2', koX + 6, koY + 13);
        const keys = [
          { lbl: 'K', clr: '#38bdf8', on: false },
          { lbl: 'D', clr: '#ef4444', on: true },
          { lbl: 'D', clr: '#ef4444', on: false },
          { lbl: 'K', clr: '#38bdf8', on: true },
        ];
        keys.forEach((kItem, i) => {
          ctx.fillStyle = kItem.on ? kItem.clr : '#334155';
          ctx.fillRect(koX + 6 + i * 19, koY + 18, 16, 11);
          ctx.fillStyle = '#ffffff';
          ctx.font = 'bold 8px monospace';
          ctx.fillText(kItem.lbl, koX + 11 + i * 19, koY + 26.5);
        });
      }

      // Live PP & SR + Strain Graph (Top-Left)
      let topLeftY = 10;
      if (profile.show_pp_counter) {
        ctx.fillStyle = 'rgba(15, 23, 42, 0.84)';
        ctx.fillRect(10, topLeftY, 92, 34);
        ctx.fillStyle = '#f59e0b';
        ctx.fillRect(10, topLeftY, 3, 34);
        ctx.fillStyle = '#f8fafc';
        ctx.font = 'bold 11px monospace';
        ctx.fillText('318pp', 18, topLeftY + 14);
        ctx.fillStyle = '#fbbf24';
        ctx.font = 'bold 9px monospace';
        ctx.fillText('SR:5.42', 18, topLeftY + 28);
        topLeftY += 40;
      }
      if (profile.show_strain_graph) {
        ctx.fillStyle = 'rgba(15, 23, 42, 0.80)';
        ctx.fillRect(10, topLeftY, 92, 24);
        const bars = [0.28, 0.45, 0.52, 0.7, 0.88, 0.62, 0.78, 0.94, 0.66, 0.55, 0.82, 0.48, 0.6, 0.38];
        const bw = (92 - 8) / bars.length;
        bars.forEach((v, idx) => {
          const bh = Math.max(2, v * 16);
          ctx.fillStyle = idx < 8 ? (v > 0.78 ? '#f97316' : '#fbbf24') : 'rgba(100,116,139,0.5)';
          ctx.fillRect(14 + idx * bw, topLeftY + 20 - bh, Math.max(1, bw - 1), bh);
        });
        ctx.fillStyle = '#ffffff';
        ctx.fillRect(14 + 8 * bw, topLeftY + 3, 1.5, 18);
      }

      // Intro Card Badge
      if (profile.intro_duration > 0 && !profile.show_key_overlay) {
        const iy = clampedCh - 44;
        ctx.fillStyle = 'rgba(15, 23, 42, 0.86)';
        ctx.strokeStyle = 'rgba(251, 191, 36, 0.6)';
        ctx.lineWidth = 1;
        ctx.fillRect(10, iy, 136, 34);
        ctx.strokeRect(10, iy, 136, 34);
        ctx.fillStyle = '#f8fafc';
        ctx.font = 'bold 9px Inter, system-ui, sans-serif';
        ctx.fillText('Intro Card Active', 16, iy + 13);
        ctx.fillStyle = '#94a3b8';
        ctx.font = '8px monospace';
        ctx.fillText(`0.0s – ${profile.intro_duration.toFixed(1)}s • CJK`, 16, iy + 26);
      }

      // Watermark
      ctx.fillStyle = 'rgba(253, 230, 138, 0.8)';
      ctx.font = '9px monospace';
      ctx.textAlign = 'right';
      ctx.fillText(
        `TAIKO • ${profile.width}×${profile.height} @ ${profile.fps}fps${profile.mb_enabled ? ` • MB ${profile.mb_samples}x` : ''}`,
        cw - 10,
        clampedCh - 8,
      );
      ctx.textAlign = 'left';
      return;
    }

    // =========================================================================
    // MODE 2: osu!catch (Lazer 512x384 Aspect-Locked Playfield Preview)
    // =========================================================================
    if (mode === 2) {
      const pfH = Math.round(clampedCh * 0.80);
      const pfW = Math.round(pfH * (512 / 384));
      const pfX = Math.round((cw - pfW) * 0.5);
      const pfY = Math.round((clampedCh - pfH) * 0.52);

      // 512x384 Playfield Frame
      ctx.fillStyle = `rgba(10, 16, 26, ${Math.min(0.88, Math.max(0.28, profile.lane_opacity * 0.72))})`;
      ctx.fillRect(pfX, pfY, pfW, pfH);
      ctx.strokeStyle = 'rgba(52, 211, 153, 0.45)';
      ctx.lineWidth = 1.5;
      ctx.strokeRect(pfX, pfY, pfW, pfH);

      // Subtle 512x384 label in top-right of playfield box
      ctx.fillStyle = 'rgba(110, 231, 183, 0.55)';
      ctx.font = 'bold 8px monospace';
      ctx.textAlign = 'right';
      ctx.fillText('512×384', pfX + pfW - 6, pfY + 12);
      ctx.textAlign = 'left';

      // Juice Stream Droplets (curved trail)
      const droplets = [
        { u: 0.28, v: 0.24 },
        { u: 0.32, v: 0.31 },
        { u: 0.37, v: 0.38 },
        { u: 0.42, v: 0.45 },
        { u: 0.46, v: 0.52 },
      ];
      ctx.strokeStyle = 'rgba(52, 211, 153, 0.24)';
      ctx.lineWidth = 2;
      ctx.beginPath();
      droplets.forEach((d, i) => {
        const dx = pfX + d.u * pfW;
        const dy = pfY + d.v * pfH;
        if (i === 0) ctx.moveTo(dx, dy);
        else ctx.lineTo(dx, dy);
      });
      ctx.stroke();

      for (const d of droplets) {
        const dx = pfX + d.u * pfW;
        const dy = pfY + d.v * pfH;
        ctx.beginPath();
        ctx.arc(dx, dy, 3.8, 0, Math.PI * 2);
        ctx.fillStyle = '#6ee7b7';
        ctx.fill();
        ctx.strokeStyle = 'rgba(255,255,255,0.65)';
        ctx.lineWidth = 0.8;
        ctx.stroke();
      }

      // Falling Fruits (including a HyperDash red-glow fruit)
      const fruits: Array<{ u: number; v: number; color: string; hyper?: boolean }> = [
        { u: 0.26, v: 0.18, color: '#34d399' },
        { u: 0.50, v: 0.58, color: '#fbbf24' },
        { u: 0.78, v: 0.34, color: '#f43f5e', hyper: true }, // HyperDash Fruit
        { u: 0.66, v: 0.16, color: '#a78bfa' },
        { u: 0.18, v: 0.46, color: '#38bdf8' },
      ];
      const fruitR = Math.max(8, pfH * 0.044);

      for (const f of fruits) {
        const fx = pfX + f.u * pfW;
        const fy = pfY + f.v * pfH;

        // Vertical motion blur trail if enabled
        if (profile.mb_enabled) {
          const steps = Math.min(7, Math.max(2, Math.round(profile.mb_samples / 2)));
          const trailLen = 10 + profile.mb_intensity * 22;
          for (let s = steps; s >= 1; s--) {
            const frac = s / steps;
            ctx.beginPath();
            ctx.arc(fx, fy - trailLen * frac, fruitR * 0.9, 0, Math.PI * 2);
            ctx.fillStyle = f.hyper ? '#ef4444' : f.color;
            ctx.globalAlpha = (1 - frac) * 0.25 * profile.mb_intensity + 0.04;
            ctx.fill();
          }
          ctx.globalAlpha = 1;
        }

        // HyperDash Red Glow Aura
        if (f.hyper) {
          const hGrad = ctx.createRadialGradient(fx, fy, fruitR * 0.7, fx, fy, fruitR * 1.9);
          hGrad.addColorStop(0, 'rgba(239, 68, 68, 0.75)');
          hGrad.addColorStop(1, 'rgba(239, 68, 68, 0)');
          ctx.fillStyle = hGrad;
          ctx.beginPath();
          ctx.arc(fx, fy, fruitR * 1.9, 0, Math.PI * 2);
          ctx.fill();
        }

        ctx.beginPath();
        ctx.arc(fx, fy, fruitR, 0, Math.PI * 2);
        ctx.fillStyle = f.color;
        ctx.fill();
        ctx.lineWidth = f.hyper ? 2.4 : 1.6;
        ctx.strokeStyle = f.hyper ? '#fca5a5' : '#f8fafc';
        ctx.stroke();

        // Highlight dot
        ctx.beginPath();
        ctx.arc(fx - fruitR * 0.28, fy - fruitR * 0.28, fruitR * 0.24, 0, Math.PI * 2);
        ctx.fillStyle = 'rgba(255, 255, 255, 0.45)';
        ctx.fill();
      }

      // Catcher Plate + Stacked Fruits at bottom of playfield
      const plateW = Math.round(pfW * 0.22);
      const plateH = 7;
      const plateCx = pfX + pfW * 0.50;
      const plateY = pfY + pfH - 26;

      // Stacked caught fruits resting on plate
      const stacked = [
        { dx: -plateW * 0.22, dy: -fruitR * 0.78, color: '#34d399' },
        { dx: plateW * 0.16, dy: -fruitR * 0.75, color: '#a78bfa' },
        { dx: -plateW * 0.02, dy: -fruitR * 1.48, color: '#fbbf24' },
      ];
      for (const sf of stacked) {
        ctx.beginPath();
        ctx.arc(plateCx + sf.dx, plateY + sf.dy, fruitR * 0.76, 0, Math.PI * 2);
        ctx.fillStyle = sf.color;
        ctx.fill();
        ctx.strokeStyle = 'rgba(255,255,255,0.8)';
        ctx.lineWidth = 1.2;
        ctx.stroke();
      }

      // Catcher platter glow & bar
      ctx.fillStyle = 'rgba(52, 211, 153, 0.25)';
      ctx.fillRect(plateCx - plateW * 0.5 - 3, plateY - 2, plateW + 6, plateH + 4);
      ctx.fillStyle = '#10b981';
      ctx.fillRect(plateCx - plateW * 0.5, plateY, plateW, plateH);
      ctx.fillStyle = '#ecfdf5';
      ctx.fillRect(plateCx - plateW * 0.46, plateY + 1, plateW * 0.92, 2);

      // Catcher silhouette below plate
      ctx.fillStyle = 'rgba(226, 232, 240, 0.72)';
      ctx.beginPath();
      ctx.arc(plateCx, plateY + 13, 5, 0, Math.PI * 2);
      ctx.fill();
      ctx.fillRect(plateCx - 4, plateY + 18, 8, 6);

      // Horizontal HP Bar (Top-Center inside header)
      if (profile.show_hp_bar) {
        const hpW = 160;
        const hpX = (cw - hpW) * 0.5;
        const hpY = 10;
        ctx.fillStyle = 'rgba(15, 23, 42, 0.85)';
        ctx.fillRect(hpX, hpY, hpW, 7);
        const hpGrad = ctx.createLinearGradient(hpX, 0, hpX + hpW, 0);
        hpGrad.addColorStop(0, '#10b981');
        hpGrad.addColorStop(1, '#34d399');
        ctx.fillStyle = hpGrad;
        ctx.fillRect(hpX + 1, hpY + 1, (hpW - 2) * 0.86, 5);
      }

      // Score & Accuracy (Top-Right)
      if (profile.show_score_acc) {
        ctx.textAlign = 'right';
        ctx.fillStyle = '#f8fafc';
        ctx.font = 'bold 14px monospace';
        ctx.fillText('00912450', cw - 12, 22);
        ctx.fillStyle = '#34d399';
        ctx.font = 'bold 11px monospace';
        ctx.fillText('99.48%', cw - 12, 36);
        ctx.textAlign = 'left';
      }

      // Judgement Counter (Right side)
      if (profile.show_judgement_counter) {
        const rows: Array<[string, string, string]> = [
          ['FRUIT', '#34d399', '418'],
          ['DROP', '#38bdf8', '192'],
          ['DRPLT', '#fbbf24', '264'],
          ['MISS', '#f87171', '2'],
        ];
        const jcW = 76;
        const jcH = rows.length * 13 + 10;
        const jcX = cw - jcW - 10;
        const jcY = clampedCh * 0.5 - jcH * 0.5;
        ctx.fillStyle = 'rgba(15, 23, 42, 0.82)';
        ctx.strokeStyle = 'rgba(52, 211, 153, 0.40)';
        ctx.lineWidth = 1;
        ctx.fillRect(jcX, jcY, jcW, jcH);
        ctx.strokeRect(jcX, jcY, jcW, jcH);
        ctx.font = 'bold 8.5px monospace';
        rows.forEach(([lbl, clr, val], idx) => {
          const ry = jcY + 12 + idx * 13;
          ctx.fillStyle = clr;
          ctx.textAlign = 'left';
          ctx.fillText(lbl, jcX + 6, ry);
          ctx.fillStyle = '#e2e8f0';
          ctx.textAlign = 'right';
          ctx.fillText(val, jcX + jcW - 6, ry);
        });
        ctx.textAlign = 'left';
      }

      // Key Overlay (Bottom-Left: L / R / DASH)
      if (profile.show_key_overlay) {
        const koX = 10;
        const koY = clampedCh - 46;
        ctx.fillStyle = 'rgba(15, 23, 42, 0.82)';
        ctx.strokeStyle = 'rgba(52, 211, 153, 0.45)';
        ctx.fillRect(koX, koY, 92, 34);
        ctx.strokeRect(koX, koY, 92, 34);
        ctx.fillStyle = '#34d399';
        ctx.font = 'bold 9px monospace';
        ctx.fillText('CATCH KEYS', koX + 6, koY + 13);
        const ckeys = [
          { lbl: 'L', on: false },
          { lbl: 'R', on: true },
          { lbl: 'DASH', on: true },
        ];
        let kx = koX + 6;
        ckeys.forEach((ck) => {
          const w = ck.lbl === 'DASH' ? 36 : 18;
          ctx.fillStyle = ck.on ? '#10b981' : '#334155';
          ctx.fillRect(kx, koY + 18, w, 11);
          ctx.fillStyle = '#ffffff';
          ctx.font = 'bold 8px monospace';
          ctx.fillText(ck.lbl, kx + (ck.lbl === 'DASH' ? 6 : 6), koY + 26.5);
          kx += w + 4;
        });
      }

      // Live PP & SR + Strain Graph (Top-Left)
      let topLeftY = 10;
      if (profile.show_pp_counter) {
        ctx.fillStyle = 'rgba(15, 23, 42, 0.84)';
        ctx.fillRect(10, topLeftY, 92, 34);
        ctx.fillStyle = '#10b981';
        ctx.fillRect(10, topLeftY, 3, 34);
        ctx.fillStyle = '#f8fafc';
        ctx.font = 'bold 11px monospace';
        ctx.fillText('364pp', 18, topLeftY + 14);
        ctx.fillStyle = '#34d399';
        ctx.font = 'bold 9px monospace';
        ctx.fillText('SR:5.85', 18, topLeftY + 28);
        topLeftY += 40;
      }
      if (profile.show_strain_graph) {
        ctx.fillStyle = 'rgba(15, 23, 42, 0.80)';
        ctx.fillRect(10, topLeftY, 92, 24);
        const bars = [0.22, 0.38, 0.55, 0.48, 0.76, 0.90, 0.65, 0.84, 0.72, 0.58, 0.80, 0.45, 0.62, 0.35];
        const bw = (92 - 8) / bars.length;
        bars.forEach((v, idx) => {
          const bh = Math.max(2, v * 16);
          ctx.fillStyle = idx < 8 ? (v > 0.78 ? '#f43f5e' : '#34d399') : 'rgba(100,116,139,0.5)';
          ctx.fillRect(14 + idx * bw, topLeftY + 20 - bh, Math.max(1, bw - 1), bh);
        });
        ctx.fillStyle = '#ffffff';
        ctx.fillRect(14 + 8 * bw, topLeftY + 3, 1.5, 18);
      }

      // Intro Card Badge
      if (profile.intro_duration > 0 && !profile.show_key_overlay) {
        const iy = clampedCh - 44;
        ctx.fillStyle = 'rgba(15, 23, 42, 0.86)';
        ctx.strokeStyle = 'rgba(52, 211, 153, 0.6)';
        ctx.lineWidth = 1;
        ctx.fillRect(10, iy, 136, 34);
        ctx.strokeRect(10, iy, 136, 34);
        ctx.fillStyle = '#f8fafc';
        ctx.font = 'bold 9px Inter, system-ui, sans-serif';
        ctx.fillText('Intro Card Active', 16, iy + 13);
        ctx.fillStyle = '#94a3b8';
        ctx.font = '8px monospace';
        ctx.fillText(`0.0s – ${profile.intro_duration.toFixed(1)}s • CJK`, 16, iy + 26);
      }

      // Watermark
      ctx.fillStyle = 'rgba(167, 243, 208, 0.8)';
      ctx.font = '9px monospace';
      ctx.textAlign = 'right';
      ctx.fillText(
        `CATCH • ${profile.width}×${profile.height} @ ${profile.fps}fps${profile.mb_enabled ? ` • MB ${profile.mb_samples}x` : ''}`,
        cw - 10,
        clampedCh - 8,
      );
      ctx.textAlign = 'left';
      return;
    }

    // Coordinate scaling (osu!mania 480p logical height)
    const scaleY = clampedCh / 480;
    const scaleX = cw / Math.max(1, profile.width);

    const k = Math.max(4, Math.min(10, keyCount || 4));
    const defaultColW = k <= 4 ? 54 : k <= 7 ? 42 : 34;
    const logicalColW = profile.col_width_override > 0 ? profile.col_width_override : defaultColW;
    const colW = logicalColW * scaleY;
    const totalW = colW * k;

    const xOffsetPx = profile.playfield_x_offset * scaleX;
    const pfX = (cw - totalW) * 0.5 + xOffsetPx;

    // 2. Playfield Lane Background
    ctx.fillStyle = `rgba(10, 13, 22, ${Math.min(1, Math.max(0, profile.lane_opacity))})`;
    ctx.fillRect(pfX, 0, totalW, clampedCh);

    // Column dividers
    ctx.strokeStyle = `rgba(148, 163, 184, ${0.18 * profile.lane_opacity})`;
    ctx.lineWidth = 1;
    for (let i = 0; i <= k; i++) {
      const lx = pfX + i * colW;
      ctx.beginPath();
      ctx.moveTo(lx, 0);
      ctx.lineTo(lx, clampedCh);
      ctx.stroke();
    }
    // Stage borders
    ctx.strokeStyle = 'rgba(148, 163, 184, 0.5)';
    ctx.lineWidth = 1.5;
    ctx.strokeRect(pfX, 0.5, totalW, clampedCh - 1);

    // HitPosition (osu! logical 0..480, default 402)
    const logicalHit = profile.hit_pos_override > 0 ? profile.hit_pos_override : 402;
    const rawHitY = logicalHit * scaleY;
    const hitY = profile.upside_down ? clampedCh - rawHitY : rawHitY;

    // 3. Receptors / Key area
    const keyH = Math.max(18, 48 * scaleY);
    for (let i = 0; i < k; i++) {
      const x = pfX + i * colW;
      const colColor = noteColorForColumn(i, k);
      ctx.fillStyle = 'rgba(30, 41, 59, 0.72)';
      if (profile.upside_down) {
        ctx.fillRect(x + 1, Math.max(0, hitY - keyH), colW - 2, keyH);
      } else {
        ctx.fillRect(x + 1, hitY, colW - 2, Math.min(keyH, clampedCh - hitY));
      }
      // Subtle receptor bar
      ctx.fillStyle = colColor;
      ctx.globalAlpha = 0.7;
      ctx.fillRect(x + 2, hitY - 2, colW - 4, 4);
      ctx.globalAlpha = 1;
    }

    // Judgement line
    ctx.fillStyle = '#ff66aa';
    ctx.fillRect(pfX, hitY - 1.5, totalW, 3);

    // 4. Sample Notes + Motion Blur Trail Visualization
    const noteH = Math.max(6, colW * 0.34);
    const dir = profile.upside_down ? 1 : -1; // direction notes come from relative to hitY
    const speedFactor = Math.min(1.6, Math.max(0.5, profile.scroll_speed / 24.0));
    const sampleNotes = [
      { col: 0, dist: 52 * speedFactor, ln: 0 },
      { col: Math.min(1, k - 1), dist: 108 * speedFactor, ln: 56 * speedFactor },
      { col: Math.floor(k / 2), dist: 145 * speedFactor, ln: 0 },
      { col: k - 1, dist: 84 * speedFactor, ln: 0 },
      { col: Math.max(0, k - 2), dist: 195 * speedFactor, ln: 38 * speedFactor },
    ];

    for (const n of sampleNotes) {
      const x = pfX + n.col * colW + 2;
      const w = colW - 4;
      const color = noteColorForColumn(n.col, k);
      const y = hitY + dir * n.dist;

      // LN Body
      if (n.ln > 0) {
        const lnY0 = y;
        const lnY1 = y + dir * n.ln;
        const top = Math.min(lnY0, lnY1);
        const h = Math.abs(lnY1 - lnY0);
        ctx.fillStyle = color;
        ctx.globalAlpha = 0.42;
        ctx.fillRect(x + w * 0.14, top, w * 0.72, h);
        ctx.globalAlpha = 1;
      }

      // Motion blur ghost trail if enabled
      if (profile.mb_enabled) {
        const trailSteps = Math.min(8, Math.max(2, Math.round(profile.mb_samples / 2)));
        const trailLen = (10 + profile.mb_intensity * 26) * speedFactor;
        for (let s = trailSteps; s >= 1; s--) {
          const frac = s / trailSteps;
          const gy = y + dir * trailLen * frac;
          ctx.fillStyle = color;
          ctx.globalAlpha = (1 - frac) * 0.28 * profile.mb_intensity + 0.05;
          ctx.fillRect(x, gy - noteH * 0.5, w, noteH);
        }
        ctx.globalAlpha = 1;
      }

      // Main Note Head
      ctx.fillStyle = color;
      ctx.fillRect(x, y - noteH * 0.5, w, noteH);
    }

    // 5. Modular HUD Elements
    ctx.font = 'bold 10px Inter, system-ui, sans-serif';

    // HP Bar
    if (profile.show_hp_bar) {
      const hpX = pfX + totalW + 7;
      const hpH = clampedCh * 0.52;
      const hpY = clampedCh - hpH - 18;
      ctx.fillStyle = 'rgba(15, 23, 42, 0.85)';
      ctx.fillRect(hpX, hpY, 6, hpH);
      const hpFill = hpH * 0.78;
      const hpGrad = ctx.createLinearGradient(0, hpY + hpH, 0, hpY);
      hpGrad.addColorStop(0, '#38bdf8');
      hpGrad.addColorStop(1, '#4ade80');
      ctx.fillStyle = hpGrad;
      ctx.fillRect(hpX + 1, hpY + hpH - hpFill, 4, hpFill);
    }

    // Score & Accuracy
    if (profile.show_score_acc) {
      ctx.textAlign = 'right';
      ctx.fillStyle = '#f8fafc';
      ctx.font = 'bold 14px monospace';
      ctx.fillText('00984520', cw - 12, 22);
      ctx.fillStyle = '#38bdf8';
      ctx.font = 'bold 11px monospace';
      ctx.fillText('98.74%', cw - 12, 36);
      ctx.textAlign = 'left';
    }

    // UR Bar (osu!stable ScoreMeter = Error, bottom-center)
    if (profile.show_ur_bar) {
      const urW = Math.min(200, totalW * 0.95);
      const urX = pfX + (totalW - urW) * 0.5;
      const urY = clampedCh - 14;
      ctx.fillStyle = 'rgba(5, 8, 15, 0.75)';
      ctx.fillRect(urX - 4, urY - 7, urW + 8, 14);
      ctx.fillStyle = 'rgba(250, 46, 36, 0.8)';
      ctx.fillRect(urX, urY - 1.5, urW, 3);
      ctx.fillStyle = 'rgba(217, 173, 69, 0.85)';
      ctx.fillRect(urX + urW * 0.14, urY - 1.5, urW * 0.72, 3);
      ctx.fillStyle = 'rgba(112, 250, 46, 0.9)';
      ctx.fillRect(urX + urW * 0.25, urY - 1.5, urW * 0.5, 3);
      ctx.fillStyle = 'rgba(51, 204, 255, 0.95)';
      ctx.fillRect(urX + urW * 0.36, urY - 1.5, urW * 0.28, 3);
      ctx.fillStyle = '#ffffff';
      ctx.fillRect(urX + urW * 0.5 - 1, urY - 6, 2, 12);
      ctx.fillStyle = '#00ffff';
      ctx.fillRect(urX + urW * 0.52 - 3, urY - 10, 6, 2.5);
    }

    // Judgement Counter (Right side)
    if (profile.show_judgement_counter) {
      const rows = [
        ['MARV', '#38bdf8', '642'],
        ['PF', '#facc15', '184'],
        ['GRT', '#4ade80', '18'],
        ['GD', '#a78bfa', '4'],
        ['BAD', '#fb923c', '1'],
        ['MISS', '#f87171', '0'],
      ];
      if (profile.show_early_late) {
        rows.push(['EARLY', '#60a5fa', '3'], ['LATE', '#fb923c', '2']);
      }
      const jcW = 74;
      const jcH = rows.length * 12.5 + 10;
      const jcX = cw - jcW - 10;
      const jcY = clampedCh * 0.5 - jcH * 0.5;
      ctx.fillStyle = 'rgba(15, 23, 42, 0.78)';
      ctx.strokeStyle = 'rgba(56, 189, 248, 0.35)';
      ctx.lineWidth = 1;
      ctx.fillRect(jcX, jcY, jcW, jcH);
      ctx.strokeRect(jcX, jcY, jcW, jcH);
      ctx.font = 'bold 8.5px monospace';
      rows.forEach(([lbl, clr, val], idx) => {
        const ry = jcY + 12 + idx * 12.5;
        ctx.fillStyle = clr;
        ctx.textAlign = 'left';
        ctx.fillText(lbl, jcX + 5, ry);
        ctx.fillStyle = '#e2e8f0';
        ctx.textAlign = 'right';
        ctx.fillText(val, jcX + jcW - 5, ry);
      });
      ctx.textAlign = 'left';
    }

    // Key Overlay / KPS (Left side)
    if (profile.show_key_overlay) {
      const koX = 10;
      const koY = clampedCh - 46;
      ctx.fillStyle = 'rgba(15, 23, 42, 0.8)';
      ctx.strokeStyle = 'rgba(255, 102, 170, 0.4)';
      ctx.fillRect(koX, koY, 82, 34);
      ctx.strokeRect(koX, koY, 82, 34);
      ctx.fillStyle = '#ff66aa';
      ctx.font = 'bold 9px monospace';
      ctx.fillText('KPS: 18.4', koX + 6, koY + 13);
      for (let i = 0; i < Math.min(k, 8); i++) {
        ctx.fillStyle = i % 3 === 0 ? '#ff66aa' : '#334155';
        ctx.fillRect(koX + 6 + i * 9, koY + 19, 7, 9);
      }
    }

    // Live PP & SR + Strain Graph (Top-Left)
    let topLeftY = 10;
    if (profile.show_pp_counter) {
      ctx.fillStyle = 'rgba(15, 23, 42, 0.84)';
      ctx.fillRect(10, topLeftY, 92, 34);
      ctx.fillStyle = '#5e81f4';
      ctx.fillRect(10, topLeftY, 3, 34);
      ctx.fillStyle = '#f8fafc';
      ctx.font = 'bold 11px monospace';
      ctx.fillText('402pp', 18, topLeftY + 14);
      ctx.fillStyle = '#38bdf8';
      ctx.font = 'bold 9px monospace';
      ctx.fillText('SR:6.00', 18, topLeftY + 28);
      topLeftY += 40;
    }
    if (profile.show_strain_graph) {
      ctx.fillStyle = 'rgba(15, 23, 42, 0.80)';
      ctx.fillRect(10, topLeftY, 92, 26);
      const bars = [0.25, 0.4, 0.35, 0.6, 0.82, 0.55, 0.72, 0.95, 0.68, 0.5, 0.85, 0.45, 0.62, 0.35];
      const bw = (92 - 8) / bars.length;
      bars.forEach((v, idx) => {
        const bh = Math.max(2, v * 18);
        ctx.fillStyle = idx < 8 ? (v > 0.78 ? '#f472b6' : '#38bdf8') : 'rgba(100,116,139,0.5)';
        ctx.fillRect(14 + idx * bw, topLeftY + 22 - bh, Math.max(1, bw - 1), bh);
      });
      ctx.fillStyle = '#ffffff';
      ctx.fillRect(14 + 8 * bw, topLeftY + 3, 1.5, 20);
      topLeftY += 32;
    }

    // Intro Card Badge (Bottom-Left)
    if (profile.intro_duration > 0) {
      const iy = clampedCh - 44;
      ctx.fillStyle = 'rgba(15, 23, 42, 0.86)';
      ctx.strokeStyle = 'rgba(255, 102, 170, 0.65)';
      ctx.lineWidth = 1;
      ctx.fillRect(10, iy, 136, 34);
      ctx.strokeRect(10, iy, 136, 34);
      ctx.fillStyle = '#f8fafc';
      ctx.font = 'bold 9px Inter, system-ui, sans-serif';
      ctx.fillText('Intro Card Active', 16, iy + 13);
      ctx.fillStyle = '#94a3b8';
      ctx.font = '8px monospace';
      ctx.fillText(`0.0s – ${profile.intro_duration.toFixed(1)}s • CJK`, 16, iy + 26);
    }

    // Resolution & Mode Watermark (Bottom-Right)
    ctx.fillStyle = 'rgba(148, 163, 184, 0.75)';
    ctx.font = '9px monospace';
    ctx.textAlign = 'right';
    ctx.fillText(
      `${profile.width}×${profile.height} @ ${profile.fps}fps${profile.mb_enabled ? ` • MB ${profile.mb_samples}x` : ''}`,
      cw - 10,
      clampedCh - 8,
    );
    ctx.textAlign = 'left';
  }, [profile, keyCount, mode]);

  return (
    <div className="rounded-2xl bg-[#151a2b] border border-[#252f4d] p-4 space-y-2.5">
      <div className="flex flex-wrap items-center justify-between gap-2">
        <div>
          <div className="text-xs font-bold uppercase tracking-wider text-sky-300">
            {mode === 1
              ? 'Interactive osu!taiko Playfield & HUD Preview'
              : mode === 2
                ? 'Interactive osu!catch Playfield & HUD Preview'
                : 'Interactive Playfield & HUD Layout Preview'}
          </div>
          <div className="text-[11px] text-slate-400">
            {mode === 1
              ? 'osu!lazer horizontal drum track • Updates live with BG Dim, Motion Blur & HUD toggles'
              : mode === 2
                ? 'osu!lazer 512×384 aspect-locked playfield • Updates live with BG Dim, Motion Blur & HUD toggles'
                : 'Updates live as you adjust columns, HitPosition, opacity, Motion Blur, or HUD toggles'}
          </div>
        </div>
        {mode === 1 ? (
          <span className="px-2.5 py-0.5 rounded-lg bg-amber-500/20 border border-amber-400/50 text-amber-200 text-[11px] font-extrabold">
            osu!taiko • LAZER
          </span>
        ) : mode === 2 ? (
          <span className="px-2.5 py-0.5 rounded-lg bg-emerald-500/20 border border-emerald-400/50 text-emerald-200 text-[11px] font-extrabold">
            osu!catch • 512×384
          </span>
        ) : (
          <div className="flex items-center gap-1">
            {[4, 5, 6, 7, 8, 9, 10].map((k) => (
              <button
                key={k}
                type="button"
                onClick={() => onKeyCountChange?.(k)}
                className={`px-2 py-0.5 rounded text-[11px] font-bold transition ${
                  keyCount === k
                    ? 'bg-pink-500 text-white'
                    : 'bg-[#0d101a] text-slate-400 hover:text-white border border-[#293352]'
                }`}
              >
                {k}K
              </button>
            ))}
          </div>
        )}
      </div>
      <div className="rounded-xl overflow-hidden border border-[#252f4d] bg-[#070910] flex justify-center">
        <canvas ref={canvasRef} className="w-full max-w-[540px] block" />
      </div>
    </div>
  );
}
