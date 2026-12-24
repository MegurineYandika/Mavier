package config

import (
	"bytes"
	"encoding/json"
	"os"
	"strconv"
	"strings"
)

type RenderConfig struct {
	// Video & Encoding
	Width        int    `json:"width"`
	Height       int    `json:"height"`
	FPS          int    `json:"fps"`
	Codec        string `json:"codec"`
	RC           string `json:"rc"`
	Bitrate      string `json:"bitrate"`
	Maxrate      string `json:"maxrate"`
	CQ           int    `json:"cq"`
	AudioBitrate string `json:"audio_bitrate"`

	// GPU Sub-Frame Motion Blur
	MBEnabled   bool    `json:"mb_enabled"`
	MBSamples   int     `json:"mb_samples"`
	MBIntensity float64 `json:"mb_intensity"`

	// Playfield & Skin Overrides
	ScrollSpeed      float64 `json:"scroll_speed"`
	BGDim            float64 `json:"bg_dim"`
	LaneOpacity      float64 `json:"lane_opacity"`
	ColWidthOverride int     `json:"col_width_override"`
	HitPosOverride   int     `json:"hit_pos_override"`
	PlayfieldXOffset int     `json:"playfield_x_offset"`
	UpsideDown       bool    `json:"upside_down"`
	HitLighting      bool    `json:"hit_lighting"`
	LazerWindows     bool    `json:"lazer_windows"`

	// Execution / Section Renders
	StartSeconds float64 `json:"start_seconds"`
	EndSeconds   float64 `json:"end_seconds"`
	ScoreMode    string  `json:"score_mode"`

	// Modular HUD & Intro
	IntroDuration        float64 `json:"intro_duration"`
	EndingDuration       float64 `json:"ending_duration"`
	EndingDesign         string  `json:"ending_design"`
	ShowURBar            bool    `json:"show_ur_bar"`
	ShowJudgementCounter bool    `json:"show_judgement_counter"`
	ShowEarlyLate        bool    `json:"show_early_late"`
	ShowKeyOverlay       bool    `json:"show_key_overlay"`
	ShowHPBar            bool    `json:"show_hp_bar"`
	ShowScoreAcc         bool    `json:"show_score_acc"`
	ShowPPCounter        bool    `json:"show_pp_counter"`
	ShowStrainGraph      bool    `json:"show_strain_graph"`
}

func Default() RenderConfig {
	return RenderConfig{
		Width:                1920,
		Height:               1080,
		FPS:                  60,
		Codec:                "h264_nvenc",
		RC:                   "vbr",
		Bitrate:              "16M",
		Maxrate:              "24M",
		CQ:                   18,
		AudioBitrate:         "192k",
		MBEnabled:            false,
		MBSamples:            8,
		MBIntensity:          0.35,
		ScrollSpeed:          24.0,
		BGDim:                0.68,
		LaneOpacity:          0.88,
		ColWidthOverride:     0,
		HitPosOverride:       0,
		PlayfieldXOffset:     0,
		UpsideDown:           false,
		HitLighting:          false,
		LazerWindows:         false,
		StartSeconds:         0.0,
		EndSeconds:           0.0,
		ScoreMode:            "auto",
		IntroDuration:        4.0,
		EndingDuration:       4.5,
		EndingDesign:         "n11",
		ShowURBar:            true,
		ShowJudgementCounter: true,
		ShowEarlyLate:        true,
		ShowKeyOverlay:       true,
		ShowHPBar:            true,
		ShowScoreAcc:         true,
		ShowPPCounter:        true,
		ShowStrainGraph:      true,
	}
}

func LoadFromFile(path string) (RenderConfig, error) {
	cfg := Default()
	if path == "" {
		cfg.Clamp()
		return cfg, nil
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		return cfg, err
	}
	raw = bytes.TrimPrefix(raw, []byte{0xEF, 0xBB, 0xBF})
	if err := json.Unmarshal(raw, &cfg); err != nil {
		return cfg, err
	}
	cfg.Clamp()
	return cfg, nil
}

func (c *RenderConfig) Clamp() {
	if c.Width < 16 {
		c.Width = 16
	}
	c.Width -= c.Width % 2
	if c.Height < 16 {
		c.Height = 16
	}
	c.Height -= c.Height % 2
	if c.FPS < 1 {
		c.FPS = 1
	} else if c.FPS > 10727 {
		c.FPS = 10727
	}
	switch c.Codec {
	case "h264_nvenc", "hevc_nvenc", "av1_nvenc":
	default:
		c.Codec = "h264_nvenc"
	}
	switch c.RC {
	case "vbr", "cqp":
	default:
		c.RC = "vbr"
	}
	if c.CQ < 1 {
		c.CQ = 1
	} else if c.CQ > 51 {
		c.CQ = 51
	}
	if c.Bitrate == "" {
		c.Bitrate = "16M"
	}
	if c.Maxrate == "" {
		c.Maxrate = "24M"
	}
	if c.AudioBitrate == "" {
		c.AudioBitrate = "192k"
	}
	if c.MBSamples < 2 {
		c.MBSamples = 2
	} else if c.MBSamples > 32 {
		c.MBSamples = 32
	}
	if c.MBIntensity < 0.05 {
		c.MBIntensity = 0.05
	} else if c.MBIntensity > 1.0 {
		c.MBIntensity = 1.0
	}
	if c.ScrollSpeed < 1.0 {
		c.ScrollSpeed = 1.0
	} else if c.ScrollSpeed > 40.0 {
		c.ScrollSpeed = 40.0
	}
	if c.BGDim < 0.0 {
		c.BGDim = 0.0
	} else if c.BGDim > 1.0 {
		c.BGDim = 1.0
	}
	if c.LaneOpacity < 0.0 {
		c.LaneOpacity = 0.0
	} else if c.LaneOpacity > 1.0 {
		c.LaneOpacity = 1.0
	}
	if c.ColWidthOverride < 0 {
		c.ColWidthOverride = 0
	} else if c.ColWidthOverride > 120 {
		c.ColWidthOverride = 120
	}
	if c.HitPosOverride < 0 {
		c.HitPosOverride = 0
	} else if c.HitPosOverride > 480 {
		c.HitPosOverride = 480
	}
	if c.IntroDuration < 0.0 {
		c.IntroDuration = 0.0
	} else if c.IntroDuration > 15.0 {
		c.IntroDuration = 15.0
	}
	if c.StartSeconds < 0.0 {
		c.StartSeconds = 0.0
	}
	if c.EndSeconds < 0.0 {
		c.EndSeconds = 0.0
	}
	switch c.ScoreMode {
	case "auto", "v1", "v2", "lazer":
	default:
		c.ScoreMode = "auto"
	}
	c.EndingDesign = NormalizeEndingDesign(c.EndingDesign)
}

// NormalizeEndingDesign maps n0..n12 / 0..12 / design_1..design_12 into canonical "n0".."n12".
func NormalizeEndingDesign(raw string) string {
	s := strings.ToLower(strings.TrimSpace(raw))
	if s == "" {
		return "n11"
	}
	if s == "off" || s == "none" || s == "0" || s == "n0" || s == "design_0" {
		return "n0"
	}
	s = strings.TrimPrefix(s, "design_")
	s = strings.TrimPrefix(s, "n")
	if v, err := strconv.Atoi(s); err == nil {
		if v == 0 {
			return "n0"
		}
		if v >= 1 && v <= 12 {
			return "n" + strconv.Itoa(v)
		}
	}
	return "n11"
}

// ParseTimeSpec parses "MM:SS", "HH:MM:SS", or decimal seconds (e.g. "42.5").
func ParseTimeSpec(s string) (float64, error) {
	s = strings.TrimSpace(s)
	if s == "" {
		return 0.0, nil
	}
	if !strings.Contains(s, ":") {
		v, err := strconv.ParseFloat(s, 64)
		if err != nil {
			return 0.0, err
		}
		if v < 0 {
			return 0.0, nil
		}
		return v, nil
	}
	parts := strings.Split(s, ":")
	total := 0.0
	for _, p := range parts {
		v, err := strconv.ParseFloat(strings.TrimSpace(p), 64)
		if err != nil {
			return 0.0, err
		}
		total = total*60.0 + v
	}
	if total < 0 {
		total = 0
	}
	return total, nil
}
