package main

import (
	"flag"
	"fmt"
	"math"
	"os"
	"path/filepath"
	"strings"
	"time"

	"mavier/go-engine/internal/audio"
	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/catch"
	"mavier/go-engine/internal/config"
	"mavier/go-engine/internal/osuapi"
	"mavier/go-engine/internal/render"
	"mavier/go-engine/internal/replay"
	"mavier/go-engine/internal/simulation"
	"mavier/go-engine/internal/skin"
	"mavier/go-engine/internal/taiko"
)

func main() {
	tTotalStart := time.Now()
	def := config.Default()

	configPath := flag.String("config", "", "Path to JSON render profile config")
	mapPath := flag.String("map", "", "Path to .osu beatmap file")
	replayPath := flag.String("replay", "", "Path to .osr replay file")
	skinPath := flag.String("skin", "", "Path to skin directory or .osk archive (optional)")
	outPath := flag.String("out", "", "Output .mp4 video path")

	// Video & Encoding
	width := flag.Int("width", def.Width, "Output video width")
	height := flag.Int("height", def.Height, "Output video height")
	fps := flag.Int("fps", def.FPS, "Output video FPS")
	codec := flag.String("codec", def.Codec, "NVENC video codec (h264_nvenc, hevc_nvenc, av1_nvenc)")
	rc := flag.String("rc", def.RC, "Rate control (vbr, cqp)")
	bitrate := flag.String("bitrate", def.Bitrate, "Target video bitrate (e.g. 16M)")
	maxrate := flag.String("maxrate", def.Maxrate, "Max video bitrate (e.g. 24M)")
	cq := flag.Int("cq", def.CQ, "Constant quality / QP (12-35)")
	audioBitrate := flag.String("audio-bitrate", def.AudioBitrate, "Audio bitrate (e.g. 192k, 320k)")

	// GPU Motion Blur
	mbEnabled := flag.Bool("mb-enabled", def.MBEnabled, "Enable GPU GL_RGBA16F sub-frame motion blur")
	mbSamples := flag.Int("mb-samples", def.MBSamples, "Motion blur sub-frame samples (2-32)")
	mbIntensity := flag.Float64("mb-intensity", def.MBIntensity, "Motion blur intensity (0.05-1.0)")

	// Playfield & Skin Overrides
	scrollSpeed := flag.Float64("scroll-speed", def.ScrollSpeed, "osu!mania scroll speed (1-40)")
	bgDim := flag.Float64("bg-dim", def.BGDim, "Background dim (0.0-1.0)")
	laneOpacity := flag.Float64("lane-opacity", def.LaneOpacity, "Lane background opacity (0.0-1.0)")
	colWidthOverride := flag.Int("col-width-override", def.ColWidthOverride, "Override column width (0 = skin.ini)")
	hitPosOverride := flag.Int("hit-pos-override", def.HitPosOverride, "Override hit position (0 = skin.ini)")
	playfieldXOffset := flag.Int("playfield-x-offset", def.PlayfieldXOffset, "Horizontal playfield offset in px")
	upsideDown := flag.Bool("upside-down", def.UpsideDown, "Enable upside-down (upscroll) mode")
	hitLighting := flag.Bool("hit-lighting", def.HitLighting, "Enable hit lighting effect on note hits")
	lazerWindows := flag.Bool("lazer-windows", def.LazerWindows, "Use osu!lazer hit windows instead of Classic/osu!stable")

	// Modular HUD & Intro
	introDuration := flag.Float64("intro-duration", def.IntroDuration, "Intro card duration in seconds (0 = off)")
	endingDuration := flag.Float64("ending-duration", def.EndingDuration, "Ending results screen duration in seconds (0 = off)")
	endingDesign := flag.String("ending-design", def.EndingDesign, "Dual ending screen preset (n0=off, n1..n12)")
	showURBar := flag.Bool("show-ur-bar", def.ShowURBar, "Show hit-error UR bar")
	showJudgementCounter := flag.Bool("show-judgement-counter", def.ShowJudgementCounter, "Show judgement counter panel")
	showEarlyLate := flag.Bool("show-early-late", def.ShowEarlyLate, "Show Early/Late counter (100/50 hits)")
	showKeyOverlay := flag.Bool("show-key-overlay", def.ShowKeyOverlay, "Show key overlay & KPS")
	showHPBar := flag.Bool("show-hp-bar", def.ShowHPBar, "Show HP bar")
	showScoreAcc := flag.Bool("show-score-acc", def.ShowScoreAcc, "Show score & accuracy HUD")
	showPPCounter := flag.Bool("show-pp-counter", def.ShowPPCounter, "Show live in-game PP & Star Rating counter")
	showStrainGraph := flag.Bool("show-strain-graph", def.ShowStrainGraph, "Show live strain difficulty graph")

	// Execution options
	replay2Path := flag.String("replay2", "", "Path to Player 2 .osr replay file (enables Head-to-Head Comparison mode)")
	skin2Path := flag.String("skin2", "", "Optional skin directory/.osk for Player 2 (defaults to --skin)")
	startSecondsStr := flag.String("start-seconds", "", "Section start time (seconds or MM:SS)")
	endSecondsStr := flag.String("end-seconds", "", "Section end time (seconds or MM:SS)")
	scoreMode := flag.String("score-mode", def.ScoreMode, "Scoring mode override (auto, v1, v2, lazer)")
	maxSeconds := flag.Float64("max-seconds", 0.0, "Optional cap on rendered video duration (0 = full map)")
	offline := flag.Bool("offline", false, "Skip osu!api v2 network lookup")
	noAudio := flag.Bool("no-audio", false, "Disable audio mixing/encoding")
	flag.Parse()

	if *mapPath == "" || *replayPath == "" || *outPath == "" {
		fmt.Fprintln(os.Stderr, "Usage: go-engine --map <file.osu> --replay <file.osr> --out <out.mp4> [--config <profile.json>] [--skin <dir_or_osk>]")
		os.Exit(2)
	}

	// Precedence: CLI flags > JSON config > Defaults
	cfg, err := config.LoadFromFile(*configPath)
	if err != nil {
		fmt.Fprintf(os.Stderr, "Error loading config %q: %v\n", *configPath, err)
		os.Exit(1)
	}
	setFlags := make(map[string]bool)
	flag.Visit(func(f *flag.Flag) {
		setFlags[f.Name] = true
	})
	if setFlags["width"] {
		cfg.Width = *width
	}
	if setFlags["height"] {
		cfg.Height = *height
	}
	if setFlags["fps"] {
		cfg.FPS = *fps
	}
	if setFlags["codec"] {
		cfg.Codec = *codec
	}
	if setFlags["rc"] {
		cfg.RC = *rc
	}
	if setFlags["bitrate"] {
		cfg.Bitrate = *bitrate
	}
	if setFlags["maxrate"] {
		cfg.Maxrate = *maxrate
	}
	if setFlags["cq"] {
		cfg.CQ = *cq
	}
	if setFlags["audio-bitrate"] {
		cfg.AudioBitrate = *audioBitrate
	}
	if setFlags["mb-enabled"] {
		cfg.MBEnabled = *mbEnabled
	}
	if setFlags["mb-samples"] {
		cfg.MBSamples = *mbSamples
	}
	if setFlags["mb-intensity"] {
		cfg.MBIntensity = *mbIntensity
	}
	if setFlags["scroll-speed"] {
		cfg.ScrollSpeed = *scrollSpeed
	}
	if setFlags["bg-dim"] {
		cfg.BGDim = *bgDim
	}
	if setFlags["lane-opacity"] {
		cfg.LaneOpacity = *laneOpacity
	}
	if setFlags["col-width-override"] {
		cfg.ColWidthOverride = *colWidthOverride
	}
	if setFlags["hit-pos-override"] {
		cfg.HitPosOverride = *hitPosOverride
	}
	if setFlags["playfield-x-offset"] {
		cfg.PlayfieldXOffset = *playfieldXOffset
	}
	if setFlags["upside-down"] {
		cfg.UpsideDown = *upsideDown
	}
	if setFlags["hit-lighting"] {
		cfg.HitLighting = *hitLighting
	}
	if setFlags["lazer-windows"] {
		cfg.LazerWindows = *lazerWindows
	}
	if setFlags["intro-duration"] {
		cfg.IntroDuration = *introDuration
	}
	if setFlags["ending-duration"] {
		cfg.EndingDuration = *endingDuration
	}
	if setFlags["ending-design"] {
		cfg.EndingDesign = *endingDesign
	}
	if setFlags["show-ur-bar"] {
		cfg.ShowURBar = *showURBar
	}
	if setFlags["show-judgement-counter"] {
		cfg.ShowJudgementCounter = *showJudgementCounter
	}
	if setFlags["show-early-late"] {
		cfg.ShowEarlyLate = *showEarlyLate
	}
	if setFlags["show-key-overlay"] {
		cfg.ShowKeyOverlay = *showKeyOverlay
	}
	if setFlags["show-hp-bar"] {
		cfg.ShowHPBar = *showHPBar
	}
	if setFlags["show-score-acc"] {
		cfg.ShowScoreAcc = *showScoreAcc
	}
	if setFlags["show-pp-counter"] {
		cfg.ShowPPCounter = *showPPCounter
	}
	if setFlags["show-strain-graph"] {
		cfg.ShowStrainGraph = *showStrainGraph
	}
	if setFlags["start-seconds"] {
		v, err := config.ParseTimeSpec(*startSecondsStr)
		if err != nil {
			fmt.Fprintf(os.Stderr, "Invalid --start-seconds %q: %v\n", *startSecondsStr, err)
			os.Exit(2)
		}
		cfg.StartSeconds = v
	}
	if setFlags["end-seconds"] {
		v, err := config.ParseTimeSpec(*endSecondsStr)
		if err != nil {
			fmt.Fprintf(os.Stderr, "Invalid --end-seconds %q: %v\n", *endSecondsStr, err)
			os.Exit(2)
		}
		cfg.EndSeconds = v
	}
	if setFlags["score-mode"] {
		cfg.ScoreMode = *scoreMode
	}
	cfg.Clamp()

	tInitStart := time.Now()

	bm, err := beatmap.ParseOsu(*mapPath, cfg.ScrollSpeed)
	if err != nil {
		fmt.Fprintf(os.Stderr, "Error parsing beatmap: %v\n", err)
		os.Exit(1)
	}

	rep, err := replay.ParseOsr(*replayPath, bm.KeyCount)
	if err != nil {
		fmt.Fprintf(os.Stderr, "Error parsing replay: %v\n", err)
		os.Exit(1)
	}

	exePath, _ := os.Executable()
	repoRoot := findRepoRoot(filepath.Dir(exePath))
	assetsDir := filepath.Join(repoRoot, "assets")

	effectiveMode := int(rep.Mode)
	if effectiveMode < 0 || effectiveMode > 3 {
		effectiveMode = bm.Mode
	}

	meta := osuapi.ResolveMetadataAndPP(bm, rep, *offline, repoRoot)
	prof1 := osuapi.FetchPlayerProfileForMode(rep.PlayerName, effectiveMode, *offline, repoRoot)
	if prof1.FromAPI {
		fmt.Printf("[osuapi] P1=%s (%s) global_rank=#%d country=%s(#%d) profile_pp=%.0f\n",
			prof1.Username, replay.RulesetSlug(effectiveMode), prof1.GlobalRank, prof1.CountryCode, prof1.CountryRank, prof1.ProfilePP)
	}

	rate := rep.Mods.RateMultiplier()
	preservePitch := (rep.Mods & (replay.ModNightcore | replay.ModDaycore)) == 0
	regFont, boldFont := render.LoadCJKFonts(assetsDir)

	// --- Dispatch osu!taiko (Mode=1, Lazer Behavior) ---
	if effectiveMode == 1 {
		tb := taiko.Convert(bm, rep.Mods)
		tsim := taiko.Simulate(tb, rep)
		fmt.Printf("[taiko-lazer] P1=%s sim_score=%d sim_acc=%.2f%% max_combo=%d (G:%d OK:%d M:%d) | osr_ref=(300:%d 100:%d M:%d)\n",
			rep.PlayerName, tsim.FinalScore, tsim.FinalAcc, tsim.MaxCombo,
			tsim.Great, tsim.Ok, tsim.Miss, rep.Count300, rep.Count100, rep.CountMiss)

		fullStartMapMs := math.Min(-1500.0, tb.FirstObjectTime-2000.0)
		fullEndMapMs := tb.LastObjectTime + 2200.0
		videoStartMapMs := fullStartMapMs + cfg.StartSeconds*1000.0*rate
		videoEndMapMs := fullEndMapMs
		if cfg.EndSeconds > cfg.StartSeconds {
			videoEndMapMs = math.Min(fullEndMapMs, fullStartMapMs+cfg.EndSeconds*1000.0*rate)
		}
		totalVideoSec := math.Max(1.0, ((videoEndMapMs-videoStartMapMs)/rate)/1000.0)
		if *maxSeconds > 0 && *maxSeconds < totalVideoSec {
			totalVideoSec = *maxSeconds
		}

		var mixedBytes []byte
		if !*noAudio {
			pcm := audio.BuildMixedPCM(bm, tsim.AudioEvents, videoStartMapMs, totalVideoSec, rate, preservePitch, *skinPath)
			mixedBytes = audio.PCMToBytes(pcm)
		}
		initSec := time.Since(tInitStart).Seconds()
		stats, err := render.RenderTaikoVideo(
			tb, rep, meta, prof1, tsim, mixedBytes,
			regFont, boldFont, *skinPath, *outPath, cfg,
			videoStartMapMs, totalVideoSec, *noAudio,
		)
		if err != nil {
			fmt.Fprintf(os.Stderr, "Taiko render failed: %v\n", err)
			os.Exit(1)
		}
		totalSec := time.Since(tTotalStart).Seconds()
		fmt.Printf("[go-engine] TAIKO %s - %s [%s] | SR=%.2f | %dx%d@%d %s\n",
			meta.ArtistUnicode, meta.TitleUnicode, meta.Version, meta.StarRating, cfg.Width, cfg.Height, cfg.FPS, cfg.Codec)
		fmt.Printf("METRIC init_sec=%.4f\n", initSec)
		fmt.Printf("METRIC render_sec=%.4f\n", stats.RenderTimeSec)
		fmt.Printf("METRIC total_sec=%.4f\n", totalSec)
		fmt.Printf("METRIC frames=%d\n", stats.TotalFrames)
		fmt.Printf("METRIC avg_fps=%.2f\n", stats.AvgFPS)
		return
	}

	// --- Dispatch osu!catch (Mode=2, Lazer Behavior) ---
	if effectiveMode == 2 {
		cb := catch.Convert(bm, rep.Mods)
		csim := catch.Simulate(cb, rep)
		fmt.Printf("[catch-lazer] P1=%s sim_score=%d sim_acc=%.2f%% max_combo=%d (F:%d D:%d T:%d K:%d M:%d B:%d) | osr_ref=(300:%d 100:%d 50:%d K:%d M:%d)\n",
			rep.PlayerName, csim.FinalScore, csim.FinalAcc, csim.MaxCombo,
			csim.Fruits, csim.Droplets, csim.TinyDrops, csim.TinyMiss, csim.Miss, csim.Bananas,
			rep.Count300, rep.Count100, rep.Count50, rep.CountKatu, rep.CountMiss)

		fullStartMapMs := math.Min(-1500.0, cb.FirstObjectTime-2000.0)
		fullEndMapMs := cb.LastObjectTime + 2200.0
		videoStartMapMs := fullStartMapMs + cfg.StartSeconds*1000.0*rate
		videoEndMapMs := fullEndMapMs
		if cfg.EndSeconds > cfg.StartSeconds {
			videoEndMapMs = math.Min(fullEndMapMs, fullStartMapMs+cfg.EndSeconds*1000.0*rate)
		}
		totalVideoSec := math.Max(1.0, ((videoEndMapMs-videoStartMapMs)/rate)/1000.0)
		if *maxSeconds > 0 && *maxSeconds < totalVideoSec {
			totalVideoSec = *maxSeconds
		}

		var mixedBytes []byte
		if !*noAudio {
			pcm := audio.BuildMixedPCM(bm, csim.AudioEvents, videoStartMapMs, totalVideoSec, rate, preservePitch, *skinPath)
			mixedBytes = audio.PCMToBytes(pcm)
		}
		initSec := time.Since(tInitStart).Seconds()
		stats, err := render.RenderCatchVideo(
			cb, rep, meta, prof1, csim, mixedBytes,
			regFont, boldFont, *skinPath, *outPath, cfg,
			videoStartMapMs, totalVideoSec, *noAudio,
		)
		if err != nil {
			fmt.Fprintf(os.Stderr, "Catch render failed: %v\n", err)
			os.Exit(1)
		}
		totalSec := time.Since(tTotalStart).Seconds()
		fmt.Printf("[go-engine] CATCH %s - %s [%s] | SR=%.2f | %dx%d@%d %s\n",
			meta.ArtistUnicode, meta.TitleUnicode, meta.Version, meta.StarRating, cfg.Width, cfg.Height, cfg.FPS, cfg.Codec)
		fmt.Printf("METRIC init_sec=%.4f\n", initSec)
		fmt.Printf("METRIC render_sec=%.4f\n", stats.RenderTimeSec)
		fmt.Printf("METRIC total_sec=%.4f\n", totalSec)
		fmt.Printf("METRIC frames=%d\n", stats.TotalFrames)
		fmt.Printf("METRIC avg_fps=%.2f\n", stats.AvgFPS)
		return
	}

	sim := simulation.SimulateReplayWithMode(bm, rep, cfg.LazerWindows, cfg.ScoreMode)
	fmt.Printf("[score-check] P1 mode=%s sim_score=%d osr_score=%d diff=%+d sim_acc=%.2f%%\n",
		sim.ScoreMode, sim.FinalScore, rep.TotalScore, sim.FinalScore-int(rep.TotalScore), sim.FinalAcc)

	fullStartMapMs := math.Min(-1500.0, bm.FirstObjectTime-2000.0)
	fullEndMapMs := bm.LastObjectTime + 2200.0
	videoStartMapMs := fullStartMapMs + cfg.StartSeconds*1000.0*rate
	videoEndMapMs := fullEndMapMs
	if cfg.EndSeconds > cfg.StartSeconds {
		videoEndMapMs = math.Min(fullEndMapMs, fullStartMapMs+cfg.EndSeconds*1000.0*rate)
	}
	totalVideoSec := math.Max(1.0, ((videoEndMapMs-videoStartMapMs)/rate)/1000.0)
	if cfg.EndingDuration > 0 && videoEndMapMs >= bm.LastObjectTime+1000.0 && (*replay2Path == "" || cfg.EndingDesign != "n0") {
		totalVideoSec += cfg.EndingDuration
	}
	if *maxSeconds > 0 && *maxSeconds < totalVideoSec {
		totalVideoSec = *maxSeconds
	}

	sk := skin.LoadSkin(*skinPath, bm.KeyCount, boldFont)

	if *replay2Path != "" {
		rep2, err := replay.ParseOsr(*replay2Path, bm.KeyCount)
		if err != nil {
			fmt.Fprintf(os.Stderr, "Error parsing replay2: %v\n", err)
			os.Exit(1)
		}
		meta2 := osuapi.ResolveMetadataAndPP(bm, rep2, *offline, repoRoot)
		prof2 := osuapi.FetchPlayerProfile(rep2.PlayerName, *offline, repoRoot)
		if prof2.FromAPI {
			fmt.Printf("[osuapi] P2=%s global_rank=#%d country=%s(#%d) profile_pp=%.0f\n",
				prof2.Username, prof2.GlobalRank, prof2.CountryCode, prof2.CountryRank, prof2.ProfilePP)
		}
		sim2 := simulation.SimulateReplayWithMode(bm, rep2, cfg.LazerWindows, cfg.ScoreMode)
		fmt.Printf("[score-check] P2 mode=%s sim_score=%d osr_score=%d diff=%+d sim_acc=%.2f%%\n",
			sim2.ScoreMode, sim2.FinalScore, rep2.TotalScore, sim2.FinalScore-int(rep2.TotalScore), sim2.FinalAcc)
		sk2 := sk
		if *skin2Path != "" {
			sk2 = skin.LoadSkin(*skin2Path, bm.KeyCount, boldFont)
		}
		// Comparison mode: ALL HITSOUNDS REMOVED (music-only!)
		var musicBytes []byte
		if !*noAudio {
			pcm := audio.BuildMixedPCM(bm, nil, videoStartMapMs, totalVideoSec, rate, preservePitch, "")
			musicBytes = audio.PCMToBytes(pcm)
		}
		initSec := time.Since(tInitStart).Seconds()
		stats, err := render.RenderCompareVideo(
			bm, rep, rep2, meta, meta2, prof1, prof2, sk, sk2, sim, sim2,
			musicBytes, regFont, boldFont,
			*outPath, cfg, videoStartMapMs, totalVideoSec, *noAudio,
		)
		if err != nil {
			fmt.Fprintf(os.Stderr, "Compare render failed: %v\n", err)
			os.Exit(1)
		}
		totalSec := time.Since(tTotalStart).Seconds()
		fmt.Printf("[go-engine] COMPARE %s vs %s | %s [%s] | %dK | %dx%d@%d %s\n",
			rep.PlayerName, rep2.PlayerName, meta.TitleUnicode, meta.Version, bm.KeyCount, cfg.Width, cfg.Height, cfg.FPS, cfg.Codec)
		fmt.Printf("METRIC init_sec=%.4f\n", initSec)
		fmt.Printf("METRIC render_sec=%.4f\n", stats.RenderTimeSec)
		fmt.Printf("METRIC total_sec=%.4f\n", totalSec)
		fmt.Printf("METRIC frames=%d\n", stats.TotalFrames)
		fmt.Printf("METRIC avg_fps=%.2f\n", stats.AvgFPS)
		return
	}

	var mixedBytes []byte
	if !*noAudio {
		pcm := audio.BuildMixedPCM(bm, sim.AudioEvents, videoStartMapMs, totalVideoSec, rate, preservePitch, *skinPath)
		mixedBytes = audio.PCMToBytes(pcm)
	}

	initSec := time.Since(tInitStart).Seconds()

	stats, err := render.RenderVideo(
		bm, rep, meta, prof1, sk, sim, mixedBytes,
		regFont, boldFont,
		*outPath, cfg,
		videoStartMapMs, totalVideoSec, *noAudio,
	)
	if err != nil {
		fmt.Fprintf(os.Stderr, "Render failed: %v\n", err)
		os.Exit(1)
	}

	totalSec := time.Since(tTotalStart).Seconds()
	modLabel := strings.Join(meta.ModBadges, ",")
	if modLabel == "" {
		modLabel = "NM"
	}
	mbTag := ""
	if cfg.MBEnabled {
		mbTag = fmt.Sprintf(" MB(%dx@%.2f)", cfg.MBSamples, cfg.MBIntensity)
	}
	fmt.Printf(
		"[go-engine] Map=%s - %s [%s] | %dK | SR=%.2f | PP=%.2f | Mods=%s | %dx%d@%d %s%s\n",
		meta.ArtistUnicode, meta.TitleUnicode, meta.Version, bm.KeyCount, meta.StarRating, meta.PPAchieved, modLabel,
		cfg.Width, cfg.Height, cfg.FPS, cfg.Codec, mbTag,
	)
	fmt.Printf("METRIC init_sec=%.4f\n", initSec)
	fmt.Printf("METRIC render_sec=%.4f\n", stats.RenderTimeSec)
	fmt.Printf("METRIC total_sec=%.4f\n", totalSec)
	fmt.Printf("METRIC frames=%d\n", stats.TotalFrames)
	fmt.Printf("METRIC avg_fps=%.2f\n", stats.AvgFPS)
}

func findRepoRoot(start string) string {
	candidates := []string{start, filepath.Join(start, "..")}
	if wd, err := os.Getwd(); err == nil {
		candidates = append(candidates, wd, filepath.Join(wd, ".."))
	}
	for _, c := range candidates {
		if _, err := os.Stat(filepath.Join(c, "assets")); err == nil {
			return c
		}
	}
	return "."
}
