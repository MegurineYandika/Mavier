import { useEffect, useRef } from 'react';
import type { RenderProfile } from './types';

interface PlayfieldPreviewProps {
  profile: RenderProfile;
  keyCount: number;
  onKeyCountChange?: (k: number) => void;
}

function noteColorForColumn(col: number, keys: number): string {
  if (keys % 2 === 1 && col === Math.floor(keys / 2)) {
    return '#facc15'; // center yellow (5K/7K/9K)
  }
  const dist = Math.min(col, keys - 1 - col);
  return dist % 2 === 0 ? '#f1f5f9' : '#38bdf8';
}

export default function PlayfieldPreview({ profile, keyCount, onKeyCountChange }: PlayfieldPreviewProps) {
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
  }, [profile, keyCount]);

  return (
    <div className="rounded-2xl bg-[#151a2b] border border-[#252f4d] p-4 space-y-2.5">
      <div className="flex flex-wrap items-center justify-between gap-2">
        <div>
          <div className="text-xs font-bold uppercase tracking-wider text-sky-300">
            Interactive Playfield &amp; HUD Layout Preview
          </div>
          <div className="text-[11px] text-slate-400">
            Updates live as you adjust columns, HitPosition, opacity, Motion Blur, or HUD toggles
          </div>
        </div>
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
      </div>
      <div className="rounded-xl overflow-hidden border border-[#252f4d] bg-[#070910] flex justify-center">
        <canvas ref={canvasRef} className="w-full max-w-[540px] block" />
      </div>
    </div>
  );
}
