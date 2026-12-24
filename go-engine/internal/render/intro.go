package render

import (
	"fmt"
	"image"
	"image/color"
	"math"
	"os"
	"path/filepath"
	"strings"

	"golang.org/x/image/font"
	"golang.org/x/image/font/opentype"
	"golang.org/x/image/math/fixed"

	"mavier/go-engine/internal/osuapi"
	"mavier/go-engine/internal/replay"
)

func cubicBezierX(t, p1x, p1y, p2x, p2y float64) float64 {
	if t <= 0 {
		return 0
	}
	if t >= 1 {
		return 1
	}
	u := t
	for i := 0; i < 8; i++ {
		inv := 1.0 - u
		x := 3.0*inv*inv*u*p1x + 3.0*inv*u*u*p2x + u*u*u
		dx := 3.0*inv*inv*p1x + 6.0*inv*u*(p2x-p1x) + 3.0*u*u*(1.0-p2x)
		if math.Abs(dx) < 1e-6 {
			break
		}
		u -= (x - t) / dx
		if u < 0 {
			u = 0
		} else if u > 1 {
			u = 1
		}
	}
	inv := 1.0 - u
	return 3.0*inv*inv*u*p1y + 3.0*inv*u*u*p2y + u*u*u
}

func IntroAnimationState(videoSec, duration float64) (bool, float64, float64) {
	if duration <= 0 || videoSec < 0 || videoSec > duration {
		return false, 0, 0
	}
	fade := math.Min(0.75, duration*0.25)
	if fade < 1e-4 {
		fade = 1e-4
	}
	if videoSec < fade {
		p := videoSec / fade
		e := cubicBezierX(p, 0.16, 1.0, 0.30, 1.0)
		alpha := p * 1.6
		if alpha > 1.0 {
			alpha = 1.0
		}
		return true, 1.0 - e, alpha
	}
	if videoSec <= duration-fade {
		return true, 0, 1.0
	}
	p := (videoSec - (duration - fade)) / fade
	e := cubicBezierX(p, 0.70, 0.0, 0.84, 0.0)
	alpha := 1.0 - e
	if alpha < 0 {
		alpha = 0
	}
	return true, -e * 0.6, alpha
}

func LoadCJKFonts(assetsDir string) ([]byte, []byte) {
	dirs := []string{}
	if assetsDir != "" {
		dirs = append(dirs, assetsDir)
	}
	if wd, err := os.Getwd(); err == nil {
		dirs = append(dirs, filepath.Join(wd, "assets"), filepath.Join(wd, "..", "assets"))
	}
	dirs = append(dirs, `C:\Windows\Fonts`)

	var regBytes, boldBytes []byte
	for _, d := range dirs {
		for _, name := range []string{"NotoSansCJKjp-Regular.otf", "NotoSansJP-VF.ttf"} {
			if regBytes == nil {
				if b, err := os.ReadFile(filepath.Join(d, name)); err == nil {
					regBytes = b
				}
			}
		}
		for _, name := range []string{"NotoSansCJKjp-Bold.otf", "NotoSansJP-VF.ttf"} {
			if boldBytes == nil {
				if b, err := os.ReadFile(filepath.Join(d, name)); err == nil {
					boldBytes = b
				}
			}
		}
	}
	if boldBytes == nil {
		boldBytes = regBytes
	}
	if regBytes == nil {
		regBytes = boldBytes
	}
	return regBytes, boldBytes
}

func newFace(data []byte, size float64) font.Face {
	if len(data) == 0 {
		return nil
	}
	f, err := opentype.Parse(data)
	if err != nil {
		return nil
	}
	face, err := opentype.NewFace(f, &opentype.FaceOptions{
		Size:    size,
		DPI:     72,
		Hinting: font.HintingFull,
	})
	if err != nil {
		return nil
	}
	return face
}

func drawRoundedBox(img *image.RGBA, x0, y0, x1, y1, radius int, fill, border color.RGBA, borderW int) {
	for y := y0; y <= y1; y++ {
		if y < 0 || y >= img.Bounds().Dy() {
			continue
		}
		for x := x0; x <= x1; x++ {
			if x < 0 || x >= img.Bounds().Dx() {
				continue
			}
			dx, dy := 0, 0
			if x < x0+radius {
				dx = (x0 + radius) - x
			} else if x > x1-radius {
				dx = x - (x1 - radius)
			}
			if y < y0+radius {
				dy = (y0 + radius) - y
			} else if y > y1-radius {
				dy = y - (y1 - radius)
			}
			dist := math.Hypot(float64(dx), float64(dy))
			if dx > 0 && dy > 0 && dist > float64(radius) {
				continue
			}
			isBorder := borderW > 0 && (x < x0+borderW || x > x1-borderW || y < y0+borderW || y > y1-borderW ||
				(dx > 0 && dy > 0 && dist > float64(radius-borderW)))
			c := fill
			if isBorder {
				c = border
			}
			// Alpha blend over existing pixel
			off := y*img.Stride + x*4
			if c.A == 255 || img.Pix[off+3] == 0 {
				img.Pix[off+0] = c.R
				img.Pix[off+1] = c.G
				img.Pix[off+2] = c.B
				img.Pix[off+3] = c.A
			} else {
				sa := float64(c.A) / 255.0
				da := float64(img.Pix[off+3]) / 255.0
				oa := sa + da*(1-sa)
				if oa > 0 {
					img.Pix[off+0] = uint8((float64(c.R)*sa + float64(img.Pix[off+0])*da*(1-sa)) / oa)
					img.Pix[off+1] = uint8((float64(c.G)*sa + float64(img.Pix[off+1])*da*(1-sa)) / oa)
					img.Pix[off+2] = uint8((float64(c.B)*sa + float64(img.Pix[off+2])*da*(1-sa)) / oa)
					img.Pix[off+3] = uint8(oa * 255.0)
				}
			}
		}
	}
}

func truncateText(face font.Face, text string, maxW int) string {
	if face == nil || text == "" {
		return text
	}
	if font.MeasureString(face, text).Ceil() <= maxW {
		return text
	}
	runes := []rune(text)
	for len(runes) > 1 {
		runes = runes[:len(runes)-1]
		cand := string(runes) + "..."
		if font.MeasureString(face, cand).Ceil() <= maxW {
			return cand
		}
	}
	return "..."
}

func drawTextLine(img *image.RGBA, face font.Face, text string, x, baselineY int, col color.RGBA) {
	if face == nil || text == "" {
		return
	}
	// Render with font.Drawer onto temp NRGBA and convert cleanly without premultiplied darkening
	d := &font.Drawer{
		Dst:  img,
		Src:  image.NewUniform(col),
		Face: face,
		Dot:  fixed.P(x, baselineY),
	}
	d.DrawString(text)
}

func RenderIntroCard(meta osuapi.ResolvedMetadata, regFontData, boldFontData []byte) *image.RGBA {
	return RenderIntroCardWithProfile(meta, osuapi.PlayerProfile{}, regFontData, boldFontData)
}

func RenderIntroCardWithProfile(meta osuapi.ResolvedMetadata, prof osuapi.PlayerProfile, regFontData, boldFontData []byte) *image.RGBA {
	const width = 860
	const height = 230
	img := image.NewRGBA(image.Rect(0, 0, width, height))

	drawRoundedBox(img, 4, 4, width-5, height-5, 18, color.RGBA{14, 17, 28, 228}, color.RGBA{110, 205, 255, 190}, 2)
	drawRoundedBox(img, 18, 22, 26, height-23, 4, color.RGBA{90, 215, 255, 255}, color.RGBA{}, 0)

	fTitle := newFace(boldFontData, 32)
	fArtist := newFace(regFontData, 22)
	fSub := newFace(regFontData, 20)
	fBadge := newFace(boldFontData, 20)
	if fTitle != nil {
		defer fTitle.Close()
	}
	if fArtist != nil {
		defer fArtist.Close()
	}
	if fSub != nil {
		defer fSub.Close()
	}
	if fBadge != nil {
		defer fBadge.Close()
	}

	padX := 46
	maxTextW := width - padX - 30
	title := truncateText(fTitle, meta.TitleUnicode, maxTextW)
	artist := truncateText(fArtist, meta.ArtistUnicode, maxTextW)
	diffLine := truncateText(fSub, fmt.Sprintf("[%s]  â€¢  Mapped by %s", meta.Version, meta.Creator), maxTextW)

	drawTextLine(img, fTitle, title, padX, 54, color.RGBA{255, 255, 255, 255})
	drawTextLine(img, fArtist, artist, padX, 92, color.RGBA{185, 205, 235, 255})
	drawTextLine(img, fSub, diffLine, padX, 126, color.RGBA{145, 165, 200, 255})

	curX := padX
	pillY := 154
	pillH := 44

	measureW := func(f font.Face, s string) int {
		if f == nil {
			return len(s) * 12
		}
		return font.MeasureString(f, s).Ceil()
	}

	starTxt := fmt.Sprintf("\u2605 %.2f", meta.StarRating)
	sw := measureW(fBadge, starTxt) + 28
	drawRoundedBox(img, curX, pillY, curX+sw, pillY+pillH, 10, color.RGBA{55, 45, 25, 210}, color.RGBA{255, 204, 70, 210}, 2)
	drawTextLine(img, fBadge, starTxt, curX+14, pillY+29, color.RGBA{255, 218, 100, 255})
	curX += sw + 12

	ppTxt := fmt.Sprintf("%.0f pp", meta.PPAchieved)
	pw := measureW(fBadge, ppTxt) + 28
	drawRoundedBox(img, curX, pillY, curX+pw, pillY+pillH, 10, color.RGBA{24, 48, 68, 210}, color.RGBA{90, 215, 255, 220}, 2)
	drawTextLine(img, fBadge, ppTxt, curX+14, pillY+29, color.RGBA{140, 235, 255, 255})
	curX += pw + 12

	badges := meta.ModBadges
	if len(badges) == 0 {
		badges = []string{"NM"}
	}
	for _, mod := range badges {
		mw := measureW(fBadge, mod) + 24
		if curX+mw > width-20 {
			break
		}
		bgC := color.RGBA{34, 38, 52, 210}
		bdC := color.RGBA{175, 185, 210, 170}
		txC := color.RGBA{225, 232, 245, 255}
		if mod == "DT" || mod == "NC" || mod == "HT" {
			bgC = color.RGBA{64, 30, 52, 210}
			bdC = color.RGBA{255, 125, 195, 220}
			txC = color.RGBA{255, 175, 220, 255}
		}
		drawRoundedBox(img, curX, pillY, curX+mw, pillY+pillH, 10, bgC, bdC, 2)
		drawTextLine(img, fBadge, mod, curX+12, pillY+29, txC)
		curX += mw + 8
	}

	if prof.Username != "" && (prof.GlobalRank > 0 || prof.CountryCode != "") {
		tagParts := prof.Username
		if prof.GlobalRank > 0 {
			tagParts += "  #" + osuapi.FormatWithCommas(prof.GlobalRank)
		}
		if prof.CountryCode != "" {
			tagParts += " [" + prof.CountryCode + "]"
		}
		maxAvail := width - 24 - curX - 8
		if maxAvail >= 160 {
			fSmall := newFace(regFontData, 17)
			if fSmall != nil {
				defer fSmall.Close()
				flagSpace := 0
				if prof.Flag != nil {
					flagSpace = 32
				}
				txt := truncateText(fSmall, tagParts, maxAvail-24-flagSpace)
				tw := measureW(fSmall, txt)
				pw := tw + 24 + flagSpace
				px0 := width - 22 - pw
				if px0 >= curX+8 {
					drawRoundedBox(img, px0, pillY, width-22, pillY+pillH, 10, color.RGBA{20, 26, 42, 220}, color.RGBA{95, 130, 185, 175}, 1)
					txStart := px0 + 12
					if prof.Flag != nil {
						drawRoundedFlag(img, prof.Flag, px0+10, pillY+13, 24, 16)
						txStart = px0 + 40
					}
					drawTextLine(img, fSmall, txt, txStart, pillY+28, color.RGBA{215, 235, 255, 245})
				}
			}
		}
	}

	return img
}

type GlyphUV struct {
	U0, V0, U1, V1 float32
	Advance        float32
	Width          float32
}

type GlyphAtlas struct {
	Image      *image.RGBA
	Glyphs     map[rune]GlyphUV
	LineHeight int
}

func BuildHUDGlyphAtlas(boldFontData []byte, fontSize int) *GlyphAtlas {
	chars := "0123456789.,%x+-pKPSMAXRU*: ELYTVFGBDINOCHZWQ/"
	runes := []rune(chars)
	cellW := fontSize
	cellH := int(float64(fontSize) * 1.45)
	totalW := cellW * len(runes)
	img := image.NewRGBA(image.Rect(0, 0, totalW, cellH))

	face := newFace(boldFontData, float64(fontSize))
	if face != nil {
		defer face.Close()
	}

	glyphs := make(map[rune]GlyphUV, len(runes))
	for i, ch := range runes {
		x0 := i * cellW
		s := string(ch)
		adv := float64(fontSize) * 0.55
		if face != nil {
			m := font.MeasureString(face, s)
			if ch == ' ' {
				m = font.MeasureString(face, "0")
			}
			adv = float64(m.Ceil())
			if ch != ' ' {
				baseline := int(float64(fontSize) * 1.05)
				drawTextLine(img, face, s, x0+6, baseline+2, color.RGBA{0, 0, 0, 170})
				drawTextLine(img, face, s, x0+4, baseline, color.RGBA{255, 255, 255, 255})
			}
		}
		gw := adv + 8
		if gw < 12 {
			gw = 12
		}
		if gw > float64(cellW-2) {
			gw = float64(cellW - 2)
		}
		u0 := float32(x0+2) / float32(totalW)
		u1 := float32(float64(x0+2)+gw) / float32(totalW)
		extra := 2.0
		if ch == '.' || ch == '%' {
			extra = 3.0
		}
		glyphs[ch] = GlyphUV{
			U0:      u0,
			V0:      0,
			U1:      u1,
			V1:      1,
			Advance: float32(adv + extra),
			Width:   float32(gw),
		}
	}

	_ = strings.TrimSpace
	return &GlyphAtlas{
		Image:      img,
		Glyphs:     glyphs,
		LineHeight: cellH,
	}
}

func EndingAnimationState(videoSec, startSec, duration float64) (bool, float64, float64, float64, float64) {
	if duration <= 0 || videoSec < startSec {
		return false, 0, 0, 0, 1
	}
	age := videoSec - startSec
	dimAlpha := math.Min(1.0, age/0.45) * 0.74
	p := math.Min(1.0, age/0.55)
	e := 1.0 - math.Pow(1.0-p, 5.0)
	cardAlpha := math.Min(1.0, p*1.8)
	slideY := (1.0 - e) * 48.0
	scale := 0.94 + 0.06*e
	return true, dimAlpha, cardAlpha, slideY, scale
}

func formatWithCommas(n int) string {
	s := fmt.Sprintf("%d", n)
	if len(s) <= 3 {
		return s
	}
	var out strings.Builder
	rem := len(s) % 3
	if rem > 0 {
		out.WriteString(s[:rem])
		if len(s) > rem {
			out.WriteByte(',')
		}
	}
	for i := rem; i < len(s); i += 3 {
		if i > rem {
			out.WriteByte(',')
		}
		out.WriteString(s[i : i+3])
	}
	return out.String()
}

func maniaGrade(acc float64, mods replay.Mods) (string, color.RGBA) {
	silver := (mods & (replay.ModHidden | replay.ModFlashlight | replay.ModFadeIn)) != 0
	if acc >= 99.999 {
		if silver {
			return "SS", color.RGBA{232, 240, 255, 255}
		}
		return "SS", color.RGBA{255, 215, 64, 255}
	}
	if acc >= 95.0 {
		if silver {
			return "S", color.RGBA{226, 236, 252, 255}
		}
		return "S", color.RGBA{255, 210, 60, 255}
	}
	if acc >= 90.0 {
		return "A", color.RGBA{74, 222, 128, 255}
	}
	if acc >= 80.0 {
		return "B", color.RGBA{56, 189, 248, 255}
	}
	if acc >= 70.0 {
		return "C", color.RGBA{192, 132, 252, 255}
	}
	return "D", color.RGBA{248, 113, 113, 255}
}

func drawAccuracyRing(img *image.RGBA, cx, cy, rOuter, rInner int, accFrac float64, col color.RGBA) {
	trackCol := color.RGBA{40, 48, 72, 220}
	accAngle := math.Max(0.0, math.Min(1.0, accFrac)) * 2.0 * math.Pi
	for y := cy - rOuter - 2; y <= cy+rOuter+2; y++ {
		if y < 0 || y >= img.Bounds().Dy() {
			continue
		}
		for x := cx - rOuter - 2; x <= cx+rOuter+2; x++ {
			if x < 0 || x >= img.Bounds().Dx() {
				continue
			}
			dx := float64(x - cx)
			dy := float64(y - cy)
			dist := math.Hypot(dx, dy)
			if dist < float64(rInner)-1.0 || dist > float64(rOuter)+1.0 {
				continue
			}
			// Anti-aliased ring edge coverage
			cov := 1.0
			if dist < float64(rInner) {
				cov = math.Max(0.0, 1.0-(float64(rInner)-dist))
			} else if dist > float64(rOuter) {
				cov = math.Max(0.0, 1.0-(dist-float64(rOuter)))
			}
			// Angle clockwise from top (-pi/2)
			ang := math.Atan2(dy, dx) + math.Pi*0.5
			if ang < 0 {
				ang += 2.0 * math.Pi
			}
			c := trackCol
			if ang <= accAngle {
				c = col
			}
			sa := (float64(c.A) / 255.0) * cov
			off := y*img.Stride + x*4
			da := float64(img.Pix[off+3]) / 255.0
			oa := sa + da*(1-sa)
			if oa > 0 {
				img.Pix[off+0] = uint8((float64(c.R)*sa + float64(img.Pix[off+0])*da*(1-sa)) / oa)
				img.Pix[off+1] = uint8((float64(c.G)*sa + float64(img.Pix[off+1])*da*(1-sa)) / oa)
				img.Pix[off+2] = uint8((float64(c.B)*sa + float64(img.Pix[off+2])*da*(1-sa)) / oa)
				img.Pix[off+3] = uint8(oa * 255.0)
			}
		}
	}
}

func RenderEndingCard(meta osuapi.ResolvedMetadata, rep *replay.Replay, regFontData, boldFontData []byte) *image.RGBA {
	const w, h = 680, 820
	img := image.NewRGBA(image.Rect(0, 0, w, h))

	// Main osu!lazer Results Panel card
	drawRoundedBox(img, 0, 0, w-1, h-1, 22, color.RGBA{18, 22, 34, 242}, color.RGBA{72, 160, 240, 165}, 2)
	drawRoundedBox(img, 0, 0, w-1, 8, 4, color.RGBA{56, 189, 248, 255}, color.RGBA{}, 0)

	fTitle := newFace(boldFontData, 28)
	fArtist := newFace(regFontData, 19)
	fSub := newFace(boldFontData, 17)
	fGrade := newFace(boldFontData, 68)
	fScore := newFace(boldFontData, 46)
	fStatLbl := newFace(boldFontData, 13)
	fStatVal := newFace(boldFontData, 24)
	fJudgeVal := newFace(boldFontData, 22)

	drawCentered := func(face font.Face, text string, cx, baseY int, col color.RGBA) {
		if face == nil || text == "" {
			return
		}
		tw := font.MeasureString(face, text).Ceil()
		drawTextLine(img, face, text, cx-tw/2, baseY, col)
	}

	// Header row: Player Name (left) + Mods & SR pills (right)
	player := rep.PlayerName
	if player == "" {
		player = "Player"
	}
	drawTextLine(img, fSub, truncateText(fSub, player, 320), 28, 44, color.RGBA{236, 244, 255, 255})
	modsLabel := "NM"
	if len(meta.ModBadges) > 0 {
		modsLabel = strings.Join(meta.ModBadges, "")
	}
	srText := fmt.Sprintf("\u2605 %.2f  \u2022  %s", meta.StarRating, modsLabel)
	if fSub != nil {
		tw := font.MeasureString(fSub, srText).Ceil()
		drawRoundedBox(img, w-tw-48, 18, w-24, 52, 10, color.RGBA{30, 40, 62, 235}, color.RGBA{56, 189, 248, 120}, 1)
		drawTextLine(img, fSub, srText, w-tw-36, 41, color.RGBA{130, 220, 255, 255})
	}

	// Beatmap Title, Artist, Diff & Mapper
	drawCentered(fTitle, truncateText(fTitle, meta.TitleUnicode, w-56), w/2, 98, color.RGBA{255, 255, 255, 255})
	drawCentered(fArtist, truncateText(fArtist, meta.ArtistUnicode, w-56), w/2, 128, color.RGBA{176, 192, 220, 255})
	diffLine := fmt.Sprintf("[%s]  â€¢  mapped by %s", meta.Version, meta.Creator)
	drawCentered(fSub, truncateText(fSub, diffLine, w-56), w/2, 158, color.RGBA{96, 195, 255, 255})

	// Accuracy Ring + Rank Grade Badge (osu!lazer AccuracyCircle + RankBadge)
	totHits := float64(rep.CountGeki + rep.Count300 + rep.CountKatu + rep.Count100 + rep.Count50 + rep.CountMiss)
	acc := 100.0
	if totHits > 0 {
		acc = (300.0*float64(rep.CountGeki+rep.Count300) + 200.0*float64(rep.CountKatu) + 100.0*float64(rep.Count100) + 50.0*float64(rep.Count50)) / (300.0 * totHits) * 100.0
	}
	grade, gradeCol := maniaGrade(acc, rep.Mods)
	ringCX, ringCY := w/2, 290
	drawAccuracyRing(img, ringCX, ringCY, 98, 82, acc/100.0, gradeCol)
	drawCentered(fGrade, grade, ringCX, ringCY+24, gradeCol)

	// Total Score
	scoreStr := formatWithCommas(int(rep.TotalScore))
	drawCentered(fScore, scoreStr, w/2, 452, color.RGBA{255, 255, 255, 255})

	// Top Statistics Row (Accuracy / Max Combo / Performance)
	drawRoundedBox(img, 28, 480, w-28, 566, 14, color.RGBA{26, 32, 48, 225}, color.RGBA{56, 72, 104, 150}, 1)
	colW3 := (w - 56) / 3
	topStats := [3]struct {
		lbl string
		val string
		col color.RGBA
	}{
		{"ACCURACY", fmt.Sprintf("%.2f%%", acc), color.RGBA{130, 232, 255, 255}},
		{"MAX COMBO", fmt.Sprintf("%dx", rep.MaxCombo), color.RGBA{255, 220, 100, 255}},
		{"PERFORMANCE", fmt.Sprintf("%dpp", int(math.Round(meta.PPAchieved))), color.RGBA{178, 148, 255, 255}},
	}
	for i, s := range topStats {
		cx := 28 + colW3*i + colW3/2
		drawCentered(fStatLbl, s.lbl, cx, 508, color.RGBA{148, 166, 196, 255})
		drawCentered(fStatVal, s.val, cx, 546, s.col)
	}

	// Bottom Statistics Grid (2x3 osu!mania judgements)
	judges := [6]struct {
		lbl string
		val int
		col color.RGBA
	}{
		{"MAX", int(rep.CountGeki), color.RGBA{140, 240, 255, 255}},
		{"300", int(rep.Count300), color.RGBA{255, 220, 90, 255}},
		{"200", int(rep.CountKatu), color.RGBA{108, 235, 140, 255}},
		{"100", int(rep.Count100), color.RGBA{102, 174, 255, 255}},
		{"50", int(rep.Count50), color.RGBA{214, 140, 255, 255}},
		{"MISS", int(rep.CountMiss), color.RGBA{255, 88, 98, 255}},
	}
	cellW := (w - 56 - 20) / 3
	cellH := 90
	for i, j := range judges {
		row := i / 3
		col := i % 3
		x0 := 28 + col*(cellW+10)
		y0 := 588 + row*(cellH+12)
		drawRoundedBox(img, x0, y0, x0+cellW, y0+cellH, 12, color.RGBA{24, 30, 45, 225}, color.RGBA{j.col.R, j.col.G, j.col.B, 110}, 1)
		drawRoundedBox(img, x0+14, y0+10, x0+cellW-14, y0+14, 2, j.col, color.RGBA{}, 0)
		drawCentered(fStatLbl, j.lbl, x0+cellW/2, y0+38, j.col)
		drawCentered(fJudgeVal, fmt.Sprintf("%d", j.val), x0+cellW/2, y0+72, color.RGBA{242, 247, 255, 255})
	}

	return img
}

func RenderProgressRingDisc(size int) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	cx := float64(size) * 0.5
	cy := float64(size) * 0.5
	rOuter := float64(size)*0.5 - 2.0
	rInner := rOuter - float64(size)*0.065
	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			dx := float64(x) + 0.5 - cx
			dy := float64(y) + 0.5 - cy
			d := math.Hypot(dx, dy)
			if d > rOuter+1.0 {
				continue
			}
			// Translucent dark disc
			var r, g, b, a float64
			if d <= rOuter {
				cov := math.Min(1.0, rOuter-d+0.5)
				r, g, b, a = 10, 14, 24, 155*cov
			}
			// Subtle ring track
			if d >= rInner-1.0 && d <= rOuter+1.0 {
				tcov := 1.0
				if d < rInner {
					tcov = math.Max(0.0, 1.0-(rInner-d))
				} else if d > rOuter {
					tcov = math.Max(0.0, 1.0-(d-rOuter))
				}
				sa := 0.22 * tcov
				da := a / 255.0
				oa := sa + da*(1.0-sa)
				if oa > 0 {
					r = (255*sa + r*da*(1.0-sa)) / oa
					g = (255*sa + g*da*(1.0-sa)) / oa
					b = (255*sa + b*da*(1.0-sa)) / oa
					a = oa * 255.0
				}
			}
			if a > 0 {
				off := y*img.Stride + x*4
				img.Pix[off+0] = uint8(math.Min(255, r))
				img.Pix[off+1] = uint8(math.Min(255, g))
				img.Pix[off+2] = uint8(math.Min(255, b))
				img.Pix[off+3] = uint8(math.Min(255, a))
			}
		}
	}
	return img
}

func RenderTopLeftHeader(meta osuapi.ResolvedMetadata, regFontData, boldFontData []byte) *image.RGBA {
	const w, h = 500, 114
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	fTitle := newFace(boldFontData, 32)
	fArtist := newFace(regFontData, 16)
	fPill := newFace(boldFontData, 13)

	// Drop shadow helper
	drawShadowText := func(face font.Face, text string, x, baseY int, col color.RGBA) {
		drawTextLine(img, face, text, x+2, baseY+2, color.RGBA{0, 0, 0, 185})
		drawTextLine(img, face, text, x, baseY, col)
	}

	title := truncateText(fTitle, meta.TitleUnicode, w-12)
	artistLine := truncateText(fArtist, fmt.Sprintf("%s  mapped by %s", meta.ArtistUnicode, meta.Creator), w-12)
	drawShadowText(fTitle, title, 4, 34, color.RGBA{255, 255, 255, 255})
	drawShadowText(fArtist, artistLine, 4, 60, color.RGBA{210, 224, 244, 240})

	measureW := func(f font.Face, s string) int {
		if f == nil {
			return len(s) * 8
		}
		return font.MeasureString(f, s).Ceil()
	}

	cx := 4
	py := 72
	ph := 26
	diffTxt := truncateText(fPill, meta.Version, 220)
	dw := measureW(fPill, diffTxt) + 22
	drawRoundedBox(img, cx, py, cx+dw, py+ph, 13, color.RGBA{18, 24, 38, 210}, color.RGBA{255, 255, 255, 78}, 1)
	drawTextLine(img, fPill, diffTxt, cx+11, py+18, color.RGBA{240, 246, 255, 255})
	cx += dw + 8

	srTxt := fmt.Sprintf("\u2605 %.2f", meta.StarRating)
	sw := measureW(fPill, srTxt) + 20
	drawRoundedBox(img, cx, py, cx+sw, py+ph, 13, color.RGBA{56, 46, 18, 215}, color.RGBA{255, 208, 80, 180}, 1)
	drawTextLine(img, fPill, srTxt, cx+10, py+18, color.RGBA{255, 224, 118, 255})
	cx += sw + 8

	mods := meta.ModBadges
	if len(mods) == 0 {
		mods = []string{"NM"}
	}
	for _, m := range mods {
		mw := measureW(fPill, m) + 18
		if cx+mw > w-4 {
			break
		}
		drawRoundedBox(img, cx, py, cx+mw, py+ph, 13, color.RGBA{32, 42, 66, 215}, color.RGBA{120, 200, 255, 175}, 1)
		drawTextLine(img, fPill, m, cx+9, py+18, color.RGBA{180, 228, 255, 255})
		cx += mw + 6
	}
	return img
}

func RenderPlayerTag(playerName string, boldFontData []byte) *image.RGBA {
	const w, h = 420, 34
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	if playerName == "" {
		playerName = "Player"
	}
	f := newFace(boldFontData, 21)
	txt := truncateText(f, playerName, w-12)
	tw := 0
	if f != nil {
		tw = font.MeasureString(f, txt).Ceil()
	}
	x := w - tw - 4
	if x < 0 {
		x = 0
	}
	drawTextLine(img, f, txt, x+2, 26, color.RGBA{0, 0, 0, 180})
	drawTextLine(img, f, txt, x, 24, color.RGBA{242, 246, 255, 245})
	return img
}

// RenderFastGraphSprites renders 2x supersampled played & unplayed polygon+stroke strain graphs
// modeled directly on FastGraph (MIN_BREAK_MS=2000 interpolation, MAX_GRAPH_POINTS=300).
func RenderFastGraphSprites(sectionStrains []float64, w, h int, accent color.RGBA) (*image.RGBA, *image.RGBA) {
	const ss = 2
	sw, sh := w*ss, h*ss
	const padX = 6.0
	const padTop = 8.0
	const padBot = 6.0
	plotW := float64(w) - padX*2
	plotH := float64(h) - padTop - padBot
	bottomY := float64(h) - padBot

	nRaw := len(sectionStrains)
	if nRaw < 2 {
		return image.NewRGBA(image.Rect(0, 0, w, h)), image.NewRGBA(image.Rect(0, 0, w, h))
	}

	// Copy & crop leading/trailing zeros
	d := make([]float64, nRaw)
	copy(d, sectionStrains)
	firstNZ, lastNZ := -1, -1
	for i, v := range d {
		if v > 0 {
			if firstNZ < 0 {
				firstNZ = i
			}
			lastNZ = i
		}
	}
	if firstNZ < 0 {
		firstNZ, lastNZ = 0, nRaw-1
	}
	cs := firstNZ - 1
	if cs < 0 {
		cs = 0
	}
	ce := lastNZ + 2
	if ce > nRaw {
		ce = nRaw
	}
	d = d[cs:ce]
	if len(d) < 2 {
		return image.NewRGBA(image.Rect(0, 0, w, h)), image.NewRGBA(image.Rect(0, 0, w, h))
	}

	// Interpolate through breaks < 2000ms (5 sections * 400ms)
	for i := 0; i < len(d); {
		if d[i] > 0 {
			i++
			continue
		}
		gs := i
		for i < len(d) && d[i] == 0 {
			i++
		}
		ge := i
		if (ge-gs)*400 < 2000 && gs > 0 && ge < len(d) {
			v0, v1 := d[gs-1], d[ge]
			span := float64(ge - gs + 1)
			for k := gs; k < ge; k++ {
				t := float64(k-gs+1) / span
				d[k] = v0 + (v1-v0)*t
			}
		}
	}

	dMax := 1.0
	for _, v := range d {
		if v > dMax {
			dMax = v
		}
	}

	// Cap to MAX_GRAPH_POINTS = 300 while keeping shape
	const maxPts = 300
	n := len(d)
	var ptsX, ptsY []float64
	if n > maxPts {
		ptsX = make([]float64, maxPts)
		ptsY = make([]float64, maxPts)
		for i := 0; i < maxPts; i++ {
			idx := int(math.Round(float64(i) * float64(n-1) / float64(maxPts-1)))
			ptsX[i] = (padX + float64(idx)/float64(n-1)*plotW) * ss
			ptsY[i] = (float64(h) - padBot - (d[idx]/dMax)*plotH) * ss
		}
	} else {
		ptsX = make([]float64, n)
		ptsY = make([]float64, n)
		for i := 0; i < n; i++ {
			ptsX[i] = (padX + float64(i)/float64(n-1)*plotW) * ss
			ptsY[i] = (float64(h) - padBot - (d[i]/dMax)*plotH) * ss
		}
	}

	// Sample curve height at each supersampled x coordinate
	yAt := make([]float64, sw)
	for x := 0; x < sw; x++ {
		yAt[x] = float64(sh) + 10
	}
	for i := 0; i < len(ptsX)-1; i++ {
		x0, y0 := ptsX[i], ptsY[i]
		x1, y1 := ptsX[i+1], ptsY[i+1]
		ix0 := int(math.Floor(x0))
		ix1 := int(math.Ceil(x1))
		if ix0 < 0 {
			ix0 = 0
		}
		if ix1 >= sw {
			ix1 = sw - 1
		}
		dx := x1 - x0
		for x := ix0; x <= ix1; x++ {
			t := 0.0
			if dx > 1e-6 {
				t = math.Max(0.0, math.Min(1.0, (float64(x)-x0)/dx))
			}
			y := y0 + (y1-y0)*t
			if y < yAt[x] {
				yAt[x] = y
			}
		}
	}

	makeLayer := func(fill, stroke color.RGBA) *image.RGBA {
		hi := image.NewRGBA(image.Rect(0, 0, sw, sh))
		botS := (bottomY + 1.0) * ss
		for x := 0; x < sw; x++ {
			yv := yAt[x]
			if yv > botS {
				continue
			}
			yStart := int(math.Floor(yv))
			if yStart < 0 {
				yStart = 0
			}
			yEnd := int(math.Min(float64(sh-1), math.Ceil(botS)))
			for y := yStart; y <= yEnd; y++ {
				off := y*hi.Stride + x*4
				hi.Pix[off+0] = fill.R
				hi.Pix[off+1] = fill.G
				hi.Pix[off+2] = fill.B
				hi.Pix[off+3] = fill.A
			}
		}
		// Thick anti-aliased top stroke (radius ~2.5 at 2x = 5px width)
		const rad = 2.5
		for i := 0; i < len(ptsX)-1; i++ {
			x0, y0 := ptsX[i], ptsY[i]
			x1, y1 := ptsX[i+1], ptsY[i+1]
			minX := int(math.Max(0, math.Floor(math.Min(x0, x1)-rad-1)))
			maxX := int(math.Min(float64(sw-1), math.Ceil(math.Max(x0, x1)+rad+1)))
			minY := int(math.Max(0, math.Floor(math.Min(y0, y1)-rad-1)))
			maxY := int(math.Min(float64(sh-1), math.Ceil(math.Max(y0, y1)+rad+1)))
			vx, vy := x1-x0, y1-y0
			vlen2 := vx*vx + vy*vy
			for y := minY; y <= maxY; y++ {
				for x := minX; x <= maxX; x++ {
					px, py := float64(x)+0.5, float64(y)+0.5
					t := 0.0
					if vlen2 > 1e-6 {
						t = math.Max(0.0, math.Min(1.0, ((px-x0)*vx+(py-y0)*vy)/vlen2))
					}
					dist := math.Hypot(px-(x0+t*vx), py-(y0+t*vy))
					if dist <= rad+0.5 {
						cov := math.Min(1.0, math.Max(0.0, rad+0.5-dist))
						sa := (float64(stroke.A) / 255.0) * cov
						off := y*hi.Stride + x*4
						da := float64(hi.Pix[off+3]) / 255.0
						oa := sa + da*(1.0-sa)
						if oa > 0 {
							hi.Pix[off+0] = uint8((float64(stroke.R)*sa + float64(hi.Pix[off+0])*da*(1.0-sa)) / oa)
							hi.Pix[off+1] = uint8((float64(stroke.G)*sa + float64(hi.Pix[off+1])*da*(1.0-sa)) / oa)
							hi.Pix[off+2] = uint8((float64(stroke.B)*sa + float64(hi.Pix[off+2])*da*(1.0-sa)) / oa)
							hi.Pix[off+3] = uint8(oa * 255.0)
						}
					}
				}
			}
		}
		// 2x box downsample to w x h
		out := image.NewRGBA(image.Rect(0, 0, w, h))
		for y := 0; y < h; y++ {
			for x := 0; x < w; x++ {
				var sr, sg, sb, sa float64
				for dy := 0; dy < 2; dy++ {
					for dx := 0; dx < 2; dx++ {
						off := (y*2+dy)*hi.Stride + (x*2+dx)*4
						a := float64(hi.Pix[off+3]) / 255.0
						sr += float64(hi.Pix[off+0]) * a
						sg += float64(hi.Pix[off+1]) * a
						sb += float64(hi.Pix[off+2]) * a
						sa += a
					}
				}
				if sa > 1e-6 {
					o := y*out.Stride + x*4
					out.Pix[o+0] = uint8(math.Min(255, sr/sa))
					out.Pix[o+1] = uint8(math.Min(255, sg/sa))
					out.Pix[o+2] = uint8(math.Min(255, sb/sa))
					out.Pix[o+3] = uint8(math.Min(255, (sa/4.0)*255.0))
				}
			}
		}
		return out
	}

	playedFill := color.RGBA{uint8(float64(accent.R) * 0.52), uint8(float64(accent.G) * 0.52), uint8(float64(accent.B) * 0.52), 195}
	playedStroke := color.RGBA{accent.R, accent.G, accent.B, 245}
	unplayedFill := color.RGBA{24, 29, 42, 165}
	unplayedStroke := color.RGBA{88, 102, 130, 210}
	return makeLayer(playedFill, playedStroke), makeLayer(unplayedFill, unplayedStroke)
}
