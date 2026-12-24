export type EngineMode = 'go' | 'py' | 'mercuryc' | 'both';
export type VideoCodec = 'h264_nvenc' | 'hevc_nvenc' | 'av1_nvenc';
export type RateControl = 'cqp' | 'vbr';

export interface RenderProfile {
  width: number;
  height: number;
  fps: number;
  codec: VideoCodec;
  rc: RateControl;
  bitrate: string;
  maxrate: string;
  cq: number;
  audio_bitrate: string;
  mb_enabled: boolean;
  mb_samples: number;
  mb_intensity: number;
  scroll_speed: number;
  bg_dim: number;
  lane_opacity: number;
  col_width_override: number;
  hit_pos_override: number;
  playfield_x_offset: number;
  upside_down: boolean;
  hit_lighting: boolean;
  lazer_windows: boolean;
  intro_duration: number;
  ending_duration: number;
  ending_design: string;
  show_ur_bar: boolean;
  show_judgement_counter: boolean;
  show_early_late: boolean;
  show_key_overlay: boolean;
  show_hp_bar: boolean;
  show_score_acc: boolean;
  show_pp_counter: boolean;
  show_strain_graph: boolean;
}

export const DEFAULT_PROFILE: RenderProfile = {
  width: 1920,
  height: 1080,
  fps: 60,
  codec: 'h264_nvenc',
  rc: 'cqp',
  bitrate: '16M',
  maxrate: '24M',
  cq: 18,
  audio_bitrate: '192k',
  mb_enabled: false,
  mb_samples: 8,
  mb_intensity: 0.35,
  scroll_speed: 24.0,
  bg_dim: 0.72,
  lane_opacity: 0.88,
  col_width_override: 0,
  hit_pos_override: 0,
  playfield_x_offset: 0,
  upside_down: false,
  hit_lighting: false,
  lazer_windows: false,
  intro_duration: 4.0,
  ending_duration: 4.5,
  ending_design: 'n11',
  show_ur_bar: true,
  show_judgement_counter: true,
  show_early_late: true,
  show_key_overlay: true,
  show_hp_bar: true,
  show_score_acc: true,
  show_pp_counter: true,
  show_strain_graph: true,
};

export interface PresetItem {
  name: string;
  path: string;
  config: Partial<RenderProfile>;
}

export interface InspectResponse {
  ok: boolean;
  error: string;
  auto_matched_map: string;
  map_path: string;
  replay_path: string;
  has_map: boolean;
  has_replay: boolean;
  mode?: number;
  mode_name?: string;
  md5_match: boolean | null;
  title_unicode: string;
  artist_unicode: string;
  creator: string;
  version: string;
  key_count: number;
  od: number;
  hp: number;
  object_count: number;
  duration_sec: number;
  md5_map: string;
  md5_replay: string;
  player_name: string;
  mod_badges: string[];
  rate_multiplier: number;
  accuracy: number;
  total_score: number;
  max_combo: number;
  counts: {
    '300g': number;
    '300': number;
    '200': number;
    '100': number;
    '50': number;
    miss: number;
  };
  star_rating: number;
  pp_achieved: number;
  from_api: boolean;
  player_profile?: {
    user_id: number;
    username: string;
    avatar_url: string;
    country_code: string;
    country_name: string;
    flag_url: string;
    global_rank: number;
    country_rank: number;
    profile_pp: number;
    from_api: boolean;
  };
}

export interface EngineResult {
  engine: string;
  name: string;
  init_sec: number;
  render_sec: number;
  wall_sec: number;
  avg_fps: number;
  peak_ram_mb: number;
  frames: number;
  out_path: string;
}

export interface SkinItem {
  name: string;
  path: string;
  kind: 'dir' | 'osk';
}

export interface ProgressState {
  frame: number;
  total_frames: number;
  percent: number;
  fps: number;
  elapsed: number;
  eta: number;
  engineName: string;
}
