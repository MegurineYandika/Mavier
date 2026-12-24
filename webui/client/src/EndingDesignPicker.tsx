import { useState } from 'react';
import { ChevronDown, Sparkles, X } from 'lucide-react';

export interface EndingPresetMeta {
  code: string;
  name: string;
  category:
    | 'Clean & Data-First'
    | 'Analytical / Telemetry'
    | 'Broadcast & Hype'
    | 'Compact & Classic'
    | 'Utility';
  tag: string;
  tagTone: 'emerald' | 'sky' | 'amber' | 'pink' | 'slate';
  desc: string;
  isDefault?: boolean;
}

export const ENDING_PRESETS: EndingPresetMeta[] = [
  // Clean & Data-First
  {
    code: 'n11',
    name: 'N11 • Modular Bento Grid Dashboard',
    category: 'Clean & Data-First',
    tag: '★ Default Seimbang',
    tagTone: 'emerald',
    desc: 'Bento grid modern dengan Judgement Matrix & delta selisih P1 vs P2.',
    isDefault: true,
  },
  {
    code: 'n4',
    name: 'N4 • Minimalist Emerald Telemetry',
    category: 'Clean & Data-First',
    tag: 'Clean Borderless + Strain Graph',
    tagTone: 'emerald',
    desc: 'Tata letak terbuka bebas kotak + grafik strain map utuh di bawah.',
  },
  {
    code: 'n2',
    name: 'N2 • osu!lazer Split Glass Cards',
    category: 'Clean & Data-First',
    tag: 'Modern Kaca & Selisih VS',
    tagTone: 'sky',
    desc: 'Dua kartu simetris bersih dengan badge delta skor & akurasi di tengah.',
  },

  // Analytical / Telemetry
  {
    code: 'n9',
    name: 'N9 • Strain Lead & Early/Late Tug-of-War',
    category: 'Analytical / Telemetry',
    tag: 'Analisis Teknis Mendalam',
    tagTone: 'sky',
    desc: 'Grafik intensitas strain map di atas + bias Early/Late tarik-tambang.',
  },
  {
    code: 'n8',
    name: 'N8 • Vinyl Jacket & Studio Delta',
    category: 'Analytical / Telemetry',
    tag: 'Showcase Lagu & Audio-First',
    tagTone: 'amber',
    desc: 'Sampul vinyl beatmap artistik + grafik Lollipop delta 5 metrik.',
  },
  {
    code: 'n3',
    name: 'N3 • Esports Matchup VS Bars',
    category: 'Analytical / Telemetry',
    tag: 'Khusus Head-to-Head Match',
    tagTone: 'sky',
    desc: 'Bar perbandingan berlawanan untuk 10 metrik agar mudah dibaca.',
  },

  // Broadcast & Hype
  {
    code: 'n7',
    name: 'N7 • Cyber-Broadcast HUD + Skill Radar',
    category: 'Broadcast & Hype',
    tag: 'Khusus Head-to-Head Match',
    tagTone: 'pink',
    desc: 'Siaran turnamen neon dengan Pentagonal Radar Chart 5 sumbu.',
  },
  {
    code: 'n12',
    name: 'N12 • Holographic Trading Card Duel',
    category: 'Broadcast & Hype',
    tag: 'Cocok untuk Showcase YouTube',
    tagTone: 'pink',
    desc: 'Dua kartu kolektor foil melayang dengan banner profil & Grade besar.',
  },
  {
    code: 'n10',
    name: 'N10 • Fighting Game KO + Rank Upset',
    category: 'Broadcast & Hype',
    tag: 'Hype Rank Upset & Set K.O.',
    tagTone: 'amber',
    desc: 'Sorotan otomatis bila rank global lebih rendah mengalahkan favorit.',
  },
  {
    code: 'n6',
    name: 'N6 • Cinematic Diagonal Split Poster',
    category: 'Broadcast & Hype',
    tag: 'Poster & Thumbnail Dramatis',
    tagTone: 'pink',
    desc: 'Belahan diagonal editorial dengan Grade raksasa & medali WIN.',
  },

  // Compact & Classic
  {
    code: 'n5',
    name: 'N5 • Horizontal Stacked Distribution',
    category: 'Compact & Classic',
    tag: 'Paling Ringkas untuk Discord',
    tagTone: 'amber',
    desc: 'Banner bertumpuk + Stacked Bar memperlihatkan proporsi MA..MS instan.',
  },
  {
    code: 'n1',
    name: 'N1 • Zseiki Arena Dual Cards',
    category: 'Compact & Classic',
    tag: 'Konsisten HUD Design F Revised',
    tagTone: 'slate',
    desc: 'Melanjutkan header & footer arena Design F agar transisi mulus.',
  },

  // Utility
  {
    code: 'n0',
    name: 'N0 • Off (Tanpa Ending Card)',
    category: 'Utility',
    tag: 'Langsung Selesai',
    tagTone: 'slate',
    desc: 'Nonaktifkan layar hasil akhir pada render perbandingan Dual Mode.',
  },
];

const CATEGORY_ORDER: EndingPresetMeta['category'][] = [
  'Clean & Data-First',
  'Analytical / Telemetry',
  'Broadcast & Hype',
  'Compact & Classic',
  'Utility',
];

const TONE_CLS: Record<EndingPresetMeta['tagTone'], string> = {
  emerald: 'bg-emerald-500/15 text-emerald-300 border-emerald-400/40',
  sky: 'bg-sky-500/15 text-sky-300 border-sky-400/40',
  amber: 'bg-amber-500/15 text-amber-300 border-amber-400/40',
  pink: 'bg-pink-500/15 text-pink-300 border-pink-400/40',
  slate: 'bg-slate-600/20 text-slate-300 border-slate-500/40',
};

interface Props {
  value: string;
  duration: number;
  onChangeDesign: (code: string) => void;
  onChangeDuration: (dur: number) => void;
}

export default function EndingDesignPicker({
  value,
  duration,
  onChangeDesign,
  onChangeDuration,
}: Props) {
  const [open, setOpen] = useState(false);
  const current = ENDING_PRESETS.find((p) => p.code === value) || ENDING_PRESETS[0];

  return (
    <div className="space-y-2">
      {/* Compact Trigger Card with Mini Thumbnail + Tag */}
      <div className="flex items-stretch gap-2">
        <button
          type="button"
          onClick={() => setOpen(true)}
          className="flex-1 flex items-center gap-2.5 rounded-xl border border-[#283252] bg-[#0a0d16] p-1.5 pr-2.5 text-left hover:border-emerald-400/70 transition group min-w-0"
        >
          <img
            src={`/api/ending-previews/${current.code}.png`}
            alt={current.name}
            className="h-12 w-[85px] rounded-lg object-cover shrink-0 border border-[#2e3a5c]"
          />
          <div className="min-w-0 flex-1">
            <div className="flex items-center gap-1.5 flex-wrap">
              <span className="text-xs font-extrabold text-white truncate">
                {current.name}
              </span>
            </div>
            <div className="flex items-center gap-1.5 mt-1 flex-wrap">
              <span
                className={`inline-block text-[10px] font-bold px-1.5 py-0.5 rounded border ${TONE_CLS[current.tagTone]}`}
              >
                {current.tag}
              </span>
              <span className="text-[10px] text-slate-400 truncate hidden sm:inline">
                {current.category}
              </span>
            </div>
          </div>
          <ChevronDown className="h-4 w-4 text-slate-400 group-hover:text-emerald-300 shrink-0" />
        </button>

        <div className="w-20 flex flex-col justify-center rounded-xl border border-[#283252] bg-[#0a0d16] px-2 py-1">
          <span className="text-[9px] uppercase tracking-wider text-slate-400 font-bold">
            Dur (s)
          </span>
          <input
            type="number"
            min={0}
            max={15}
            step={0.5}
            value={duration}
            onChange={(e) => onChangeDuration(Math.max(0, Number(e.target.value) || 0))}
            className="w-full bg-transparent text-xs font-bold text-white focus:outline-none mt-0.5"
          />
        </div>
      </div>

      {/* Categorized Visual Gallery Modal */}
      {open && (
        <div
          className="fixed inset-0 z-50 flex items-center justify-center bg-black/75 backdrop-blur-sm p-4"
          onClick={() => setOpen(false)}
        >
          <div
            className="w-full max-w-4xl max-h-[88vh] flex flex-col rounded-2xl bg-[#111524] border border-[#2a3659] shadow-2xl overflow-hidden"
            onClick={(e) => e.stopPropagation()}
          >
            <div className="flex items-center justify-between px-5 py-3.5 border-b border-[#232d4b] bg-[#0d111e]">
              <div className="flex items-center gap-2">
                <Sparkles className="h-4 w-4 text-emerald-400" />
                <div>
                  <h3 className="text-sm font-extrabold text-white">
                    Pilih Ending Screen Preset (N0 – N12)
                  </h3>
                  <p className="text-[11px] text-slate-400">
                    Dikelompokkan berdasarkan mood &amp; tujuan video lengkap dengan preview thumbnail
                  </p>
                </div>
              </div>
              <button
                type="button"
                onClick={() => setOpen(false)}
                className="rounded-lg p-1.5 text-slate-400 hover:text-white hover:bg-white/10"
              >
                <X className="h-4 w-4" />
              </button>
            </div>

            <div className="overflow-y-auto p-5 space-y-5">
              {CATEGORY_ORDER.map((cat) => {
                const items = ENDING_PRESETS.filter((p) => p.category === cat);
                if (!items.length) return null;
                return (
                  <div key={cat} className="space-y-2.5">
                    <div className="flex items-center gap-2">
                      <span className="text-xs font-extrabold uppercase tracking-wider text-emerald-300">
                        {cat}
                      </span>
                      <div className="h-px flex-1 bg-[#232e4d]" />
                    </div>
                    <div className="grid grid-cols-1 md:grid-cols-2 gap-3">
                      {items.map((item) => {
                        const active = item.code === current.code;
                        return (
                          <button
                            key={item.code}
                            type="button"
                            onClick={() => {
                              onChangeDesign(item.code);
                              setOpen(false);
                            }}
                            className={`flex items-center gap-3 rounded-xl p-2.5 border text-left transition ${
                              active
                                ? 'bg-emerald-500/12 border-emerald-400 ring-1 ring-emerald-400/50'
                                : 'bg-[#0b0e18] border-[#222b45] hover:border-sky-400/60 hover:bg-[#141a2d]'
                            }`}
                          >
                            <img
                              src={`/api/ending-previews/${item.code}.png`}
                              alt={item.name}
                              loading="lazy"
                              className="h-[72px] w-[128px] rounded-lg object-cover shrink-0 border border-[#2c385a]"
                            />
                            <div className="min-w-0 flex-1">
                              <div className="text-xs font-extrabold text-white truncate">
                                {item.name}
                              </div>
                              <div className="mt-1">
                                <span
                                  className={`inline-block text-[10px] font-bold px-1.5 py-0.5 rounded border ${TONE_CLS[item.tagTone]}`}
                                >
                                  {item.tag}
                                </span>
                              </div>
                              <p className="text-[11px] text-slate-400 mt-1 line-clamp-2 leading-snug">
                                {item.desc}
                              </p>
                            </div>
                          </button>
                        );
                      })}
                    </div>
                  </div>
                );
              })}
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
