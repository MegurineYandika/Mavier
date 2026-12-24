package render

import (
	"fmt"
	"image"
	"image/color"
	"math"
	"sort"
	"time"

	"mavier/go-engine/internal/catch"
	"mavier/go-engine/internal/config"
	"mavier/go-engine/internal/osuapi"
	"mavier/go-engine/internal/replay"
)

func RenderCatchVideo(
	cb *catch.Beatmap,
	rep *replay.Replay,
	meta osuapi.ResolvedMetadata,
	prof osuapi.PlayerProfile,
	sim *catch.SimTimeline,
	mixedPCMBytes []byte,
	regFontData, boldFontData []byte,
	skinPath string,
	outPath string,
	cfg config.RenderConfig,
	videoStartMapMs, totalVideoSec float64,
	noAudio bool,
) (RenderStats, error) {
	tStart := time.Now()
	bm := cb.Source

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

	// 4 distinct fruit silhouettes (Pear, Grapes, Apple, Orange) + Teardrop Droplet + Crescent Banana + Catcher
	fruitCols := [4]color.RGBA{
		{132, 224, 92, 255},  // Pear green
		{178, 108, 245, 255}, // Grapes purple
		{240, 78, 92, 255},   // Apple red
		{252, 165, 58, 255},  // Orange
	}
	fruitBuilders := [4]func(int, color.RGBA) *image.RGBA{
		makePearRGBA, makeGrapesRGBA, makeAppleRGBA, makeOrangeRGBA,
	}
	var fruitUVs [4]UVRect
	skinFruitNames := [4][]string{
		{"fruit-pear"}, {"fruit-grapes"}, {"fruit-apple"}, {"fruit-orange"},
	}
	for i := 0; i < 4; i++ {
		img := loadOptionalSkinSprite(skinPath, skinFruitNames[i], 192)
		if img == nil {
			img = fruitBuilders[i](160, fruitCols[i])
		}
		fruitUVs[i] = atlas.Add(fmt.Sprintf("fruit_%d", i), img, false)
	}

	dropImg := loadOptionalSkinSprite(skinPath, []string{"fruit-drop"}, 128)
	if dropImg == nil {
		dropImg = makeDropletRGBA(96, color.RGBA{110, 210, 255, 255})
	}
	dropUV := atlas.Add("drop", dropImg, false)

	bananaImg := loadOptionalSkinSprite(skinPath, []string{"fruit-bananas"}, 160)
	if bananaImg == nil {
		bananaImg = makeBananaRGBA(128, color.RGBA{255, 228, 72, 255})
	}
	bananaUV := atlas.Add("banana", bananaImg, false)
	glowUV := atlas.Add("glow", makeSoftGlowRGBA(192, color.RGBA{255, 52, 52, 255}), false)

	catcherImg := loadOptionalSkinSprite(skinPath, []string{"fruit-catcher-idle"}, 256)
	if catcherImg == nil {
		catcherImg = makeCatcherPlateRGBA(220, 180)
	}
	catcherUV := atlas.Add("catcher", catcherImg, false)

	catcherKiaiUV := catcherUV
	if kiaiImg := loadOptionalSkinSprite(skinPath, []string{"fruit-catcher-kiai"}, 256); kiaiImg != nil {
		catcherKiaiUV = atlas.Add("catcher_kiai", kiaiImg, false)
	}

	sess, err := newModeGLSession(bm, atlas, glyphAtlas, glyphUV, whiteUV, mixedPCMBytes, outPath, cfg, noAudio)
	if err != nil {
		return RenderStats{}, err
	}

	W := float32(cfg.Width)
	H := float32(cfg.Height)
	hudScale := H / 1080.0

	// Exact osu!lazer CatchPlayfieldAdjustmentContainer.cs scaling:
	// base_game = 1024x768, playfield_size_adjust = 0.8 -> Playable area = 819.2x614.4 at Y = 768 * ((1 - 0.8) / 4 * 3) = 115.2
	const playfieldSizeAdjust = 0.8
	gameScale := H / 768.0
	aspect := float64(cfg.Width) / float64(cfg.Height)
	// Narrower than 4:3 scales down to fit width
	if aspect < 1024.0/768.0 {
		gameScale = W / 1024.0
	}
	pfW := float32(1024.0*playfieldSizeAdjust) * gameScale
	_ = float32(768.0*playfieldSizeAdjust) * gameScale
	pfScale := pfW / float32(catch.PlayfieldW) // 1.6 * gameScale
	pfX0 := (W - pfW) * 0.5
	pfY0 := float32(768.0*((1.0-playfieldSizeAdjust)/4.0*3.0)) * gameScale

	toScreenX := func(ox float64) float32 { return pfX0 + float32(ox)*pfScale }
	toScreenY := func(oy float64) float32 { return pfY0 + float32(oy)*pfScale }

	// Exact osu!lazer visual sizes:
	// Fruit: (OBJECT_RADIUS*2 / FruitPiece.RADIUS_ADJUST) * Scale = (128 / 1.1) * Scale
	// Droplet: DropletPiece Size = OBJECT_RADIUS / 2 = 32 * Scale
	// TinyDroplet: Droplet / 2 = 16 * Scale
	// Banana: 128 * 0.6 * Scale = 76.8 * Scale
	fruitD := float32((128.0/1.1)*cb.Scale) * pfScale
	dropD := float32(32.0*cb.Scale) * pfScale
	tinyD := float32(16.0*cb.Scale) * pfScale
	bananaD := float32(76.8*cb.Scale) * pfScale
	catcherW := float32(cb.CatchWidth/catch.AllowedCatchRange) * pfScale
	catcherH := catcherW * 0.82
	catcherScreenY := toScreenY(catch.CatcherY)

	// Precompute object start times for O(log N) visibility culling
	objTimes := make([]float64, len(cb.Objects))
	for i, o := range cb.Objects {
		objTimes[i] = o.StartTime
	}

	rate := rep.Mods.RateMultiplier()
	totalFrames := int(math.Round(totalVideoSec * float64(cfg.FPS)))
	if totalFrames < 1 {
		totalFrames = 1
	}

	drawPlayfield := func(mapTimeMs float64) {
		// Subtle playfield frame
		sess.pushRect(pfX0-2*hudScale, 0, pfW+4*hudScale, H, 0.04, 0.05, 0.07, 0.42)
		sess.pushRect(pfX0-2*hudScale, 0, 2*hudScale, H, 1, 1, 1, 0.14)
		sess.pushRect(pfX0+pfW, 0, 2*hudScale, H, 1, 1, 1, 0.14)

		st := sim.StateAt(mapTimeMs)
		tp := bm.TimingAt(mapTimeMs)
		cx, dashing, facing := sim.CatcherStateAt(mapTimeMs)
		catcherSX := toScreenX(cx)
		activeCatcherUV := catcherUV
		if tp.Kiai {
			activeCatcherUV = catcherKiaiUV
		}

		// Dash / HyperDash afterimage trail (sample previous 5 instants)
		if dashing || st.HyperActive {
			tr, tg, tb := float32(0.55), float32(0.85), float32(1.0)
			if st.HyperActive {
				tr, tg, tb = 1.0, 0.25, 0.25
			}
			for k := 1; k <= 5; k++ {
				px, _, pFacing := sim.CatcherStateAt(mapTimeMs - float64(k)*18.0)
				psx := toScreenX(px)
				a := float32(0.32 - float64(k)*0.055)
				sess.pushFlipped(psx-catcherW*0.5, catcherScreenY-10*pfScale, catcherW, catcherH, activeCatcherUV, pFacing < 0, false, tr, tg, tb, a)
			}
		}

		// Catcher sprite (flipped horizontally when facing < 0, tinted crimson when HyperDashing)
		cr, cg, cbCol := float32(1), float32(1), float32(1)
		if st.HyperActive {
			cr, cg, cbCol = 1.0, 0.36, 0.36
			sess.push(catcherSX-catcherW*0.75, catcherScreenY-catcherH*0.25, catcherW*1.5, catcherH*1.2, glowUV, 1, 0.2, 0.2, 0.35)
		}
		sess.pushFlipped(catcherSX-catcherW*0.5, catcherScreenY-10*pfScale, catcherW, catcherH, activeCatcherUV, facing < 0, false, cr, cg, cbCol, 1.0)

		// Stacked fruits on the catcher plate + Platter Drop animation on miss (450ms gravity drop & fade)
		plateFruitD := fruitD * 0.5
		const platterDropMs = 450.0
		for _, pf := range sim.PlateFruits {
			if pf.CatchTime > mapTimeMs {
				continue
			}
			uv := fruitUVs[pf.FruitVisual%4]
			if mapTimeMs < pf.ClearTime {
				fx := catcherSX + float32(pf.OffX)*pfScale
				fy := catcherScreenY - float32(pf.StackY)*pfScale*0.6 - plateFruitD*0.42
				sess.push(fx-plateFruitD*0.5, fy-plateFruitD*0.5, plateFruitD, plateFruitD, uv, 1, 1, 1, 0.95)
			} else if pf.ClearTime < 1e17 && mapTimeMs < pf.ClearTime+platterDropMs {
				clearCX, _, _ := sim.CatcherStateAt(pf.ClearTime)
				dtSec := (mapTimeMs - pf.ClearTime) / 1000.0
				frac := (mapTimeMs - pf.ClearTime) / platterDropMs
				fx := toScreenX(clearCX) + float32(pf.OffX)*pfScale + float32(pf.OffX*dtSec*1.35)*pfScale
				fy := catcherScreenY - float32(pf.StackY)*pfScale*0.6 - plateFruitD*0.42 + float32(0.5*1250.0*dtSec*dtSec)*pfScale
				alpha := float32(math.Max(0, 1.0-frac)) * 0.95
				sess.push(fx-plateFruitD*0.5, fy-plateFruitD*0.5, plateFruitD, plateFruitD, uv, 1, 1, 1, alpha)
			}
		}

		// Falling objects within [mapTimeMs - 140, mapTimeMs + TimePreempt]
		lo := sort.SearchFloat64s(objTimes, mapTimeMs-140.0)
		hi := sort.SearchFloat64s(objTimes, mapTimeMs+cb.TimePreempt+50.0)
		for i := lo; i < hi; i++ {
			o := cb.Objects[i]
			res := sim.Results[i]
			if res.Judged && res.Caught && mapTimeMs >= res.CatchTime {
				continue
			}
			prog := 1.0 - (o.StartTime-mapTimeMs)/cb.TimePreempt
			if prog < -0.05 || prog > 1.35 {
				continue
			}
			oy := catch.SpawnY + prog*(catch.CatcherY-catch.SpawnY)
			sx := toScreenX(o.EffectiveX)
			sy := toScreenY(oy)

			alpha := float32(1.0)
			if prog > 1.0 {
				// Missed fruit falling past plate fades out
				alpha = float32(math.Max(0, 1.0-(prog-1.0)/0.35))
			}

			var d float32
			var uv UVRect
			switch o.Kind {
			case catch.KindFruit:
				d = fruitD
				uv = fruitUVs[o.FruitVisual%4]
			case catch.KindDroplet:
				d = dropD
				uv = dropUV
			case catch.KindTinyDroplet:
				d = tinyD
				uv = dropUV
			case catch.KindBanana:
				d = bananaD
				uv = bananaUV
			}

			// Exact osu!lazer HyperDash glowing red outline behind fruit/droplet
			if o.HyperDash {
				hd := d * 1.48
				sess.push(sx-hd*0.5, sy-hd*0.5, hd, hd, glowUV, 1.0, 0.16, 0.16, 0.85*alpha)
			}
			sess.push(sx-d*0.5, sy-d*0.5, d, d, uv, 1, 1, 1, alpha)
		}
	}

	drawHUD := func(mapTimeMs float64, videoTimeSec float64) {
		st := sim.StateAt(mapTimeMs)
		cx, _, _ := sim.CatcherStateAt(mapTimeMs)
		catcherSX := toScreenX(cx)

		// Top-left header
		hw := float32(headerImg.Bounds().Dx()) * hudScale * 0.85
		hh := float32(headerImg.Bounds().Dy()) * hudScale * 0.85
		sess.push(24*hudScale, 18*hudScale, hw, hh, headerUV, 1, 1, 1, 0.95)

		// Top-right Score + Accuracy + Lazer badge
		if cfg.ShowScoreAcc {
			sess.pushText(fmt.Sprintf("%07d", st.Score), W-28*hudScale, 20*hudScale, 0.95*hudScale, true, 1, 1, 1, 0.98)
			sess.pushText(fmt.Sprintf("%.2f%%", st.Accuracy), W-28*hudScale, 76*hudScale, 0.60*hudScale, true, 0.68, 0.92, 1.0, 0.95)
			sess.pushText("CATCH LAZER", W-28*hudScale, 114*hudScale, 0.34*hudScale, true, 0.52, 0.94, 0.68, 0.90)
		}

		// Live Combo floating above catcher
		if st.Combo > 0 {
			cStr := fmt.Sprintf("%dx", st.Combo)
			cScale := 0.72 * hudScale
			cw := sess.measureText(cStr, cScale)
			sess.pushText(cStr, catcherSX-cw*0.5, catcherScreenY-95*pfScale, cScale, false, 1, 1, 1, 0.92)
		}

		// HP Bar top-center
		if cfg.ShowHPBar {
			hpW := pfW * 0.55
			hpH := 10 * hudScale
			hpX := (W - hpW) * 0.5
			hpY := 22 * hudScale
			sess.pushRect(hpX, hpY, hpW, hpH, 0.14, 0.16, 0.20, 0.82)
			sess.pushRect(hpX, hpY, hpW*float32(st.HP), hpH, 0.42, 0.92, 0.64, 0.95)
		}

		// Judgement Counter (bottom right)
		if cfg.ShowJudgementCounter {
			jx := W - 260*hudScale
			jy := H - 185*hudScale
			sess.pushRect(jx-16*hudScale, jy-12*hudScale, 250*hudScale, 165*hudScale, 0.08, 0.09, 0.12, 0.78)
			rowS := 0.40 * hudScale
			sess.pushText("FRUIT", jx, jy, rowS, false, 0.55, 0.95, 0.52, 0.95)
			sess.pushText(fmt.Sprintf("%d", st.Fruits), W-34*hudScale, jy, rowS, true, 1, 1, 1, 0.95)
			sess.pushText("DROP", jx, jy+34*hudScale, rowS, false, 0.45, 0.85, 1.0, 0.95)
			sess.pushText(fmt.Sprintf("%d", st.Droplets), W-34*hudScale, jy+34*hudScale, rowS, true, 1, 1, 1, 0.95)
			sess.pushText("TINY", jx, jy+68*hudScale, rowS, false, 0.82, 0.86, 0.96, 0.95)
			sess.pushText(fmt.Sprintf("%d", st.TinyDrops), W-34*hudScale, jy+68*hudScale, rowS, true, 1, 1, 1, 0.95)
			sess.pushText("MISS", jx, jy+102*hudScale, rowS, false, 0.95, 0.28, 0.28, 0.95)
			sess.pushText(fmt.Sprintf("%d", st.Miss), W-34*hudScale, jy+102*hudScale, rowS, true, 1, 1, 1, 0.95)
		}

		// Player tag bottom-left
		pw := float32(playerTagImg.Bounds().Dx()) * hudScale * 0.85
		ph := float32(playerTagImg.Bounds().Dy()) * hudScale * 0.85
		sess.push(24*hudScale, H-ph-22*hudScale, pw, ph, playerTagUV, 1, 1, 1, 0.92)

		// Intro Card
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
		if cfg.EndingDuration > 0 && mapTimeMs >= cb.LastObjectTime+1000.0 {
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
