import { useEffect, useMemo, useRef, useState } from 'react';
import type { DragEvent } from 'react';
import {
  Activity,
  Cpu,
  Disc,
  Eye,
  FileAudio,
  Film,
  FolderOpen,
  Gauge,
  Layout,
  Play,
  RefreshCw,
  RotateCcw,
  Save,
  Sliders,
  Sparkles,
  Square,
  Terminal,
  Trash2,
  UploadCloud,
  Zap,
} from 'lucide-react';
import PlayfieldPreview from './PlayfieldPreview';
import EndingDesignPicker from './EndingDesignPicker';
import {
  DEFAULT_PROFILE,
  type EngineMode,
  type EngineResult,
  type InspectResponse,
  type PresetItem,
  type ProgressState,
  type RateControl,
  type RenderProfile,
  type SkinItem,
  type VideoCodec,
} from './types';

const STORAGE_KEY = 'mavier_webui_prefs_v2';
const DEFAULT_OSU_DIR = 'D:\\G\\osu!\\osu!';

type StudioTab = 'files' | 'video' | 'visual' | 'hud';

interface SavedPrefs {
  engine: EngineMode;
  osuDir: string;
  songsDir: string;
  skinsDir: string;
  skinPath: string;
  offline: boolean;
  noAudio: boolean;
  maxSeconds: number;
  profile: RenderProfile;
}

function loadPrefs(): SavedPrefs {
  const fallback: SavedPrefs = {
    engine: 'go',
    osuDir: DEFAULT_OSU_DIR,
    songsDir: `${DEFAULT_OSU_DIR}\\Songs`,
    skinsDir: `${DEFAULT_OSU_DIR}\\Skins`,
    skinPath: '',
    offline: false,
    noAudio: false,
    maxSeconds: 0,
    profile: { ...DEFAULT_PROFILE },
  };
  try {
    const raw = localStorage.getItem(STORAGE_KEY);
    if (raw) {
      const parsed = JSON.parse(raw);
      return {
        ...fallback,
        ...parsed,
        profile: { ...DEFAULT_PROFILE, ...(parsed.profile || {}) },
      };
    }
  } catch {
    // ignore storage errors
  }
  return fallback;
}

function formatSec(sec: number): string {
  const s = Math.max(0, sec);
  const mins = Math.floor(s / 60);
  const rem = s - mins * 60;
  return mins > 0 ? `${String(mins).padStart(2, '0')}:${rem.toFixed(1).padStart(4, '0')}` : `${rem.toFixed(2)}s`;
}

function parseRateToMbps(raw: string, fallback: number): number {
  const s = (raw || '').trim().toLowerCase();
  if (!s) return fallback;
  if (s.endsWith('m')) return parseFloat(s.slice(0, -1)) || fallback;
  if (s.endsWith('k')) return (parseFloat(s.slice(0, -1)) || fallback * 1000) / 1000;
  const v = parseFloat(s);
  return Number.isFinite(v) ? v : fallback;
}

function estimateFileSize(
  profile: RenderProfile,
  durationSec: number,
  rateMult: number,
  maxSeconds: number,
  noAudio: boolean,
): { mb: number; effSec: number; videoMbps: number } {
  let effSec = durationSec > 0 ? durationSec / Math.max(0.25, rateMult || 1.0) : 120;
  if (maxSeconds > 0) effSec = Math.min(effSec, maxSeconds);

  let videoMbps: number;
  if (profile.rc === 'vbr') {
    videoMbps = parseRateToMbps(profile.bitrate, 16);
  } else {
    const pxRatio = (profile.width * profile.height) / (1920 * 1080);
    const fpsRatio = Math.pow(Math.max(1, profile.fps) / 60.0, 0.72);
    const codecEff = profile.codec === 'av1_nvenc' ? 0.62 : profile.codec === 'hevc_nvenc' ? 0.75 : 1.0;
    const cqFactor = Math.pow(2.0, (18 - profile.cq) / 6.0);
    videoMbps = 12.0 * pxRatio * fpsRatio * codecEff * cqFactor;
  }
  const audioMbps = noAudio ? 0 : parseRateToMbps(profile.audio_bitrate, 0.192);
  const mb = ((videoMbps + audioMbps) * effSec) / 8.0;
  return { mb, effSec, videoMbps };
}

function FpsSparkline({ points }: { points: number[] }) {
  const pathData = useMemo(() => {
    if (points.length < 2) return '';
    const maxVal = Math.max(60, ...points) * 1.1;
    const w = 260;
    const h = 48;
    return points
      .map((v, i) => {
        const x = (i / (points.length - 1)) * w;
        const y = h - Math.min(1, v / maxVal) * (h - 6) - 3;
        return `${i === 0 ? 'M' : 'L'}${x.toFixed(1)},${y.toFixed(1)}`;
      })
      .join(' ');
  }, [points]);

  return (
    <svg viewBox="0 0 260 48" className="h-12 w-full overflow-visible">
      <defs>
        <linearGradient id="fpsGrad" x1="0" y1="0" x2="1" y2="0">
          <stop offset="0%" stopColor="#38bdf8" />
          <stop offset="100%" stopColor="#ff66aa" />
        </linearGradient>
      </defs>
      <line x1="0" y1="24" x2="260" y2="24" stroke="#253052" strokeDasharray="3 3" strokeWidth="1" />
      {pathData ? (
        <path d={pathData} fill="none" stroke="url(#fpsGrad)" strokeWidth="2.5" strokeLinecap="round" strokeLinejoin="round" />
      ) : (
        <text x="130" y="28" textAnchor="middle" fill="#64748b" fontSize="11">
          FPS telemetry appears during render
        </text>
      )}
    </svg>
  );
}

export default function App() {
  const initial = useMemo(() => loadPrefs(), []);
  const [activeTab, setActiveTab] = useState<StudioTab>('files');
  const [engine, setEngine] = useState<EngineMode>(initial.engine);
  const [replayPath, setReplayPath] = useState('');
  const [mapPath, setMapPath] = useState('');
  const [osuDir, setOsuDir] = useState(initial.osuDir);
  const [skinPath, setSkinPath] = useState(initial.skinPath);
  const [dualMode, setDualMode] = useState(false);
  const [replay2Path, setReplay2Path] = useState('');
  const [skin2Path, setSkin2Path] = useState('');
  const [startSeconds, setStartSeconds] = useState('');
  const [endSeconds, setEndSeconds] = useState('');
  const [scoreMode, setScoreMode] = useState<'auto' | 'v1' | 'v2' | 'lazer'>('auto');
  const [songsDir, setSongsDir] = useState(initial.songsDir);
  const [skinsDir, setSkinsDir] = useState(initial.skinsDir);
  const [replaysDir, setReplaysDir] = useState(`${initial.osuDir || DEFAULT_OSU_DIR}\\Replays`);
  const [availableSkins, setAvailableSkins] = useState<SkinItem[]>([]);
  const [outPath, setOutPath] = useState('');
  const [isDragging, setIsDragging] = useState(false);
  const [droppedLabel, setDroppedLabel] = useState('');

  const [profile, setProfile] = useState<RenderProfile>(initial.profile);
  const [presets, setPresets] = useState<PresetItem[]>([]);
  const [selectedPreset, setSelectedPreset] = useState('');
  const [presetSaveName, setPresetSaveName] = useState('');
  const [showSaveInput, setShowSaveInput] = useState(false);

  const [maxSeconds, setMaxSeconds] = useState(initial.maxSeconds);
  const [offline, setOffline] = useState(initial.offline);
  const [noAudio, setNoAudio] = useState(initial.noAudio);

  const [meta, setMeta] = useState<InspectResponse | null>(null);
  const [previewKeyCount, setPreviewKeyCount] = useState<number>(4);
  const [inspecting, setInspecting] = useState(false);

  const [jobId, setJobId] = useState<string | null>(null);
  const [rendering, setRendering] = useState(false);
  const [stage, setStage] = useState('Idle — ready to render');
  const [progress, setProgress] = useState<ProgressState>({
    frame: 0,
    total_frames: 0,
    percent: 0,
    fps: 0,
    elapsed: 0,
    eta: 0,
    engineName: '',
  });
  const [fpsHistory, setFpsHistory] = useState<number[]>([]);
  const [logs, setLogs] = useState<string[]>([]);
  const [results, setResults] = useState<EngineResult[]>([]);
  const [videoVariant, setVideoVariant] = useState<'go' | 'py' | 'mercuryc' | ''>('');
  const [videoReady, setVideoReady] = useState(false);
  const [errorMsg, setErrorMsg] = useState('');
  const [infoMsg, setInfoMsg] = useState('');

  // StreamCompanion Live Webserver & WebSocket integration
  const [scStatus, setScStatus] = useState<{
    installed: boolean;
    running: boolean;
    web_ready: boolean;
    http_url: string;
    ws_url: string;
    overlays: string[];
  }>({
    installed: false,
    running: false,
    web_ready: false,
    http_url: 'http://localhost:20727',
    ws_url: 'ws://localhost:20727/tokens',
    overlays: [],
  });
  const [scOverlay, setScOverlay] = useState('SC_URBar');
  const [scShowFrame, setScShowFrame] = useState(false);
  const [scTokens, setScTokens] = useState<Record<string, unknown>>({});
  const [scBusy, setScBusy] = useState(false);
  const scWsRef = useRef<WebSocket | null>(null);

  const wsRef = useRef<WebSocket | null>(null);
  const logEndRef = useRef<HTMLDivElement | null>(null);

  const updateProfile = <K extends keyof RenderProfile>(key: K, val: RenderProfile[K]) => {
    setProfile((prev) => ({ ...prev, [key]: val }));
  };

  const resPreset = useMemo(() => {
    if (profile.width === 1280 && profile.height === 720) return '720p';
    if (profile.width === 1920 && profile.height === 1080) return '1080p';
    if (profile.width === 2560 && profile.height === 1440) return '1440p';
    if (profile.width === 3840 && profile.height === 2160) return '4k';
    return 'custom';
  }, [profile.width, profile.height]);

  const sizeEst = useMemo(
    () =>
      estimateFileSize(
        profile,
        meta?.duration_sec || 0,
        meta?.rate_multiplier || 1.0,
        maxSeconds,
        noAudio,
      ),
    [profile, meta?.duration_sec, meta?.rate_multiplier, maxSeconds, noAudio],
  );

  useEffect(() => {
    const prefs: SavedPrefs = {
      engine,
      osuDir,
      songsDir,
      skinsDir,
      skinPath,
      offline,
      noAudio,
      maxSeconds,
      profile,
    };
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(prefs));
    } catch {
      // ignore
    }
  }, [engine, osuDir, songsDir, skinsDir, skinPath, offline, noAudio, maxSeconds, profile]);

  async function fetchPresets() {
    try {
      const resp = await fetch('/api/presets');
      if (resp.ok) {
        const data = await resp.json();
        setPresets(data.presets || []);
      }
    } catch {
      // ignore
    }
  }

  async function handleSavePreset() {
    const name = presetSaveName.trim();
    if (!name) return;
    try {
      const resp = await fetch('/api/presets', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name, config: profile }),
      });
      if (resp.ok) {
        const data = await resp.json();
        setPresets(data.presets || []);
        setSelectedPreset(name);
        setPresetSaveName('');
        setShowSaveInput(false);
        setInfoMsg(`Saved preset "${name}" to presets/`);
        setTimeout(() => setInfoMsg(''), 3500);
      } else {
        const err = await resp.json().catch(() => ({ detail: resp.statusText }));
        setErrorMsg(err.detail || 'Failed to save preset');
      }
    } catch (e) {
      setErrorMsg(`Save preset error: ${String(e)}`);
    }
  }

  function handleLoadPreset(name: string) {
    setSelectedPreset(name);
    const found = presets.find((p) => p.name === name);
    if (!found) return;
    setProfile({ ...DEFAULT_PROFILE, ...found.config });
    setInfoMsg(`Loaded preset "${name}"`);
    setTimeout(() => setInfoMsg(''), 2500);
  }

  function handleResetDefault() {
    setProfile({ ...DEFAULT_PROFILE });
    setSelectedPreset('');
    setInfoMsg('Reset render settings to default');
    setTimeout(() => setInfoMsg(''), 2500);
  }

  async function applyOsuRoot(dirPath: string) {
    try {
      const resp = await fetch('/api/resolve-osu-dir', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ osu_dir: dirPath }),
      });
      if (resp.ok) {
        const d = await resp.json();
        if (d.osu_dir) setOsuDir(d.osu_dir);
        if (d.songs_dir) setSongsDir(d.songs_dir);
        if (d.skins_dir) {
          setSkinsDir(d.skins_dir);
          void refreshSkins(d.skins_dir);
        }
        if (d.replays_dir) setReplaysDir(d.replays_dir);
      }
    } catch {
      // ignore
    }
  }

  async function refreshSkins(targetDir = skinsDir) {
    if (!targetDir.trim()) {
      setAvailableSkins([]);
      return;
    }
    try {
      const resp = await fetch('/api/list-skins', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ skins_dir: targetDir.trim() }),
      });
      if (resp.ok) {
        const data = await resp.json();
        setAvailableSkins(data.skins || []);
      }
    } catch {
      // ignore
    }
  }

  async function fetchScStatus() {
    try {
      const resp = await fetch('/api/sc/status');
      if (resp.ok) {
        const d = await resp.json();
        setScStatus(d);
        if (d.overlays?.length && !d.overlays.includes(scOverlay)) {
          setScOverlay(d.overlays[0]);
        }
      }
    } catch {
      // ignore
    }
  }

  async function launchSc() {
    setScBusy(true);
    try {
      const resp = await fetch('/api/sc/launch', { method: 'POST' });
      if (resp.ok) {
        const d = await resp.json();
        setScStatus(d);
      }
    } finally {
      setScBusy(false);
    }
  }

  async function stopSc() {
    setScBusy(true);
    try {
      const resp = await fetch('/api/sc/stop', { method: 'POST' });
      if (resp.ok) {
        const d = await resp.json();
        setScStatus(d);
        setScTokens({});
      }
    } finally {
      setScBusy(false);
    }
  }

  useEffect(() => {
    void fetchPresets();
    void fetchScStatus();
    if (skinsDir) {
      void refreshSkins(skinsDir);
    }
  }, []);

  useEffect(() => {
    scWsRef.current?.close();
    scWsRef.current = null;
    if (!scStatus.web_ready) return;

    try {
      const ws = new WebSocket(scStatus.ws_url || 'ws://localhost:20727/tokens');
      scWsRef.current = ws;
      ws.onopen = () => {
        ws.send(JSON.stringify(['ppIfMapEndsNow', 'liveStarRating', 'unstableRate', 'acc', 'combo', 'mapArtistTitle']));
      };
      ws.onmessage = (ev) => {
        try {
          const parsed = JSON.parse(ev.data);
          if (parsed && typeof parsed === 'object') {
            setScTokens((prev) => ({ ...prev, ...parsed }));
          }
        } catch {
          // ignore
        }
      };
    } catch {
      // ignore
    }
    return () => {
      scWsRef.current?.close();
    };
  }, [scStatus.web_ready, scStatus.ws_url]);

  useEffect(() => {
    if (meta?.key_count && meta.key_count >= 4 && meta.key_count <= 10) {
      setPreviewKeyCount(meta.key_count);
    }
  }, [meta?.key_count]);

  useEffect(() => {
    logEndRef.current?.scrollIntoView({ behavior: 'auto' });
  }, [logs]);

  useEffect(() => {
    return () => {
      wsRef.current?.close();
    };
  }, []);

  async function triggerInspect(nextReplay = replayPath, nextMap = mapPath, nextSongs = songsDir, nextOffline = offline) {
    if (!nextReplay.trim() && !nextMap.trim()) return;
    setInspecting(true);
    setErrorMsg('');
    try {
      const resp = await fetch('/api/inspect', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          replay_path: nextReplay.trim(),
          map_path: nextMap.trim(),
          songs_dir: nextSongs.trim(),
          offline: nextOffline,
        }),
      });
      const data: InspectResponse = await resp.json();
      setMeta(data);
      if (data.auto_matched_map) {
        setMapPath(data.auto_matched_map);
        setLogs((prev) => [...prev, `[Smart Lookup] Matched .osu via MD5: ${data.auto_matched_map}`]);
      } else if (data.map_path === '' && nextMap) {
        setMapPath('');
      }
      if (!data.ok && data.error) {
        setErrorMsg(data.error);
      }
    } catch (e) {
      setErrorMsg(`Inspect failed: ${String(e)}`);
    } finally {
      setInspecting(false);
    }
  }

  async function handleBrowse(kind: 'replay' | 'map' | 'skin_file' | 'skin_dir' | 'osu_dir' | 'skins_dir' | 'songs_dir' | 'out') {
    const initialDir =
      kind === 'replay' ? replaysDir : kind === 'osu_dir' ? osuDir : kind === 'songs_dir' ? songsDir : kind === 'skins_dir' ? skinsDir : '';
    try {
      const resp = await fetch('/api/browse', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ kind, initial_dir: initialDir }),
      });
      const data = await resp.json();
      const picked: string = data.path || '';
      if (!picked) return;
      if (kind === 'osu_dir') {
        void applyOsuRoot(picked);
      } else if (kind === 'replay') {
        setReplayPath(picked);
        setMapPath('');
        setDroppedLabel(picked.split(/[\\/]/).pop() || picked);
        void triggerInspect(picked, '', songsDir, offline);
      } else if (kind === 'map') {
        setMapPath(picked);
        void triggerInspect(replayPath, picked, songsDir, offline);
      } else if (kind === 'skin_file' || kind === 'skin_dir') {
        setSkinPath(picked);
      } else if (kind === 'skins_dir') {
        setSkinsDir(picked);
        void refreshSkins(picked);
      } else if (kind === 'songs_dir') {
        setSongsDir(picked);
        void triggerInspect(replayPath, mapPath, picked, offline);
      } else if (kind === 'out') {
        setOutPath(picked);
      }
    } catch (e) {
      setErrorMsg(`Browse dialog error: ${String(e)}`);
    }
  }

  async function handleDropFiles(e: DragEvent<HTMLDivElement>) {
    e.preventDefault();
    e.stopPropagation();
    setIsDragging(false);
    const files = Array.from(e.dataTransfer.files || []);
    if (files.length === 0) return;

    let nextReplay = replayPath;
    let nextMap = mapPath;
    let droppedReplay = false;
    let droppedMap = false;

    for (const f of files) {
      const low = f.name.toLowerCase();
      let kind: 'replay' | 'map' | 'skin' | null = null;
      if (low.endsWith('.osr')) kind = 'replay';
      else if (low.endsWith('.osu')) kind = 'map';
      else if (low.endsWith('.osk') || low.endsWith('.zip')) kind = 'skin';
      if (!kind) continue;

      try {
        const buf = await f.arrayBuffer();
        const resp = await fetch(
          `/api/upload-file?kind=${encodeURIComponent(kind)}&filename=${encodeURIComponent(f.name)}`,
          {
            method: 'POST',
            headers: { 'Content-Type': 'application/octet-stream' },
            body: buf,
          },
        );
        if (!resp.ok) throw new Error(`Upload failed (${resp.status})`);
        const saved = await resp.json();
        if (kind === 'replay') {
          nextReplay = saved.path;
          setReplayPath(saved.path);
          setDroppedLabel(f.name);
          droppedReplay = true;
        } else if (kind === 'map') {
          nextMap = saved.path;
          setMapPath(saved.path);
          droppedMap = true;
        } else if (kind === 'skin') {
          setSkinPath(saved.path);
        }
      } catch (err) {
        setErrorMsg(`Drop upload error (${f.name}): ${String(err)}`);
      }
    }

    if (droppedReplay && !droppedMap) {
      nextMap = '';
      setMapPath('');
    }
    if (droppedReplay || droppedMap) {
      void triggerInspect(nextReplay, nextMap, songsDir, offline);
    }
  }

  function handleResPresetChange(preset: '720p' | '1080p' | '1440p' | '4k' | 'custom') {
    if (preset === '720p') {
      setProfile((p) => ({ ...p, width: 1280, height: 720 }));
    } else if (preset === '1080p') {
      setProfile((p) => ({ ...p, width: 1920, height: 1080 }));
    } else if (preset === '1440p') {
      setProfile((p) => ({ ...p, width: 2560, height: 1440 }));
    } else if (preset === '4k') {
      setProfile((p) => ({ ...p, width: 3840, height: 2160 }));
    }
  }

  async function startRender() {
    if (!mapPath.trim() || !replayPath.trim()) {
      setErrorMsg('Please select both a .osu beatmap and .osr replay file.');
      return;
    }
    setErrorMsg('');
    setLogs([]);
    setResults([]);
    setFpsHistory([]);
    setVideoReady(false);
    setVideoVariant('');
    setProgress({ frame: 0, total_frames: 0, percent: 0, fps: 0, elapsed: 0, eta: 0, engineName: '' });
    setStage('Starting render job...');
    setRendering(true);

    try {
      const resp = await fetch('/api/render', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          engine: dualMode && engine !== 'mercuryc' ? 'go' : engine,
          map_path: mapPath.trim(),
          replay_path: replayPath.trim(),
          skin_path: skinPath.trim(),
          dual_mode: dualMode,
          replay2_path: replay2Path.trim(),
          skin2_path: skin2Path.trim(),
          start_seconds: startSeconds.trim(),
          end_seconds: endSeconds.trim(),
          score_mode: scoreMode,
          out_path: outPath.trim(),
          ...profile,
          max_seconds: maxSeconds,
          offline,
          no_audio: noAudio,
        }),
      });
      if (!resp.ok) {
        const err = await resp.json().catch(() => ({ detail: resp.statusText }));
        throw new Error(err.detail || resp.statusText);
      }
      const { job_id } = await resp.json();
      setJobId(job_id);

      const proto = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
      const ws = new WebSocket(`${proto}//${window.location.host}/ws/logs/${job_id}`);
      wsRef.current = ws;

      ws.onmessage = (ev) => {
        const msg = JSON.parse(ev.data);
        if (msg.type === 'stage') {
          setStage(msg.stage);
        } else if (msg.type === 'progress') {
          setProgress({
            frame: msg.frame,
            total_frames: msg.total_frames,
            percent: msg.percent,
            fps: msg.fps,
            elapsed: msg.elapsed,
            eta: msg.eta,
            engineName: msg.engine_name || '',
          });
          setFpsHistory((prev) => [...prev.slice(-60), msg.fps]);
        } else if (msg.type === 'log') {
          setLogs((prev) => [...prev.slice(-600), msg.line]);
        } else if (msg.type === 'done') {
          setResults(msg.results || []);
          setProgress((p) => ({ ...p, percent: 100 }));
          setStage('Render completed');
          setRendering(false);
          setVideoReady(true);
          if (msg.outputs?.go) setVideoVariant('go');
          else if (msg.outputs?.mercuryc) setVideoVariant('mercuryc');
          else if (msg.outputs?.py) setVideoVariant('py');
        } else if (msg.type === 'cancelled') {
          setStage('Cancelled cleanly');
          setLogs((prev) => [...prev, `[Cancelled] ${msg.message}`]);
          setRendering(false);
        } else if (msg.type === 'error') {
          setStage('Failed');
          setErrorMsg(msg.message || 'Render error');
          setLogs((prev) => [...prev, `[Error] ${msg.message}`]);
          setRendering(false);
        }
      };

      ws.onerror = () => {
        setErrorMsg('WebSocket connection error while streaming logs.');
      };
    } catch (e) {
      setErrorMsg(String(e));
      setRendering(false);
      setStage('Idle');
    }
  }

  async function cancelRender() {
    if (!jobId) return;
    setStage('Cancelling render & terminating FFmpeg...');
    try {
      await fetch(`/api/render/${jobId}`, { method: 'DELETE' });
    } catch (e) {
      setErrorMsg(`Cancel error: ${String(e)}`);
    }
  }

  const videoSrc = jobId && videoReady ? `/api/video/${jobId}${videoVariant ? `?variant=${videoVariant}` : ''}` : '';

  return (
    <div className="min-h-screen bg-[#0d101a] text-slate-100 flex flex-col">
      {/* Top Studio Bar + Preset Profile Manager */}
      <header className="border-b border-[#222a44] bg-[#121626]/95 backdrop-blur px-6 py-3 flex flex-wrap items-center justify-between gap-3">
        <div className="flex items-center gap-3">
          <div className="h-9 w-9 rounded-xl bg-gradient-to-br from-sky-400 to-pink-500 flex items-center justify-center shadow-lg shadow-pink-500/20">
            <Disc className="h-5 w-5 text-white" />
          </div>
          <div>
            <h1 className="text-lg font-extrabold tracking-wider text-white">MAVIER STUDIO</h1>
            <p className="text-xs text-slate-400">
              Multi-Mode osu! Replay Renderer (Mania • Taiko • Catch) • Go, Python &amp; MercuryC
            </p>
          </div>
        </div>

        {/* Preset Profile Manager */}
        <div className="flex flex-wrap items-center gap-2 text-xs">
          <span className="text-slate-400 font-bold uppercase tracking-wider">Preset:</span>
          <select
            value={selectedPreset}
            onChange={(e) => handleLoadPreset(e.target.value)}
            className="rounded-lg bg-[#0d101a] border border-[#2d385c] px-2.5 py-1.5 text-xs text-slate-200 min-w-[200px]"
          >
            <option value="">-- Select Profile --</option>
            {presets.map((p) => (
              <option key={p.name} value={p.name}>
                {p.name}
              </option>
            ))}
          </select>

          {showSaveInput ? (
            <div className="flex items-center gap-1.5">
              <input
                value={presetSaveName}
                onChange={(e) => setPresetSaveName(e.target.value)}
                onKeyDown={(e) => {
                  if (e.key === 'Enter') void handleSavePreset();
                  if (e.key === 'Escape') setShowSaveInput(false);
                }}
                placeholder="Preset name..."
                autoFocus
                className="rounded-lg bg-[#0d101a] border border-sky-400 px-2.5 py-1.5 text-xs w-36 focus:outline-none"
              />
              <button
                type="button"
                onClick={() => void handleSavePreset()}
                className="px-2.5 py-1.5 rounded-lg bg-sky-500 hover:bg-sky-400 text-slate-950 font-bold"
              >
                Save
              </button>
              <button
                type="button"
                onClick={() => setShowSaveInput(false)}
                className="px-2 py-1.5 rounded-lg bg-[#222b47] text-slate-300"
              >
                ×
              </button>
            </div>
          ) : (
            <button
              type="button"
              onClick={() => setShowSaveInput(true)}
              className="flex items-center gap-1 px-2.5 py-1.5 rounded-lg bg-[#1e2742] hover:bg-[#293559] border border-[#324069] text-sky-300 font-semibold"
            >
              <Save className="h-3.5 w-3.5" /> Save Preset
            </button>
          )}

          <button
            type="button"
            onClick={handleResetDefault}
            className="flex items-center gap-1 px-2.5 py-1.5 rounded-lg bg-[#1e2742] hover:bg-[#293559] border border-[#324069] text-slate-300 font-semibold"
          >
            <RotateCcw className="h-3.5 w-3.5" /> Reset
          </button>
        </div>
      </header>

      {errorMsg && (
        <div className="mx-6 mt-3 rounded-xl border border-red-500/40 bg-red-950/50 px-4 py-2 text-sm text-red-200 flex items-center justify-between">
          <span>{errorMsg}</span>
          <button onClick={() => setErrorMsg('')} className="text-xs underline text-red-300 hover:text-white">
            Dismiss
          </button>
        </div>
      )}
      {infoMsg && (
        <div className="mx-6 mt-3 rounded-xl border border-emerald-500/40 bg-emerald-950/40 px-4 py-2 text-xs text-emerald-200 font-semibold">
          {infoMsg}
        </div>
      )}

      {/* Main Studio Grid */}
      <main className="flex-1 grid grid-cols-1 lg:grid-cols-12 gap-5 p-5 max-w-[1720px] w-full mx-auto">
        {/* LEFT COLUMN: 4-Tab Studio Controls */}
        <section className="lg:col-span-5 flex flex-col gap-4">
          {/* Tab Bar */}
          <div className="grid grid-cols-4 gap-1.5 rounded-2xl bg-[#151a2b] border border-[#252f4d] p-1.5">
            {([
              { id: 'files', label: 'Files', icon: FolderOpen },
              { id: 'video', label: 'Video', icon: Film },
              { id: 'visual', label: 'Visual / MB', icon: Eye },
              { id: 'hud', label: 'HUD / Intro', icon: Layout },
            ] as const).map((t) => {
              const Icon = t.icon;
              const active = activeTab === t.id;
              return (
                <button
                  key={t.id}
                  type="button"
                  onClick={() => setActiveTab(t.id)}
                  className={`flex items-center justify-center gap-1.5 rounded-xl py-2 px-2 text-xs font-bold transition ${
                    active
                      ? 'bg-gradient-to-r from-pink-500/90 to-sky-500/90 text-white shadow-md'
                      : 'text-slate-400 hover:text-white hover:bg-[#1e253d]'
                  }`}
                >
                  <Icon className="h-3.5 w-3.5" />
                  <span>{t.label}</span>
                </button>
              );
            })}
          </div>

          {/* TAB 1: FILES & ENGINE */}
          {activeTab === 'files' && (
            <div className="rounded-2xl bg-[#151a2b] border border-[#252f4d] p-4 space-y-3.5">
              {/* Engine Selector */}
              <div className="space-y-2">
                <div className="flex items-center gap-2 text-xs font-bold uppercase tracking-wider text-slate-400">
                  <Cpu className="h-4 w-4 text-sky-400" /> Render Engine &amp; Mode
                </div>
                <div className="grid grid-cols-2 sm:grid-cols-4 gap-2">
                  {([
                    { id: 'go', label: 'Go Engine', sub: 'Async PBO' },
                    { id: 'py', label: 'Python Engine', sub: 'ModernGL' },
                    { id: 'mercuryc', label: 'MercuryC', sub: 'CUDA + NV12' },
                    { id: 'both', label: 'Benchmark All', sub: 'Compare' },
                  ] as const).map((opt) => {
                    const active = engine === opt.id;
                    return (
                      <button
                        key={opt.id}
                        type="button"
                        onClick={() => setEngine(opt.id)}
                        className={`rounded-xl border p-2.5 text-left transition ${
                          active
                            ? 'border-pink-500 bg-pink-500/15 text-white shadow-md shadow-pink-500/10'
                            : 'border-[#283252] bg-[#0f1320] text-slate-300 hover:border-sky-400/50'
                        }`}
                      >
                        <div className="text-sm font-bold">{opt.label}</div>
                        <div className="text-[11px] text-slate-400">{opt.sub}</div>
                      </button>
                    );
                  })}
                </div>
              </div>

              {/* Drag & Drop Replay Zone */}
              <div
                onDragOver={(e) => {
                  e.preventDefault();
                  setIsDragging(true);
                }}
                onDragLeave={() => setIsDragging(false)}
                onDrop={(e) => void handleDropFiles(e)}
                onClick={() => void handleBrowse('replay')}
                className={`cursor-pointer rounded-xl border-2 border-dashed p-3.5 text-center transition ${
                  isDragging
                    ? 'border-pink-400 bg-pink-500/15 scale-[1.01]'
                    : 'border-[#33436e] bg-[#0e1220] hover:border-sky-400/70'
                }`}
              >
                <UploadCloud className={`h-5 w-5 mx-auto mb-1 ${isDragging ? 'text-pink-300' : 'text-sky-400'}`} />
                <div className="text-xs font-bold text-white">
                  {droppedLabel ? `Replay Loaded: ${droppedLabel}` : 'Drag & Drop Replay (.osr) Here'}
                </div>
                <div className="text-[11px] text-slate-400 mt-0.5">
                  Auto-matches .osu via MD5 from Songs Directory • Click to browse
                </div>
              </div>

              <div className="space-y-2.5 text-xs">
                {/* Explicit Dual Mode (P1 vs P2 Comparison) & Section Renders */}
                <div className="rounded-xl border border-[#2d3b61] bg-[#0e1322] p-3 space-y-2.5">
                  <div className="flex items-center justify-between gap-2">
                    <div>
                      <div className="text-[11px] font-extrabold uppercase tracking-wider text-emerald-400">
                        Dual Mode (P1 vs P2 Comparison)
                      </div>
                      <div className="text-[10px] text-slate-400">
                        Split-screen • Music only (hitsounds disabled) • Go / MercuryC
                      </div>
                    </div>
                    <label className="flex items-center gap-2 cursor-pointer select-none">
                      <input
                        type="checkbox"
                        checked={dualMode}
                        onChange={(e) => {
                          setDualMode(e.target.checked);
                          if (e.target.checked && engine !== 'mercuryc') setEngine('go');
                        }}
                        className="h-4 w-4 accent-emerald-400"
                      />
                      <span className="font-bold text-white">{dualMode ? 'ON' : 'OFF'}</span>
                    </label>
                  </div>

                  {dualMode && (
                    <div className="space-y-2 pt-1 border-t border-[#223052]">
                      <div className="flex gap-1.5">
                        <input
                          value={replay2Path}
                          onChange={(e) => setReplay2Path(e.target.value)}
                          placeholder="Player 2 Replay (.osr)..."
                          className="flex-1 rounded-lg border border-[#283252] bg-[#0a0d16] px-2.5 py-1.5 text-xs text-white focus:border-emerald-400 focus:outline-none"
                        />
                        <button
                          type="button"
                          onClick={async () => {
                            try {
                              const r = await fetch('/api/browse', {
                                method: 'POST',
                                headers: { 'Content-Type': 'application/json' },
                                body: JSON.stringify({ kind: 'replay', initial_dir: osuDir }),
                              });
                              const d = await r.json();
                              if (d.path) setReplay2Path(d.path);
                            } catch {
                              // ignore
                            }
                          }}
                          className="rounded-lg border border-[#2f3d66] bg-[#161e34] px-2.5 py-1.5 font-semibold text-slate-200 hover:border-emerald-400"
                        >
                          Browse P2
                        </button>
                      </div>
                      <select
                        value={skin2Path}
                        onChange={(e) => setSkin2Path(e.target.value)}
                        className="w-full rounded-lg border border-[#283252] bg-[#0a0d16] px-2.5 py-1.5 text-xs text-white focus:border-emerald-400 focus:outline-none"
                      >
                        <option value="">Skin P2: Same as P1</option>
                        {availableSkins.map((s) => (
                          <option key={s.path} value={s.path}>
                            Skin P2: {s.name}
                          </option>
                        ))}
                      </select>
                      <EndingDesignPicker
                        value={profile.ending_design}
                        duration={profile.ending_duration}
                        onChangeDesign={(code) => updateProfile('ending_design', code)}
                        onChangeDuration={(dur) => updateProfile('ending_duration', dur)}
                      />
                    </div>
                  )}

                  <div className="grid grid-cols-3 gap-1.5 pt-1 border-t border-[#223052]">
                    <input
                      value={startSeconds}
                      onChange={(e) => setStartSeconds(e.target.value)}
                      placeholder="Start (00:30)"
                      className="rounded-lg border border-[#283252] bg-[#0a0d16] px-2 py-1.5 text-xs text-white focus:border-sky-400 focus:outline-none"
                    />
                    <input
                      value={endSeconds}
                      onChange={(e) => setEndSeconds(e.target.value)}
                      placeholder="End (01:45)"
                      className="rounded-lg border border-[#283252] bg-[#0a0d16] px-2 py-1.5 text-xs text-white focus:border-sky-400 focus:outline-none"
                    />
                    <select
                      value={scoreMode}
                      onChange={(e) => setScoreMode(e.target.value as 'auto' | 'v1' | 'v2' | 'lazer')}
                      className="rounded-lg border border-[#283252] bg-[#0a0d16] px-2 py-1.5 text-xs text-white focus:border-sky-400 focus:outline-none"
                    >
                      <option value="auto">Score: Auto</option>
                      <option value="v1">ScoreV1</option>
                      <option value="v2">ScoreV2</option>
                      <option value="lazer">Lazer</option>
                    </select>
                  </div>
                </div>

                {/* osu! Root Directory */}
                <div>
                  <label className="block font-extrabold text-pink-400 mb-1">
                    osu! Root Directory (auto-fills Songs, Skins &amp; Replays)
                  </label>
                  <div className="flex gap-2">
                    <input
                      value={osuDir}
                      onChange={(e) => setOsuDir(e.target.value)}
                      onBlur={() => void applyOsuRoot(osuDir)}
                      placeholder="D:\G\osu!\osu!"
                      className="flex-1 rounded-lg bg-[#0d101a] border border-pink-500/40 px-3 py-1.5 focus:outline-none focus:border-pink-400"
                    />
                    <button
                      type="button"
                      onClick={() => void handleBrowse('osu_dir')}
                      className="px-3 py-1.5 rounded-lg bg-pink-500/20 hover:bg-pink-500/30 border border-pink-500/40 text-pink-200 font-bold"
                    >
                      Folder
                    </button>
                  </div>
                </div>

                {/* Songs + Skins Dir */}
                <div className="grid grid-cols-2 gap-2">
                  <div>
                    <label className="block font-bold text-sky-300 mb-1">Songs Directory</label>
                    <div className="flex gap-1">
                      <input
                        value={songsDir}
                        onChange={(e) => setSongsDir(e.target.value)}
                        onBlur={() => void triggerInspect()}
                        className="flex-1 min-w-0 rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                      />
                      <button
                        type="button"
                        onClick={() => void handleBrowse('songs_dir')}
                        className="px-2 py-1.5 rounded-lg bg-[#222b47] hover:bg-[#2c385c] font-semibold"
                      >
                        ...
                      </button>
                    </div>
                  </div>
                  <div>
                    <label className="block font-bold text-pink-300 mb-1">Skins Directory</label>
                    <div className="flex gap-1">
                      <input
                        value={skinsDir}
                        onChange={(e) => setSkinsDir(e.target.value)}
                        onBlur={() => void refreshSkins()}
                        className="flex-1 min-w-0 rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                      />
                      <button
                        type="button"
                        onClick={() => void handleBrowse('skins_dir')}
                        className="px-2 py-1.5 rounded-lg bg-[#222b47] hover:bg-[#2c385c] font-semibold"
                      >
                        ...
                      </button>
                      <button
                        type="button"
                        onClick={() => void refreshSkins()}
                        className="px-2 py-1.5 rounded-lg bg-[#222b47] hover:bg-[#2c385c]"
                        title="Rescan Skins"
                      >
                        <RefreshCw className="h-3.5 w-3.5" />
                      </button>
                    </div>
                  </div>
                </div>

                {/* Skin Selector */}
                <div>
                  <label className="block font-semibold text-slate-300 mb-1">
                    Skin Selector ({availableSkins.length} found)
                  </label>
                  <select
                    value={availableSkins.some((s) => s.path === skinPath) ? skinPath : ''}
                    onChange={(e) => setSkinPath(e.target.value)}
                    className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                  >
                    <option value="">Procedural Default (Auto 4K–10K)</option>
                    {availableSkins.map((s) => (
                      <option key={s.path} value={s.path}>
                        [{s.kind === 'osk' ? '.osk' : 'Dir'}] {s.name}
                      </option>
                    ))}
                  </select>
                </div>

                {/* Replay & Beatmap */}
                <div>
                  <div className="flex items-center justify-between mb-1">
                    <label className="font-semibold text-slate-300">Replay (.osr)</label>
                    <button
                      type="button"
                      onClick={() => void triggerInspect()}
                      disabled={inspecting}
                      className="text-[11px] text-sky-400 hover:underline font-semibold"
                    >
                      {inspecting ? 'Inspecting...' : 'Refresh Metadata'}
                    </button>
                  </div>
                  <div className="flex gap-2">
                    <input
                      value={replayPath}
                      onChange={(e) => setReplayPath(e.target.value)}
                      onBlur={() => void triggerInspect()}
                      placeholder="Select .osr replay..."
                      className="flex-1 rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                    />
                    <button
                      type="button"
                      onClick={() => void handleBrowse('replay')}
                      className="px-3 py-1.5 rounded-lg bg-[#222b47] hover:bg-[#2c385c] font-semibold"
                    >
                      Browse
                    </button>
                  </div>
                </div>

                <div>
                  <label className="block font-semibold text-slate-300 mb-1">Beatmap (.osu)</label>
                  <div className="flex gap-2">
                    <input
                      value={mapPath}
                      onChange={(e) => setMapPath(e.target.value)}
                      onBlur={() => void triggerInspect()}
                      placeholder="Auto-filled via MD5 or browse .osu..."
                      className="flex-1 rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                    />
                    <button
                      type="button"
                      onClick={() => void handleBrowse('map')}
                      className="px-3 py-1.5 rounded-lg bg-[#222b47] hover:bg-[#2c385c] font-semibold"
                    >
                      Browse
                    </button>
                  </div>
                </div>

                <div>
                  <label className="block font-semibold text-slate-300 mb-1">Active Skin Path (.osk or Folder)</label>
                  <div className="flex gap-1.5">
                    <input
                      value={skinPath}
                      onChange={(e) => setSkinPath(e.target.value)}
                      placeholder="Optional custom .osk / folder"
                      className="flex-1 rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                    />
                    <button
                      type="button"
                      onClick={() => void handleBrowse('skin_file')}
                      className="px-2.5 py-1.5 rounded-lg bg-[#222b47] hover:bg-[#2c385c] font-semibold"
                    >
                      .osk
                    </button>
                    <button
                      type="button"
                      onClick={() => void handleBrowse('skin_dir')}
                      className="px-2.5 py-1.5 rounded-lg bg-[#222b47] hover:bg-[#2c385c] font-semibold"
                    >
                      Dir
                    </button>
                  </div>
                </div>

                <div>
                  <label className="block font-semibold text-slate-300 mb-1">Output Video (.mp4)</label>
                  <div className="flex gap-2">
                    <input
                      value={outPath}
                      onChange={(e) => setOutPath(e.target.value)}
                      placeholder="Auto-generated in output/ if left blank"
                      className="flex-1 rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                    />
                    <button
                      type="button"
                      onClick={() => void handleBrowse('out')}
                      className="px-3 py-1.5 rounded-lg bg-[#222b47] hover:bg-[#2c385c] font-semibold"
                    >
                      Save As
                    </button>
                  </div>
                </div>

                <div className="grid grid-cols-3 gap-2 pt-1 items-center">
                  <div>
                    <label className="block text-slate-400 mb-1">Max Sec (0=Full)</label>
                    <input
                      type="number"
                      min={0}
                      max={3600}
                      step={1}
                      value={maxSeconds}
                      onChange={(e) => setMaxSeconds(Number(e.target.value) || 0)}
                      className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                    />
                  </div>
                  <label className="flex items-center gap-2 pt-4 cursor-pointer">
                    <input
                      type="checkbox"
                      checked={offline}
                      onChange={(e) => setOffline(e.target.checked)}
                      className="accent-pink-500 h-4 w-4"
                    />
                    <span>Offline Mode</span>
                  </label>
                  <label className="flex items-center gap-2 pt-4 cursor-pointer">
                    <input
                      type="checkbox"
                      checked={noAudio}
                      onChange={(e) => setNoAudio(e.target.checked)}
                      className="accent-sky-400 h-4 w-4"
                    />
                    <span>Mute Audio</span>
                  </label>
                </div>
              </div>
            </div>
          )}

          {/* TAB 2: VIDEO & ENCODER */}
          {activeTab === 'video' && (
            <div className="rounded-2xl bg-[#151a2b] border border-[#252f4d] p-4 space-y-3.5 text-xs">
              <div className="flex items-center gap-2 font-bold uppercase tracking-wider text-slate-400">
                <Film className="h-4 w-4 text-sky-400" /> Resolution, Codec &amp; NVENC Rate Control
              </div>

              <div className="grid grid-cols-2 gap-3">
                <div>
                  <label className="block text-slate-300 font-semibold mb-1">Resolution Preset</label>
                  <select
                    value={resPreset}
                    onChange={(e) => handleResPresetChange(e.target.value as '720p' | '1080p' | '1440p' | '4k' | 'custom')}
                    className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-2"
                  >
                    <option value="720p">1280 × 720 (720p HD)</option>
                    <option value="1080p">1920 × 1080 (1080p FHD)</option>
                    <option value="1440p">2560 × 1440 (1440p QHD)</option>
                    <option value="4k">3840 × 2160 (4K UHD)</option>
                    <option value="custom">Custom Resolution</option>
                  </select>
                </div>
                <div>
                  <label className="block text-slate-300 font-semibold mb-1">Frame Rate (FPS)</label>
                  <div className="flex gap-1.5">
                    <input
                      type="number"
                      min={24}
                      max={480}
                      value={profile.fps}
                      onChange={(e) => updateProfile('fps', Math.max(24, Number(e.target.value) || 60))}
                      className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-2"
                    />
                    {[60, 120, 240].map((f) => (
                      <button
                        key={f}
                        type="button"
                        onClick={() => updateProfile('fps', f)}
                        className={`px-2 rounded-lg font-bold border ${
                          profile.fps === f
                            ? 'bg-sky-500/20 border-sky-400 text-sky-200'
                            : 'bg-[#0d101a] border-[#293352] text-slate-400'
                        }`}
                      >
                        {f}
                      </button>
                    ))}
                  </div>
                </div>
              </div>

              <div className="grid grid-cols-2 gap-3">
                <div>
                  <label className="block text-slate-300 font-semibold mb-1">Width (px)</label>
                  <input
                    type="number"
                    min={320}
                    max={7680}
                    step={2}
                    value={profile.width}
                    onChange={(e) => updateProfile('width', Math.max(320, Number(e.target.value) || 1920))}
                    className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-2"
                  />
                </div>
                <div>
                  <label className="block text-slate-300 font-semibold mb-1">Height (px)</label>
                  <input
                    type="number"
                    min={240}
                    max={4320}
                    step={2}
                    value={profile.height}
                    onChange={(e) => updateProfile('height', Math.max(240, Number(e.target.value) || 1080))}
                    className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-2"
                  />
                </div>
              </div>

              <div className="grid grid-cols-2 gap-3">
                <div>
                  <label className="block text-slate-300 font-semibold mb-1">GPU Hardware Codec</label>
                  <select
                    value={profile.codec}
                    onChange={(e) => updateProfile('codec', e.target.value as VideoCodec)}
                    className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-2"
                  >
                    <option value="h264_nvenc">H.264 NVENC (Universal)</option>
                    <option value="hevc_nvenc">HEVC / H.265 NVENC (High Efficiency)</option>
                    <option value="av1_nvenc">AV1 NVENC (RTX 40-Series Ultra)</option>
                  </select>
                </div>
                <div>
                  <label className="block text-slate-300 font-semibold mb-1">Rate Control Mode</label>
                  <select
                    value={profile.rc}
                    onChange={(e) => updateProfile('rc', e.target.value as RateControl)}
                    className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-2"
                  >
                    <option value="cqp">CQP / Constant Quality (CQ)</option>
                    <option value="vbr">VBR / Target Bitrate</option>
                  </select>
                </div>
              </div>

              <div className="grid grid-cols-3 gap-3">
                <div>
                  <label className="block text-slate-300 font-semibold mb-1">Target Bitrate</label>
                  <input
                    value={profile.bitrate}
                    onChange={(e) => updateProfile('bitrate', e.target.value)}
                    disabled={profile.rc !== 'vbr'}
                    placeholder="16M"
                    className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-2 disabled:opacity-40"
                  />
                </div>
                <div>
                  <label className="block text-slate-300 font-semibold mb-1">Max Bitrate</label>
                  <input
                    value={profile.maxrate}
                    onChange={(e) => updateProfile('maxrate', e.target.value)}
                    disabled={profile.rc !== 'vbr'}
                    placeholder="24M"
                    className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-2 disabled:opacity-40"
                  />
                </div>
                <div>
                  <label className="block text-slate-300 font-semibold mb-1">Audio Bitrate</label>
                  <select
                    value={profile.audio_bitrate}
                    onChange={(e) => updateProfile('audio_bitrate', e.target.value)}
                    className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-2"
                  >
                    <option value="128k">128k AAC</option>
                    <option value="192k">192k AAC</option>
                    <option value="256k">256k AAC</option>
                    <option value="320k">320k AAC (Studio)</option>
                  </select>
                </div>
              </div>

              <div>
                <div className="flex justify-between mb-1">
                  <label className="text-slate-300 font-semibold">Constant Quality (CQ: 12 = Best, 35 = Smallest)</label>
                  <span className="font-mono text-sky-300 font-bold">CQ {profile.cq}</span>
                </div>
                <input
                  type="range"
                  min={12}
                  max={35}
                  step={1}
                  value={profile.cq}
                  disabled={profile.rc !== 'cqp'}
                  onChange={(e) => updateProfile('cq', Number(e.target.value))}
                  className="w-full accent-pink-500 disabled:opacity-40"
                />
              </div>

              {/* Live Estimated File Size Calculator */}
              <div className="rounded-xl bg-[#0e1322] border border-sky-500/30 p-3 space-y-1">
                <div className="flex items-center justify-between">
                  <span className="text-sky-300 font-bold uppercase tracking-wider text-[11px]">
                    Live Estimated File Size
                  </span>
                  <span className="text-base font-extrabold text-white font-mono">
                    ~{sizeEst.mb.toFixed(1)} MB
                  </span>
                </div>
                <div className="text-[11px] text-slate-400 flex flex-wrap justify-between gap-2">
                  <span>
                    Duration: {formatSec(sizeEst.effSec)}
                    {meta?.rate_multiplier && meta.rate_multiplier !== 1 ? ` (${meta.rate_multiplier.toFixed(2)}× mod)` : ''}
                  </span>
                  <span>
                    Est. Video: ~{sizeEst.videoMbps.toFixed(1)} Mbps ({profile.codec.replace('_nvenc', '').toUpperCase()})
                  </span>
                </div>
              </div>
            </div>
          )}

          {/* TAB 3: VISUAL & MOTION BLUR */}
          {activeTab === 'visual' && (
            <div className="rounded-2xl bg-[#151a2b] border border-[#252f4d] p-4 space-y-3.5 text-xs">
              <div className="flex items-center gap-2 font-bold uppercase tracking-wider text-slate-400">
                <Sparkles className="h-4 w-4 text-pink-400" /> GPU Sub-Frame Motion Blur (RGBA16F)
              </div>

              <div className="rounded-xl bg-[#0e1322] border border-[#293352] p-3 space-y-3">
                <label className="flex items-center justify-between cursor-pointer">
                  <div>
                    <div className="font-bold text-white">Enable GPU Sub-Frame Motion Blur</div>
                    <div className="text-[11px] text-slate-400">
                      Blurs playfield &amp; notes only — HUD &amp; Intro text stay 100% razor-sharp
                    </div>
                  </div>
                  <input
                    type="checkbox"
                    checked={profile.mb_enabled}
                    onChange={(e) => updateProfile('mb_enabled', e.target.checked)}
                    className="accent-pink-500 h-4 w-4"
                  />
                </label>

                <div className="grid grid-cols-2 gap-3">
                  <div>
                    <div className="flex justify-between mb-1">
                      <span className="text-slate-300 font-semibold">Sub-Frame Samples</span>
                      <span className="font-mono text-pink-300 font-bold">{profile.mb_samples}×</span>
                    </div>
                    <input
                      type="range"
                      min={2}
                      max={32}
                      step={1}
                      value={profile.mb_samples}
                      disabled={!profile.mb_enabled}
                      onChange={(e) => updateProfile('mb_samples', Number(e.target.value))}
                      className="w-full accent-pink-500 disabled:opacity-40"
                    />
                  </div>
                  <div>
                    <div className="flex justify-between mb-1">
                      <span className="text-slate-300 font-semibold">Shutter Intensity</span>
                      <span className="font-mono text-sky-300 font-bold">{profile.mb_intensity.toFixed(2)}</span>
                    </div>
                    <input
                      type="range"
                      min={0.05}
                      max={1.0}
                      step={0.05}
                      value={profile.mb_intensity}
                      disabled={!profile.mb_enabled}
                      onChange={(e) => updateProfile('mb_intensity', Number(e.target.value))}
                      className="w-full accent-sky-400 disabled:opacity-40"
                    />
                  </div>
                </div>
              </div>

              <div className="flex items-center gap-2 font-bold uppercase tracking-wider text-slate-400 pt-1">
                <Sliders className="h-4 w-4 text-sky-400" /> Playfield &amp; Non-Destructive Skin Overrides
              </div>

              {(meta?.mode === 1 || meta?.mode === 2) && (
                <div
                  className={`rounded-xl border px-3 py-2.5 text-[11px] leading-relaxed ${
                    meta.mode === 1
                      ? 'bg-amber-500/10 border-amber-400/40 text-amber-100'
                      : 'bg-emerald-500/10 border-emerald-400/40 text-emerald-100'
                  }`}
                >
                  <span className="font-extrabold">
                    {meta.mode === 1 ? 'osu!taiko' : 'osu!catch'} Lazer Scaling Active:
                  </span>{' '}
                  Mania-only overrides (Scroll Speed, Column Width, Hit Position, Upside Down) are automatically
                  bypassed. Background Dim, Motion Blur, and HUD toggles remain active.
                </div>
              )}

              <div className="space-y-2.5">
                <div>
                  <div className="flex justify-between mb-1">
                    <span className="text-slate-300 font-semibold">Scroll Speed</span>
                    <span className="font-mono text-sky-300 font-bold">{profile.scroll_speed.toFixed(1)}</span>
                  </div>
                  <input
                    type="range"
                    min={1}
                    max={40}
                    step={0.5}
                    value={profile.scroll_speed}
                    onChange={(e) => updateProfile('scroll_speed', Number(e.target.value))}
                    className="w-full accent-sky-400"
                  />
                </div>

                <div className="grid grid-cols-2 gap-3">
                  <div>
                    <div className="flex items-center justify-between mb-1">
                      <span className="text-slate-300 font-semibold">Background Dim</span>
                      <div className="flex items-center gap-2">
                        <button
                          type="button"
                          onClick={() => updateProfile('bg_dim', profile.bg_dim >= 0.999 ? 0.72 : 1.0)}
                          className={`px-2 py-0.5 rounded text-[10px] font-bold border transition ${
                            profile.bg_dim >= 0.999
                              ? 'bg-pink-500/20 border-pink-400 text-pink-200'
                              : 'bg-slate-800/80 border-slate-600 text-slate-300 hover:border-slate-400'
                          }`}
                        >
                          {profile.bg_dim >= 0.999 ? 'BG OFF (100%)' : 'Disable BG'}
                        </button>
                        <span className="font-mono text-slate-200">{Math.round(profile.bg_dim * 100)}%</span>
                      </div>
                    </div>
                    <input
                      type="range"
                      min={0}
                      max={1}
                      step={0.02}
                      value={profile.bg_dim}
                      onChange={(e) => updateProfile('bg_dim', Number(e.target.value))}
                      className="w-full accent-pink-500"
                    />
                  </div>
                  <div>
                    <div className="flex justify-between mb-1">
                      <span className="text-slate-300 font-semibold">Lane Opacity</span>
                      <span className="font-mono text-slate-200">{Math.round(profile.lane_opacity * 100)}%</span>
                    </div>
                    <input
                      type="range"
                      min={0}
                      max={1}
                      step={0.02}
                      value={profile.lane_opacity}
                      onChange={(e) => updateProfile('lane_opacity', Number(e.target.value))}
                      className="w-full accent-sky-400"
                    />
                  </div>
                </div>

                <div className="grid grid-cols-3 gap-2.5">
                  <div>
                    <label className="block text-slate-300 font-semibold mb-1">Col Width (0=Skin)</label>
                    <input
                      type="number"
                      min={0}
                      max={200}
                      value={profile.col_width_override}
                      onChange={(e) => updateProfile('col_width_override', Math.max(0, Number(e.target.value) || 0))}
                      className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                    />
                  </div>
                  <div>
                    <label className="block text-slate-300 font-semibold mb-1">Hit Pos (0=Skin)</label>
                    <input
                      type="number"
                      min={0}
                      max={480}
                      value={profile.hit_pos_override}
                      onChange={(e) => updateProfile('hit_pos_override', Math.max(0, Number(e.target.value) || 0))}
                      className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                    />
                  </div>
                  <div>
                    <label className="block text-slate-300 font-semibold mb-1">X Offset (px)</label>
                    <input
                      type="number"
                      min={-1200}
                      max={1200}
                      step={10}
                      value={profile.playfield_x_offset}
                      onChange={(e) => updateProfile('playfield_x_offset', Number(e.target.value) || 0)}
                      className="w-full rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                    />
                  </div>
                </div>

                <label className="flex items-center justify-between rounded-xl bg-[#0e1322] border border-[#293352] p-2.5 cursor-pointer">
                  <div>
                    <div className="font-bold text-white">Upside-Down Scroll (Upscroll)</div>
                    <div className="text-[11px] text-slate-400">Flips receptors to the top of the screen</div>
                  </div>
                  <input
                    type="checkbox"
                    checked={profile.upside_down}
                    onChange={(e) => updateProfile('upside_down', e.target.checked)}
                    className="accent-pink-500 h-4 w-4"
                  />
                </label>

                <label className="flex items-center justify-between rounded-xl bg-[#0e1322] border border-[#293352] p-2.5 cursor-pointer">
                  <div>
                    <div className="font-bold text-white">Hit Lighting</div>
                    <div className="text-[11px] text-slate-400">Render hit flash lighting effect on note hits (off by default)</div>
                  </div>
                  <input
                    type="checkbox"
                    checked={profile.hit_lighting}
                    onChange={(e) => updateProfile('hit_lighting', e.target.checked)}
                    className="accent-sky-400 h-4 w-4"
                  />
                </label>
              </div>
            </div>
          )}

          {/* TAB 4: HUD & INTRO */}
          {activeTab === 'hud' && (
            <div className="rounded-2xl bg-[#151a2b] border border-[#252f4d] p-4 space-y-3.5 text-xs">
              <div className="flex items-center gap-2 font-bold uppercase tracking-wider text-slate-400">
                <Layout className="h-4 w-4 text-sky-400" /> Modular HUD &amp; Animated Intro Card
              </div>

              <div className="rounded-xl bg-[#0e1322] border border-[#293352] p-3 space-y-2">
                <div className="flex justify-between">
                  <span className="font-bold text-white">Intro Card Duration (0.0s = Disabled)</span>
                  <span className="font-mono text-pink-300 font-bold">
                    {profile.intro_duration <= 0 ? 'OFF' : `${profile.intro_duration.toFixed(1)}s`}
                  </span>
                </div>
                <input
                  type="range"
                  min={0}
                  max={10}
                  step={0.5}
                  value={profile.intro_duration}
                  onChange={(e) => updateProfile('intro_duration', Number(e.target.value))}
                  className="w-full accent-pink-500"
                />
                <div className="text-[11px] text-slate-400">
                  Cubic-bezier animated CJK/Unicode beatmap title, artist, mapper, ★ Star Rating &amp; PP card
                </div>
              </div>

              <div className="rounded-xl bg-[#0e1322] border border-[#293352] p-3 space-y-2">
                <div className="flex justify-between items-center gap-2">
                  <span className="font-bold text-white">Dual Ending Screen Preset &amp; Preview</span>
                  <span className="font-mono text-emerald-300 font-bold uppercase">
                    {profile.ending_design === 'n0' || profile.ending_duration <= 0
                      ? 'OFF'
                      : `${profile.ending_design} • ${profile.ending_duration.toFixed(1)}s`}
                  </span>
                </div>
                <EndingDesignPicker
                  value={profile.ending_design}
                  duration={profile.ending_duration}
                  onChangeDesign={(code) => updateProfile('ending_design', code)}
                  onChangeDuration={(dur) => updateProfile('ending_duration', dur)}
                />
              </div>

              <div className="space-y-2">
                {([
                  { key: 'show_score_acc', title: 'Score & Accuracy Counter', desc: 'Top-right score readout and live accuracy %' },
                  { key: 'show_ur_bar', title: 'Hit Error / UR Bar', desc: 'Timing error distribution meter near judgement line' },
                  { key: 'show_judgement_counter', title: 'Live Judgement Counter', desc: 'Right-side MARV / PF / GRT / GD / BAD / MISS tally' },
                  { key: 'show_early_late', title: 'Early / Late Counter', desc: 'Seiki Matsu style Early/Late tally for 100 & 50 hits' },
                  { key: 'lazer_windows', title: 'osu!lazer Hit Windows', desc: 'Use lazer OD-scaled 300g window instead of Classic/stable (16.5ms)' },
                  { key: 'show_key_overlay', title: 'Key Overlay & Live KPS', desc: 'Active key press visualizer and Keys-Per-Second counter' },
                  { key: 'show_hp_bar', title: 'Health (HP) Bar', desc: 'Vertical stage HP drain & recovery indicator' },
                  { key: 'show_pp_counter', title: 'Live In-Game PP & SR', desc: 'Real-time PP & timed Star Rating counter (StreamCompanion style)' },
                  { key: 'show_strain_graph', title: 'Live Strain Difficulty Graph', desc: 'Difficulty spike graph with live replay progress playhead' },
                ] as const).map((item) => (
                  <label
                    key={item.key}
                    className="flex items-center justify-between rounded-xl bg-[#0e1322] border border-[#293352] px-3 py-2.5 cursor-pointer hover:border-sky-400/50 transition"
                  >
                    <div>
                      <div className="font-bold text-white">{item.title}</div>
                      <div className="text-[11px] text-slate-400">{item.desc}</div>
                    </div>
                    <input
                      type="checkbox"
                      checked={profile[item.key]}
                      onChange={(e) => updateProfile(item.key, e.target.checked)}
                      className="accent-sky-400 h-4 w-4"
                    />
                  </label>
                ))}
              </div>
            </div>
          )}

          {/* Primary Action Buttons */}
          <div className="flex gap-2.5">
            <button
              type="button"
              onClick={() => void startRender()}
              disabled={rendering}
              className="flex-1 flex items-center justify-center gap-2 rounded-xl bg-gradient-to-r from-pink-500 to-rose-500 hover:from-pink-400 hover:to-rose-400 disabled:opacity-50 py-3 font-extrabold text-sm text-white shadow-lg shadow-pink-500/20 transition"
            >
              <Play className="h-4 w-4 fill-current" />
              {rendering ? 'Rendering...' : engine === 'both' ? 'Start Benchmark Render' : 'Start Render'}
            </button>
            <button
              type="button"
              onClick={() => void cancelRender()}
              disabled={!rendering}
              className="px-4 rounded-xl bg-red-600/80 hover:bg-red-500 disabled:opacity-35 font-bold text-sm text-white flex items-center gap-1.5 transition"
            >
              <Square className="h-4 w-4 fill-current" /> Cancel
            </button>
          </div>
        </section>

        {/* RIGHT COLUMN: Metadata Card, Live Canvas Preview, Telemetry, Logs & Video */}
        <section className="lg:col-span-7 flex flex-col gap-4">
          {/* Metadata Preview Card */}
          <div className="rounded-2xl bg-gradient-to-br from-[#171e36] to-[#121626] border border-[#2a3659] p-4">
            <div className="flex flex-wrap items-start justify-between gap-3">
              <div className="min-w-0 flex-1">
                <div className="flex flex-wrap items-center gap-2 text-xs text-pink-400 font-bold uppercase tracking-wider mb-1">
                  <span className="inline-flex items-center gap-1.5">
                    <Sparkles className="h-3.5 w-3.5" /> Pre-Render Beatmap &amp; Replay Preview
                  </span>
                  {meta && (meta.has_map || meta.has_replay) && (
                    <span
                      className={`px-2 py-0.5 rounded-md border text-[10px] font-extrabold normal-case tracking-normal ${
                        meta.mode === 1
                          ? 'bg-amber-500/20 border-amber-400/50 text-amber-200'
                          : meta.mode === 2
                            ? 'bg-emerald-500/20 border-emerald-400/50 text-emerald-200'
                            : 'bg-indigo-500/20 border-indigo-400/50 text-indigo-200'
                      }`}
                    >
                      {meta.mode_name ||
                        (meta.mode === 1 ? 'osu!taiko' : meta.mode === 2 ? 'osu!catch' : 'osu!mania')}
                    </span>
                  )}
                </div>
                <h2 className="text-lg font-extrabold text-white truncate">
                  {meta?.title_unicode || 'Select or drop a .osr replay to inspect'}
                </h2>
                <p className="text-xs text-slate-300 mt-0.5 truncate">
                  {meta?.artist_unicode
                    ? `${meta.artist_unicode}  •  [${meta.version}]  •  Mapped by ${meta.creator}`
                    : 'Supports CJK / Unicode titles, automatic MD5 lookup, and osu!api v2 Star Rating & PP'}
                </p>
              </div>
              <div className="flex flex-wrap gap-1.5">
                {meta?.mode === 1 ? (
                  <>
                    <span className="px-2.5 py-1 rounded-lg bg-amber-500/20 border border-amber-400/50 text-amber-200 text-xs font-extrabold">
                      TAIKO LAZER
                    </span>
                    <span className="px-2 py-1 rounded-lg bg-slate-800/80 border border-slate-600/60 text-slate-200 text-xs font-bold">
                      OD {meta.od.toFixed(1)} • HP {meta.hp.toFixed(1)}
                    </span>
                  </>
                ) : meta?.mode === 2 ? (
                  <>
                    <span className="px-2.5 py-1 rounded-lg bg-emerald-500/20 border border-emerald-400/50 text-emerald-200 text-xs font-extrabold">
                      CATCH LAZER
                    </span>
                    <span className="px-2 py-1 rounded-lg bg-slate-800/80 border border-slate-600/60 text-slate-200 text-xs font-bold">
                      OD {meta.od.toFixed(1)} • HP {meta.hp.toFixed(1)}
                    </span>
                  </>
                ) : meta?.key_count ? (
                  <span className="px-2.5 py-1 rounded-lg bg-sky-500/20 border border-sky-400/40 text-sky-200 text-xs font-extrabold">
                    {meta.key_count}K
                  </span>
                ) : null}
                {(meta?.mod_badges || []).map((b) => (
                  <span
                    key={b}
                    className="px-2.5 py-1 rounded-lg bg-pink-500/20 border border-pink-400/40 text-pink-200 text-xs font-extrabold"
                  >
                    {b}
                  </span>
                ))}
              </div>
            </div>

            <div className="grid grid-cols-2 sm:grid-cols-4 gap-2.5 mt-3">
              <div className="rounded-xl bg-[#0d101a]/80 border border-[#232c48] p-2.5">
                <div className="text-[10px] uppercase tracking-wider text-slate-400 font-bold">Star Rating</div>
                <div className="text-base font-extrabold text-amber-300 mt-0.5">
                  {meta?.star_rating ? `★ ${meta.star_rating.toFixed(2)}` : '★ --'}
                </div>
              </div>
              <div className="rounded-xl bg-[#0d101a]/80 border border-[#232c48] p-2.5">
                <div className="text-[10px] uppercase tracking-wider text-slate-400 font-bold">PP Achieved</div>
                <div className="text-base font-extrabold text-pink-400 mt-0.5">
                  {meta?.pp_achieved ? `${meta.pp_achieved.toFixed(1)} pp` : '-- pp'}
                </div>
              </div>
              <div className="rounded-xl bg-[#0d101a]/80 border border-[#232c48] p-2.5">
                <div className="text-[10px] uppercase tracking-wider text-slate-400 font-bold">Accuracy</div>
                <div className="text-base font-extrabold text-sky-300 mt-0.5">
                  {meta?.has_replay ? `${meta.accuracy.toFixed(2)}%` : '--%'}
                </div>
              </div>
              <div className="rounded-xl bg-[#0d101a]/80 border border-[#232c48] p-2.5">
                <div className="text-[10px] uppercase tracking-wider text-slate-400 font-bold">Player / Objects</div>
                <div className="flex items-center gap-1.5 mt-1 min-w-0">
                  {meta?.player_profile?.flag_url ? (
                    <img
                      src={meta.player_profile.flag_url}
                      alt={meta.player_profile.country_code || ''}
                      title={meta.player_profile.country_name || meta.player_profile.country_code}
                      className="h-3.5 w-5 rounded-[2px] object-cover shrink-0 border border-slate-700"
                    />
                  ) : null}
                  <span className="text-xs font-bold text-slate-200 truncate">
                    {meta?.player_name || '--'}
                    {meta?.player_profile?.global_rank ? ` (#${meta.player_profile.global_rank.toLocaleString()})` : ''}
                    {meta?.object_count ? ` • ${meta.object_count}` : ''}
                  </span>
                </div>
              </div>
            </div>
          </div>

          {/* Interactive Playfield Layout Preview Canvas */}
          <PlayfieldPreview
            profile={profile}
            keyCount={previewKeyCount}
            mode={meta?.mode ?? 3}
            onKeyCountChange={(k) => setPreviewKeyCount(k)}
          />

          {/* Progress & Telemetry */}
          <div className="rounded-2xl bg-[#151a2b] border border-[#252f4d] p-4 space-y-3">
            <div className="flex flex-wrap items-center justify-between gap-2">
              <div className="flex items-center gap-2 text-xs font-bold uppercase tracking-wider text-slate-400">
                <Activity className="h-4 w-4 text-pink-400" /> Real-Time Progress &amp; Telemetry
              </div>
              <div className="text-xs font-semibold text-sky-300">{stage}</div>
            </div>

            <div className="w-full h-3 rounded-full bg-[#0d101a] border border-[#242e4d] overflow-hidden">
              <div
                className="h-full bg-gradient-to-r from-sky-400 to-pink-500 transition-all duration-150"
                style={{ width: `${Math.min(100, Math.max(0, progress.percent))}%` }}
              />
            </div>

            <div className="grid grid-cols-2 sm:grid-cols-4 gap-2 text-xs">
              <div className="rounded-lg bg-[#0d101a] border border-[#222b45] p-2">
                <div className="text-slate-400 flex items-center gap-1">
                  <Film className="h-3.5 w-3.5 text-sky-400" /> Frames
                </div>
                <div className="font-mono font-bold text-white mt-0.5">
                  {progress.frame} / {progress.total_frames || '--'}
                </div>
              </div>
              <div className="rounded-lg bg-[#0d101a] border border-[#222b45] p-2">
                <div className="text-slate-400 flex items-center gap-1">
                  <Gauge className="h-3.5 w-3.5 text-pink-400" /> Encoding FPS
                </div>
                <div className="font-mono font-bold text-emerald-300 mt-0.5">
                  {progress.fps > 0 ? `${progress.fps.toFixed(1)} fps` : '--'}
                </div>
              </div>
              <div className="rounded-lg bg-[#0d101a] border border-[#222b45] p-2">
                <div className="text-slate-400 flex items-center gap-1">
                  <Zap className="h-3.5 w-3.5 text-amber-300" /> Elapsed
                </div>
                <div className="font-mono font-bold text-white mt-0.5">{formatSec(progress.elapsed)}</div>
              </div>
              <div className="rounded-lg bg-[#0d101a] border border-[#222b45] p-2">
                <div className="text-slate-400 flex items-center gap-1">
                  <FileAudio className="h-3.5 w-3.5 text-sky-300" /> ETA
                </div>
                <div className="font-mono font-bold text-white mt-0.5">{formatSec(progress.eta)}</div>
              </div>
            </div>

            <div className="rounded-xl bg-[#0d101a] border border-[#222b45] px-3 py-1.5">
              <FpsSparkline points={fpsHistory} />
            </div>

            {/* Benchmark Results Table */}
            {results.length > 0 && (
              <div className="overflow-x-auto rounded-xl border border-[#273357]">
                <table className="w-full text-xs text-left">
                  <thead className="bg-[#1b233b] text-slate-300 uppercase">
                    <tr>
                      <th className="px-3 py-2">Engine</th>
                      <th className="px-3 py-2">Init</th>
                      <th className="px-3 py-2">Render</th>
                      <th className="px-3 py-2">Wall</th>
                      <th className="px-3 py-2">Avg FPS</th>
                      <th className="px-3 py-2">Peak RAM</th>
                    </tr>
                  </thead>
                  <tbody className="divide-y divide-[#222b47] bg-[#0e1220]">
                    {results.map((r) => (
                      <tr key={r.engine}>
                        <td className="px-3 py-2 font-bold text-white">{r.name}</td>
                        <td className="px-3 py-2 font-mono">{r.init_sec.toFixed(2)}s</td>
                        <td className="px-3 py-2 font-mono">{r.render_sec.toFixed(2)}s</td>
                        <td className="px-3 py-2 font-mono text-sky-300">{r.wall_sec.toFixed(2)}s</td>
                        <td className="px-3 py-2 font-mono text-emerald-300">{r.avg_fps.toFixed(1)}</td>
                        <td className="px-3 py-2 font-mono">{r.peak_ram_mb.toFixed(1)} MB</td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            )}
          </div>

          {/* StreamCompanion Live Webserver & Overlay */}
          <div className="rounded-2xl bg-[#151a2b] border border-[#252f4d] p-4 space-y-3 text-xs">
            <div className="flex flex-wrap items-center justify-between gap-2">
              <div className="flex items-center gap-2 font-bold uppercase tracking-wider text-slate-400">
                <Activity className="h-4 w-4 text-sky-400" /> StreamCompanion Live Overlay
                <span
                  className={`px-2 py-0.5 rounded-full text-[10px] font-bold ${
                    scStatus.web_ready
                      ? 'bg-emerald-500/20 text-emerald-300 border border-emerald-500/40'
                      : scStatus.running
                        ? 'bg-amber-500/20 text-amber-300 border border-amber-500/40'
                        : 'bg-slate-700/40 text-slate-400 border border-slate-600/40'
                  }`}
                >
                  {scStatus.web_ready ? 'Online :20727' : scStatus.running ? 'Starting...' : 'Offline'}
                </span>
              </div>

              <div className="flex items-center gap-1.5">
                {scStatus.installed && !scStatus.running && (
                  <button
                    type="button"
                    disabled={scBusy}
                    onClick={() => void launchSc()}
                    className="px-2.5 py-1 rounded-lg bg-sky-500 hover:bg-sky-400 text-slate-950 font-bold disabled:opacity-50"
                  >
                    {scBusy ? 'Starting...' : 'Launch SC'}
                  </button>
                )}
                {scStatus.running && (
                  <button
                    type="button"
                    disabled={scBusy}
                    onClick={() => void stopSc()}
                    className="px-2.5 py-1 rounded-lg bg-red-600/80 hover:bg-red-500 text-white font-bold disabled:opacity-50"
                  >
                    Stop SC
                  </button>
                )}
                <button
                  type="button"
                  onClick={() => void fetchScStatus()}
                  className="px-2 py-1 rounded-lg bg-[#222b47] hover:bg-[#2c385c] text-slate-300"
                  title="Refresh StreamCompanion Status"
                >
                  <RefreshCw className="h-3.5 w-3.5" />
                </button>
              </div>
            </div>

            {scStatus.web_ready && (
              <>
                <div className="grid grid-cols-4 gap-2">
                  <div className="rounded-lg bg-[#0d101a] border border-[#222b45] p-2">
                    <div className="text-[10px] text-slate-400">Live PP</div>
                    <div className="font-mono font-bold text-pink-300">
                      {scTokens.ppIfMapEndsNow !== undefined ? `${Number(scTokens.ppIfMapEndsNow).toFixed(1)} pp` : '--'}
                    </div>
                  </div>
                  <div className="rounded-lg bg-[#0d101a] border border-[#222b45] p-2">
                    <div className="text-[10px] text-slate-400">Live SR</div>
                    <div className="font-mono font-bold text-amber-300">
                      {scTokens.liveStarRating !== undefined ? `★ ${Number(scTokens.liveStarRating).toFixed(2)}` : '--'}
                    </div>
                  </div>
                  <div className="rounded-lg bg-[#0d101a] border border-[#222b45] p-2">
                    <div className="text-[10px] text-slate-400">Unstable Rate</div>
                    <div className="font-mono font-bold text-sky-300">
                      {scTokens.unstableRate !== undefined ? Number(scTokens.unstableRate).toFixed(1) : '--'}
                    </div>
                  </div>
                  <div className="rounded-lg bg-[#0d101a] border border-[#222b45] p-2">
                    <div className="text-[10px] text-slate-400">Acc / Combo</div>
                    <div className="font-mono font-bold text-emerald-300">
                      {scTokens.acc !== undefined ? `${Number(scTokens.acc).toFixed(2)}%` : '--'}
                    </div>
                  </div>
                </div>

                <div className="flex flex-wrap items-center gap-2">
                  <select
                    value={scOverlay}
                    onChange={(e) => setScOverlay(e.target.value)}
                    className="flex-1 rounded-lg bg-[#0d101a] border border-[#293352] px-2.5 py-1.5"
                  >
                    {scStatus.overlays.map((ov) => (
                      <option key={ov} value={ov}>
                        Overlay: {ov}
                      </option>
                    ))}
                  </select>
                  <button
                    type="button"
                    onClick={() => setScShowFrame((v) => !v)}
                    className="px-3 py-1.5 rounded-lg bg-[#222b47] hover:bg-[#2c385c] text-sky-300 font-semibold"
                  >
                    {scShowFrame ? 'Hide Preview' : 'Preview Overlay'}
                  </button>
                  <a
                    href={`${scStatus.http_url}/overlays/${encodeURIComponent(scOverlay)}/`}
                    target="_blank"
                    rel="noreferrer"
                    className="px-3 py-1.5 rounded-lg bg-[#222b47] hover:bg-[#2c385c] text-slate-200 font-semibold"
                  >
                    Open Tab
                  </a>
                </div>

                {scShowFrame && (
                  <iframe
                    title="StreamCompanion Overlay"
                    src={`${scStatus.http_url}/overlays/${encodeURIComponent(scOverlay)}/`}
                    className="w-full h-48 rounded-xl border border-[#252f4d] bg-[#070910]"
                  />
                )}
              </>
            )}
          </div>

          {/* Video Preview Player (shown when ready) */}
          {videoReady && videoSrc && (
            <div className="rounded-2xl bg-[#151a2b] border border-[#252f4d] p-4 space-y-2.5">
              <div className="flex items-center justify-between">
                <div className="text-xs font-bold uppercase tracking-wider text-emerald-300">
                  Rendered Video Preview
                </div>
                {results.length > 1 && (
                  <div className="flex gap-1.5 text-xs">
                    <button
                      type="button"
                      onClick={() => setVideoVariant('go')}
                      className={`px-2.5 py-1 rounded-lg font-bold ${
                        videoVariant === 'go' ? 'bg-pink-500 text-white' : 'bg-[#0d101a] text-slate-300'
                      }`}
                    >
                      Go Output
                    </button>
                    <button
                      type="button"
                      onClick={() => setVideoVariant('py')}
                      className={`px-2.5 py-1 rounded-lg font-bold ${
                        videoVariant === 'py' ? 'bg-sky-500 text-white' : 'bg-[#0d101a] text-slate-300'
                      }`}
                    >
                      Python Output
                    </button>
                    {results.some((r) => r.engine === 'mercuryc') && (
                      <button
                        type="button"
                        onClick={() => setVideoVariant('mercuryc')}
                        className={`px-2.5 py-1 rounded-lg font-bold ${
                          videoVariant === 'mercuryc' ? 'bg-emerald-500 text-slate-950' : 'bg-[#0d101a] text-slate-300'
                        }`}
                      >
                        MercuryC Output
                      </button>
                    )}
                  </div>
                )}
              </div>
              <video
                key={videoSrc}
                src={videoSrc}
                controls
                className="w-full rounded-xl border border-[#252f4d] bg-black max-h-[360px]"
              />
            </div>
          )}

          {/* Live Console Logs */}
          <div className="rounded-2xl bg-[#151a2b] border border-[#252f4d] p-4 flex flex-col gap-2">
            <div className="flex items-center justify-between">
              <div className="flex items-center gap-2 text-xs font-bold uppercase tracking-wider text-slate-400">
                <Terminal className="h-4 w-4 text-sky-400" /> Live Console Logs
              </div>
              <button
                type="button"
                onClick={() => setLogs([])}
                className="text-xs text-slate-400 hover:text-white flex items-center gap-1"
              >
                <Trash2 className="h-3.5 w-3.5" /> Clear
              </button>
            </div>
            <div className="h-44 overflow-y-auto rounded-xl bg-[#090c14] border border-[#202944] p-3 font-mono text-[11px] leading-relaxed text-slate-300">
              {logs.length === 0 ? (
                <div className="text-slate-500">Waiting for render process output...</div>
              ) : (
                logs.map((line, i) => (
                  <div key={i} className="whitespace-pre-wrap break-all">
                    {line}
                  </div>
                ))
              )}
              <div ref={logEndRef} />
            </div>
          </div>
        </section>
      </main>
    </div>
  );
}
