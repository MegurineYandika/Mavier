package render

import (
	"fmt"
	"image"
	"image/color"
	"math"
	"sort"
	"time"

	"mavier/go-engine/internal/config"
	"mavier/go-engine/internal/osuapi"
	"mavier/go-engine/internal/replay"
	"mavier/go-engine/internal/taiko"
)

func RenderTaikoVideo(
	tb *taiko.Beatmap,
	rep *replay.Replay,
	meta osuapi.ResolvedMetadata,
	prof osuapi.PlayerProfile,
	sim *taiko.SimTimeline,
	mixedPCMBytes []byte,
	regFontData, boldFontData []byte,
	skinPath string,
	outPath string,
	cfg config.RenderConfig,
	videoStartMapMs, totalVideoSec float64,
	noAudio bool,
) (RenderStats, error) {
	tStart := time.Now()
	bm := tb.Source

	introImg := RenderIntroCardWithProfile(meta, prof, regFontData, boldFontData)
	endingImg := RenderEndingCard(meta, rep, regFontData, boldFontData)
	headerImg := RenderTopLeftHeader(meta, regFontData, boldFontData)
	playerTagImg := RenderPlayerTag(rep.PlayerName, boldFontData)
	glyphAtlas := BuildHUDGlyphAtlas(boldFontData, 56)

	atlas := NewTextureAtlas(4096, 4096)
	whiteImg := image.NewRGBA(image.Rect(0, 0, 4, 4))
	for i := range whiteImg.Pix {
		whiteImg.Pix[i] = 255
	}
	whiteUV := atlas.Add("white", whiteImg, false)
	introUV := atlas.Add("intro", introImg, false)
	endingUV := atlas.Add("ending", endingImg, false)
	headerUV := atlas.Add("header", headerImg, false)
	playerTagUV := atlas.Add("player_tag", playerTagImg, false)
	glyphUV := atlas.Add("glyphs", glyphAtlas.Image, false)

	// Load legacy Taiko skin sprites if present, with crisp Lazer-style procedural fallbacks
	hitCircleImg := loadOptionalSkinSprite(skinPath, []string{"taikohitcircle"}, 256)
	if hitCircleImg == nil {
		hitCircleImg = makeDiscRGBA(192, color.RGBA{255, 255, 255, 255}, color.RGBA{255, 255, 255, 255}, 0.0)
	}
	hitCircleUV := atlas.Add("taiko_hitcircle", hitCircleImg, false)

	hitOverlayImg := loadOptionalSkinSprite(skinPath, []string{"taikohitcircleoverlay"}, 256)
	if hitOverlayImg == nil {
		hitOverlayImg = makeTaikoOverlayRGBA(192)
	}
	hitOverlayUV := atlas.Add("taiko_hitcircleoverlay", hitOverlayImg, false)

	bigCircleImg := loadOptionalSkinSprite(skinPath, []string{"taikobigcircle"}, 256)
	bigCircleUV := hitCircleUV
	if bigCircleImg != nil {
		bigCircleUV = atlas.Add("taiko_bigcircle", bigCircleImg, false)
	}
	bigOverlayImg := loadOptionalSkinSprite(skinPath, []string{"taikobigcircleoverlay"}, 256)
	bigOverlayUV := hitOverlayUV
	if bigOverlayImg != nil {
		bigOverlayUV = atlas.Add("taiko_bigcircleoverlay", bigOverlayImg, false)
	}

	var hit300UV, hit100UV, hit0UV UVRect
	var hasHit300, hasHit100, hasHit0 bool
	if img := loadOptionalSkinSprite(skinPath, []string{"taiko-hit300"}, 256); img != nil {
		hit300UV = atlas.Add("taiko_hit300", img, false)
		hasHit300 = true
	}
	if img := loadOptionalSkinSprite(skinPath, []string{"taiko-hit100"}, 256); img != nil {
		hit100UV = atlas.Add("taiko_hit100", img, false)
		hasHit100 = true
	}
	if img := loadOptionalSkinSprite(skinPath, []string{"taiko-hit0"}, 256); img != nil {
		hit0UV = atlas.Add("taiko_hit0", img, false)
		hasHit0 = true
	}

	rollImg := makeDiscRGBA(192, color.RGBA{242, 185, 42, 255}, color.RGBA{255, 245, 210, 255}, 0.13)
	rollUV := atlas.Add("roll", rollImg, false)

	swellImg := makeDiscRGBA(220, color.RGBA{255, 168, 38, 255}, color.RGBA{255, 255, 255, 255}, 0.12)
	swellUV := atlas.Add("swell", swellImg, false)

	ringUV := atlas.Add("target_ring", makeRingRGBA(220, color.RGBA{230, 235, 245, 215}, 0.10), false)
	explodeRingUV := atlas.Add("explode_ring", makeRingRGBA(220, color.RGBA{255, 255, 255, 255}, 0.14), false)
	glowUV := atlas.Add("glow", makeSoftGlowRGBA(192, color.RGBA{255, 255, 255, 255}), false)

	// Input Drum left/right Don (inner semi-circle) & Kat (outer ring half) visual helpers
	drumBaseUV := atlas.Add("drum_base", makeDiscRGBA(220, color.RGBA{34, 38, 48, 255}, color.RGBA{85, 92, 108, 255}, 0.06), false)
	donLeftUV := atlas.Add("drum_don_l", makeSemiCircleRGBA(180, true, color.RGBA{255, 255, 255, 255}), false)
	donRightUV := atlas.Add("drum_don_r", makeSemiCircleRGBA(180, false, color.RGBA{255, 255, 255, 255}), false)
	katLeftUV := atlas.Add("drum_kat_l", makeHalfRingRGBA(220, true, color.RGBA{255, 255, 255, 255}, 0.24), false)
	katRightUV := atlas.Add("drum_kat_r", makeHalfRingRGBA(220, false, color.RGBA{255, 255, 255, 255}, 0.24), false)

	sess, err := newModeGLSession(bm, atlas, glyphAtlas, glyphUV, whiteUV, mixedPCMBytes, outPath, cfg, noAudio)
	if err != nil {
		return RenderStats{}, err
	}

	W := float32(cfg.Width)
	H := float32(cfg.Height)
	aspect := float64(cfg.Width) / float64(cfg.Height)
	timeRange := taiko.TimeRange(aspect)

	// Exact osu!lazer TaikoPlayfieldAdjustmentContainer.cs scaling:
	// base_relative_height = BASE_HEIGHT / 768.0; Scale = (H / 768.0) * (relativeHeight / base_relative_height)
	const maxAspect = 16.0 / 9.0
	const minAspect = 5.0 / 4.0
	baseRelH := taiko.BasePlayfieldH / 768.0
	relH := baseRelH
	if aspect > maxAspect {
		relH *= aspect / maxAspect
	} else if aspect < minAspect {
		relH *= aspect / minAspect
	}
	if relH > 1.0/3.0 {
		relH = 1.0 / 3.0
	}
	scaleY := float32((float64(cfg.Height) / 768.0) * (relH / baseRelH))

	// Exact osu!lazer TaikoPlayfield.cs geometry (Y = 135/480, BASE_HEIGHT = 200, INPUT_DRUM_WIDTH = 180, target = 180 + 100 - 24 = 256)
	pfY := float32(135.0/480.0) * H
	pfH := float32(taiko.BasePlayfieldH) * scaleY
	pfCenterY := pfY + pfH*0.5
	drumW := float32(180.0) * scaleY
	targetX := float32(256.0) * scaleY
	scrollLen := W - targetX

	baseNoteD := pfH * float32(taiko.DefaultNoteSize)
	strongNoteD := baseNoteD * float32(taiko.StrongNoteScale)
	rate := rep.Mods.RateMultiplier()
	totalFrames := int(math.Round(totalVideoSec * float64(cfg.FPS)))
	if totalFrames < 1 {
		totalFrames = 1
	}

	// Precompute key flash, judge, and hit-error lookup tables
	flashTimes := make([]float64, len(sim.KeyFlashes))
	for i, kf := range sim.KeyFlashes {
		flashTimes[i] = kf.TimeMs
	}
	judgeTimes := make([]float64, len(sim.JudgeEvents))
	for i, je := range sim.JudgeEvents {
		judgeTimes[i] = je.TimeMs
	}
	hitErrTimes := make([]float64, len(sim.HitErrors))
	for i, he := range sim.HitErrors {
		hitErrTimes[i] = he.TimeMs
	}

	drawPlayfield := func(mapTimeMs float64) {
		tp := bm.TimingAt(mapTimeMs)
		// Playfield track backdrop
		sess.pushRect(0, pfY-6*scaleY, W, pfH+12*scaleY, 0.08, 0.09, 0.11, 0.92)
		if tp.Kiai {
			sess.pushRect(drumW, pfY, W-drumW, pfH, 0.95, 0.65, 0.18, 0.10)
		}
		sess.pushRect(drumW, pfY, W-drumW, pfH, 0.06, 0.07, 0.09, 0.85)
		// Top & bottom subtle rails
		sess.pushRect(0, pfY-3*scaleY, W, 3*scaleY, 0.85, 0.88, 0.94, 0.35)
		sess.pushRect(0, pfY+pfH, W, 3*scaleY, 0.85, 0.88, 0.94, 0.35)

		// Barlines
		for _, bl := range tb.Barlines {
			dt := bl.Time - mapTimeMs
			if dt < -350 || dt > timeRange*1.4 {
				continue
			}
			bx := targetX + float32((dt/timeRange)*bl.ScrollMultiplier)*scrollLen
			if bx < drumW || bx > W+20 {
				continue
			}
			bw := float32(2.0) * scaleY
			a := float32(0.28)
			if bl.Major {
				bw = float32(3.5) * scaleY
				a = 0.55
			}
			sess.pushRect(bx-bw*0.5, pfY, bw, pfH, 1, 1, 1, a)
		}

		// Hit Target receptor ring
		ringD := baseNoteD * 1.12
		sess.push(targetX-ringD*0.5, pfCenterY-ringD*0.5, ringD, ringD, ringUV, 1, 1, 1, 0.85)

		// Expanding Hit Explosion rings at Hit Target on GREAT (gold) and OK (green) hits (180ms ease-out)
		const explodeDur = 180.0
		ei := sort.SearchFloat64s(judgeTimes, mapTimeMs-explodeDur)
		for ei < len(sim.JudgeEvents) && sim.JudgeEvents[ei].TimeMs <= mapTimeMs {
			je := sim.JudgeEvents[ei]
			if je.Judge == taiko.JudgeGreat || je.Judge == taiko.JudgeOk {
				p := clamp01((mapTimeMs - je.TimeMs) / explodeDur)
				easeOut := 1.0 - (1.0-p)*(1.0-p)*(1.0-p)
				baseD := baseNoteD
				if je.IsStrong {
					baseD = strongNoteD
				}
				expD := baseD * float32(1.0+0.88*easeOut)
				a := float32(1.0 - p)
				er, eg, eb := float32(1.0), float32(0.82), float32(0.24) // GREAT gold
				if je.Judge == taiko.JudgeOk {
					er, eg, eb = 0.36, 0.92, 0.58 // OK green
				}
				glowD := expD * 1.15
				sess.push(targetX-glowD*0.5, pfCenterY-glowD*0.5, glowD, glowD, glowUV, er, eg, eb, a*0.38)
				sess.push(targetX-expD*0.5, pfCenterY-expD*0.5, expD, expD, explodeRingUV, er, eg, eb, a*0.92)
			}
			ei++
		}

		// Draw notes right-to-left (reverse order so earlier notes sit on top!)
		for i := len(tb.Objects) - 1; i >= 0; i-- {
			o := tb.Objects[i]
			os := sim.Objects[i]
			if o.Kind == taiko.KindDon || o.Kind == taiko.KindKat {
				if os.Judged && os.Judge != taiko.JudgeMiss && mapTimeMs >= os.JudgeTime {
					continue
				}
				dt := o.StartTime - mapTimeMs
				if dt < -250 || dt > timeRange*1.5 {
					continue
				}
				nx := targetX + float32((dt/timeRange)*o.ScrollMultiplier)*scrollLen
				if nx < drumW-strongNoteD || nx > W+strongNoteD {
					continue
				}
				d := baseNoteD
				baseUV := hitCircleUV
				ovUV := hitOverlayUV
				if o.IsStrong {
					d = strongNoteD
					baseUV = bigCircleUV
					ovUV = bigOverlayUV
				}
				nr, ng, nb := float32(235.0/255.0), float32(69.0/255.0), float32(44.0/255.0) // Don red
				if o.Kind == taiko.KindKat {
					nr, ng, nb = float32(67.0/255.0), float32(142.0/255.0), float32(172.0/255.0) // Kat blue
				}
				alpha := float32(1.0)
				if os.Judged && os.Judge == taiko.JudgeMiss {
					alpha = 0.45
				}
				sess.push(nx-d*0.5, pfCenterY-d*0.5, d, d, baseUV, nr, ng, nb, alpha)
				sess.push(nx-d*0.5, pfCenterY-d*0.5, d, d, ovUV, 1, 1, 1, alpha)
				continue
			}

			if o.Kind == taiko.KindDrumRoll {
				dtStart := o.StartTime - mapTimeMs
				dtEnd := o.EndTime - mapTimeMs
				if dtEnd < -300 || dtStart > timeRange*1.5 {
					continue
				}
				x0 := targetX + float32((dtStart/timeRange)*o.ScrollMultiplier)*scrollLen
				x1 := targetX + float32((dtEnd/timeRange)*o.ScrollMultiplier)*scrollLen
				d := baseNoteD * 0.88
				if o.IsStrong {
					d = strongNoteD * 0.88
				}
				if x1 > x0 {
					sess.pushRect(x0, pfCenterY-d*0.44, x1-x0, d*0.88, 0.95, 0.72, 0.18, 0.92)
				}
				sess.push(x1-d*0.5, pfCenterY-d*0.5, d, d, rollUV, 0.95, 0.78, 0.25, 0.95)
				sess.push(x0-d*0.5, pfCenterY-d*0.5, d, d, rollUV, 1, 1, 1, 1)
				continue
			}

			if o.Kind == taiko.KindSwell {
				if mapTimeMs >= o.StartTime-300 && mapTimeMs <= o.EndTime+150 && !os.SwellDone {
					prog := float32(0)
					if o.RequiredHits > 0 {
						prog = float32(math.Min(1.0, float64(os.SwellHits)/float64(o.RequiredHits)))
					}
					d := strongNoteD * (1.2 + prog*0.65)
					sess.push(targetX-d*0.5, pfCenterY-d*0.5, d, d, glowUV, 1.0, 0.72, 0.15, 0.45)
					sess.push(targetX-d*0.42, pfCenterY-d*0.42, d*0.84, d*0.84, swellUV, 1, 1, 1, 0.95)
					rem := o.RequiredHits - os.SwellHits
					if rem < 0 {
						rem = 0
					}
					rStr := fmt.Sprintf("%d", rem)
					rScale := float32(0.85) * (H / 1080.0)
					rw := sess.measureText(rStr, rScale)
					sess.pushText(rStr, targetX-rw*0.5, pfCenterY-float32(glyphAtlas.LineHeight)*rScale*0.5, rScale, false, 1, 1, 1, 1)
				}
			}
		}

		// Left Input Drum panel (covers notes that pass behind it)
		sess.pushRect(0, pfY-6*scaleY, drumW, pfH+12*scaleY, 0.12, 0.13, 0.16, 0.98)
		sess.pushRect(drumW-3*scaleY, pfY-6*scaleY, 3*scaleY, pfH+12*scaleY, 0.45, 0.48, 0.55, 0.6)

		drumCX := drumW * 0.52
		drumCY := pfCenterY
		drumD := pfH * 0.76
		innerDonD := drumD * 0.68
		// Base drum body + subtle resting Kat rim halves and Don inner halves
		sess.push(drumCX-drumD*0.5, drumCY-drumD*0.5, drumD, drumD, drumBaseUV, 1, 1, 1, 0.96)
		sess.push(drumCX-drumD*0.5, drumCY-drumD*0.5, drumD, drumD, katLeftUV, 0.30, 0.56, 0.72, 0.28)
		sess.push(drumCX-drumD*0.5, drumCY-drumD*0.5, drumD, drumD, katRightUV, 0.30, 0.56, 0.72, 0.28)
		sess.push(drumCX-innerDonD*0.5, drumCY-innerDonD*0.5, innerDonD, innerDonD, donLeftUV, 0.78, 0.26, 0.20, 0.24)
		sess.push(drumCX-innerDonD*0.5, drumCY-innerDonD*0.5, innerDonD, innerDonD, donRightUV, 0.78, 0.26, 0.20, 0.24)
		sess.push(drumCX-drumD*0.5, drumCY-drumD*0.5, drumD, drumD, ringUV, 0.88, 0.90, 0.96, 0.78)

		// Active key flashes in the last 130ms (crisp Left/Right Don inner semi-circles & Kat outer ring halves)
		const flashDur = 130.0
		fi := sort.SearchFloat64s(flashTimes, mapTimeMs-flashDur)
		for fi < len(sim.KeyFlashes) && sim.KeyFlashes[fi].TimeMs <= mapTimeMs {
			kf := sim.KeyFlashes[fi]
			age := mapTimeMs - kf.TimeMs
			a := float32(math.Max(0, 1.0-age/flashDur))
			isLeft := kf.KeyBit == 1 || kf.KeyBit == 2
			isKat := kf.KeyBit == 2 || kf.KeyBit == 8
			if isKat {
				uv := katRightUV
				if isLeft {
					uv = katLeftUV
				}
				sess.push(drumCX-drumD*0.5, drumCY-drumD*0.5, drumD, drumD, uv, 0.28, 0.70, 0.96, a*0.95)
			} else {
				uv := donRightUV
				if isLeft {
					uv = donLeftUV
				}
				sess.push(drumCX-innerDonD*0.5, drumCY-innerDonD*0.5, innerDonD, innerDonD, uv, 0.96, 0.32, 0.22, a*0.95)
			}
			fi++
		}

		// Judgement popups at Hit Target (last 350ms): legacy skin sprite if available, else crisp text
		ji := sort.SearchFloat64s(judgeTimes, mapTimeMs-350.0)
		for ji < len(sim.JudgeEvents) && sim.JudgeEvents[ji].TimeMs <= mapTimeMs {
			je := sim.JudgeEvents[ji]
			age := mapTimeMs - je.TimeMs
			a := float32(math.Max(0, 1.0-age/350.0))
			yOff := float32(age/350.0) * 28.0 * scaleY

			var spUV UVRect
			hasSp := false
			switch je.Judge {
			case taiko.JudgeGreat:
				spUV, hasSp = hit300UV, hasHit300
			case taiko.JudgeOk:
				spUV, hasSp = hit100UV, hasHit100
			case taiko.JudgeMiss:
				spUV, hasSp = hit0UV, hasHit0
			}
			if hasSp {
				popScale := float32(1.0)
				if age < 60.0 {
					popScale = float32(0.82 + 0.26*(age/60.0))
				}
				sh := baseNoteD * 0.72 * popScale
				asp := spUV.Aspect
				if asp <= 0.01 {
					asp = 1.0
				}
				sw := sh * asp
				sess.push(targetX-sw*0.5, pfY-sh*0.75-yOff, sw, sh, spUV, 1, 1, 1, a)
			} else {
				lbl := "GREAT"
				cr, cg, cb := float32(1.0), float32(0.78), float32(0.22)
				if je.Judge == taiko.JudgeOk {
					lbl = "OK"
					cr, cg, cb = 0.42, 0.92, 0.62
				} else if je.Judge == taiko.JudgeMiss {
					lbl = "MISS"
					cr, cg, cb = 0.95, 0.28, 0.28
				}
				jScale := float32(0.55) * (H / 1080.0)
				jw := sess.measureText(lbl, jScale)
				sess.pushText(lbl, targetX-jw*0.5, pfY-24*scaleY-yOff, jScale, false, cr, cg, cb, a)
			}
			ji++
		}
	}

	drawHUD := func(mapTimeMs float64, videoTimeSec float64) {
		st := sim.StateAt(mapTimeMs)
		// Top-left header
		hw := float32(headerImg.Bounds().Dx()) * (H / 1080.0) * 0.85
		hh := float32(headerImg.Bounds().Dy()) * (H / 1080.0) * 0.85
		sess.push(24*(H/1080.0), 18*(H/1080.0), hw, hh, headerUV, 1, 1, 1, 0.95)

		// Top-right Score + Accuracy + Lazer badge
		hudScale := float32(H) / 1080.0
		if cfg.ShowScoreAcc {
			scStr := fmt.Sprintf("%07d", st.Score)
			sess.pushText(scStr, W-28*hudScale, 20*hudScale, 0.95*hudScale, true, 1, 1, 1, 0.98)
			accStr := fmt.Sprintf("%.2f%%", st.Accuracy)
			sess.pushText(accStr, W-28*hudScale, 76*hudScale, 0.60*hudScale, true, 0.68, 0.92, 1.0, 0.95)
			sess.pushText("TAIKO LAZER", W-28*hudScale, 114*hudScale, 0.34*hudScale, true, 0.95, 0.55, 0.38, 0.90)
		}

		// Combo on Left Input Drum
		if st.Combo > 0 {
			cStr := fmt.Sprintf("%dx", st.Combo)
			cScale := 0.80 * hudScale
			cw := sess.measureText(cStr, cScale)
			sess.pushText(cStr, drumW*0.52-cw*0.5, pfCenterY-float32(glyphAtlas.LineHeight)*cScale*0.5, cScale, false, 1, 1, 1, 0.98)
		}

		// HP Bar above playfield with 50% pass threshold marker
		if cfg.ShowHPBar {
			hpX := drumW
			hpY := pfY - 46*scaleY
			hpW := W - drumW - 36*hudScale
			hpH := 10 * scaleY
			sess.pushRect(hpX, hpY, hpW, hpH, 0.14, 0.16, 0.20, 0.85)
			fillW := hpW * float32(st.HP)
			if st.HP >= 0.50 {
				sess.pushRect(hpX, hpY, fillW, hpH, 0.35, 0.88, 0.55, 0.95)
			} else {
				sess.pushRect(hpX, hpY, fillW, hpH, 0.92, 0.45, 0.28, 0.95)
			}
			// 50% clear threshold tick
			sess.pushRect(hpX+hpW*0.5-1.5*scaleY, hpY-3*scaleY, 3*scaleY, hpH+6*scaleY, 1, 1, 1, 0.9)
		}

		// Judgement Counter (bottom right)
		if cfg.ShowJudgementCounter {
			jx := W - 260*hudScale
			jy := H - 155*hudScale
			sess.pushRect(jx-16*hudScale, jy-12*hudScale, 250*hudScale, 130*hudScale, 0.08, 0.09, 0.12, 0.78)
			rowS := 0.42 * hudScale
			sess.pushText("GREAT", jx, jy, rowS, false, 1.0, 0.78, 0.22, 0.95)
			sess.pushText(fmt.Sprintf("%d", st.Great), W-34*hudScale, jy, rowS, true, 1, 1, 1, 0.95)
			sess.pushText("OK", jx, jy+34*hudScale, rowS, false, 0.42, 0.92, 0.62, 0.95)
			sess.pushText(fmt.Sprintf("%d", st.Ok), W-34*hudScale, jy+34*hudScale, rowS, true, 1, 1, 1, 0.95)
			sess.pushText("MISS", jx, jy+68*hudScale, rowS, false, 0.95, 0.28, 0.28, 0.95)
			sess.pushText(fmt.Sprintf("%d", st.Miss), W-34*hudScale, jy+68*hudScale, rowS, true, 1, 1, 1, 0.95)
		}

		// Taiko UR Hit-Error Bar at bottom-center
		if cfg.ShowURBar {
			barW := 360 * hudScale
			barH := 9 * hudScale
			barX := (W - barW) * 0.5
			barY := H - 56*hudScale
			barCX := barX + barW*0.5
			maxRange := sim.Windows.Miss
			if maxRange <= 1.0 {
				maxRange = 100.0
			}
			// Backing panel
			sess.pushRect(barX-14*hudScale, barY-16*hudScale, barW+28*hudScale, 52*hudScale, 0.06, 0.07, 0.10, 0.72)
			// ±Miss band (red)
			sess.pushRect(barX, barY, barW, barH, 0.85, 0.26, 0.28, 0.78)
			// ±Ok band (green)
			okFrac := float32(clamp01(sim.Windows.Ok / maxRange))
			okW := barW * okFrac
			sess.pushRect(barCX-okW*0.5, barY, okW, barH, 0.36, 0.88, 0.54, 0.88)
			// ±Great band (gold)
			grFrac := float32(clamp01(sim.Windows.Great / maxRange))
			grW := barW * grFrac
			sess.pushRect(barCX-grW*0.5, barY, grW, barH, 1.0, 0.80, 0.24, 0.95)
			// Center 0ms marker
			sess.pushRect(barCX-1.5*hudScale, barY-5*hudScale, 3*hudScale, barH+10*hudScale, 1, 1, 1, 0.95)

			// Recent hit-error ticks (last 4000ms)
			const errFadeMs = 4000.0
			hi := sort.SearchFloat64s(hitErrTimes, mapTimeMs-errFadeMs)
			for hi < len(sim.HitErrors) && sim.HitErrors[hi].TimeMs <= mapTimeMs {
				he := sim.HitErrors[hi]
				age := mapTimeMs - he.TimeMs
				a := float32(math.Max(0, 1.0-age/errFadeMs))
				norm := math.Max(-1.0, math.Min(1.0, he.ErrorMs/maxRange))
				tx := barCX + float32(norm)*(barW*0.5)
				tr, tg, tb := float32(1.0), float32(0.92), float32(0.55)
				if he.Judge == taiko.JudgeOk {
					tr, tg, tb = 0.45, 0.96, 0.65
				} else if he.Judge == taiko.JudgeMiss {
					tr, tg, tb = 0.98, 0.34, 0.34
				}
				sess.pushRect(tx-1.2*hudScale, barY-6*hudScale, 2.4*hudScale, barH+12*hudScale, tr, tg, tb, a*0.9)
				hi++
			}

			// Live UR label below bar
			urStr := fmt.Sprintf("UR %.1f", st.UR)
			urScale := 0.36 * hudScale
			urW := sess.measureText(urStr, urScale)
			sess.pushText(urStr, barCX-urW*0.5, barY+barH+8*hudScale, urScale, false, 0.88, 0.92, 0.98, 0.92)
		}

		// Player tag bottom-left
		pw := float32(playerTagImg.Bounds().Dx()) * hudScale * 0.85
		ph := float32(playerTagImg.Bounds().Dy()) * hudScale * 0.85
		sess.push(24*hudScale, H-ph-22*hudScale, pw, ph, playerTagUV, 1, 1, 1, 0.92)

		// Intro Card (0..IntroDuration)
		if cfg.IntroDuration > 0 && videoTimeSec < cfg.IntroDuration {
			alpha := float32(1.0)
			if videoTimeSec < 0.45 {
				alpha = float32(videoTimeSec / 0.45)
			} else if videoTimeSec > cfg.IntroDuration-0.6 {
				alpha = float32(math.Max(0, (cfg.IntroDuration-videoTimeSec)/0.6))
			}
			iw := float32(introImg.Bounds().Dx()) * hudScale
			ih := float32(introImg.Bounds().Dy()) * hudScale
			sess.push((W-iw)*0.5, H-ih-72*hudScale, iw, ih, introUV, 1, 1, 1, alpha)
		}

		// Ending Results Card
		if cfg.EndingDuration > 0 && mapTimeMs >= tb.LastObjectTime+1000.0 {
			endingStartSec := totalVideoSec - cfg.EndingDuration
			if evis, dimA, cardA, slideY, sc := EndingAnimationState(videoTimeSec, endingStartSec, cfg.EndingDuration); evis && cardA > 0.01 {
				sess.pushRect(0, 0, W, H, 0.03, 0.04, 0.07, float32(dimA))
				ew := float32(endingImg.Bounds().Dx()) * hudScale * float32(sc)
				eh := float32(endingImg.Bounds().Dy()) * hudScale * float32(sc)
				ex := (W - ew) * 0.5
				ey := (H-eh)*0.5 + float32(slideY)*hudScale
				sess.push(ex, ey, ew, eh, endingUV, 1, 1, 1, float32(cardA))
			}
		}
	}

	fmt.Printf("STAGE rendering total_frames=%d\n", totalFrames)
	for f := 0; f < totalFrames; f++ {
		sess.renderFrameWithOptionalMB(f, videoStartMapMs, rate, drawPlayfield, drawHUD)
		if (f+1)%120 == 0 || f+1 == totalFrames {
			dt := time.Since(tStart).Seconds()
			fmt.Printf("PROGRESS frame=%d/%d fps=%.1f\n", f+1, totalFrames, float64(f+1)/math.Max(1e-6, dt))
		}
	}
	return sess.finish(totalFrames, tStart)
}
