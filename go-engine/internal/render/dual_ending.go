package render

import (
	"fmt"
	"image"
	"image/color"
	"image/draw"
	_ "image/jpeg"
	_ "image/png"
	"math"
	"os"
	"path/filepath"
	"sort"
	"strings"

	xdraw "golang.org/x/image/draw"
	"golang.org/x/image/font"
	"golang.org/x/image/font/opentype"
	"golang.org/x/image/math/fixed"

	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/osuapi"
	"mavier/go-engine/internal/replay"
	"mavier/go-engine/internal/simulation"
)

const (
	deW = 1920
	deH = 1080
)

type PlayerEndStats struct {
	Name      string
	Initials  string
	Date      string
	Score     int
	Acc       float64
	MaxCombo  int
	PP        int
	UR        float64
	Grade     string
	GradeCol  color.RGBA
	Counts    [6]int // MA, PR, GR, GD, BD, MS
	Early     int
	Late      int
	Ratio     float64
	ModsLabel string
	Profile   osuapi.PlayerProfile
}

type DualEndingData struct {
	MapTitle   string
	MapArtist  string
	MapVersion string
	MapCreator string
	Keys       int
	SR         float64
	HP         float64
	OD         float64
	BPM        int
	LengthStr  string
	ScoreMode  string
	Strains    []float64
	Cover      image.Image
	P1         PlayerEndStats
	P2         PlayerEndStats
}

func loadRawBeatmapCover(bm *beatmap.Beatmap) image.Image {
	if bm == nil || bm.BackgroundFile == "" || bm.Directory == "" {
		return nil
	}
	p := filepath.Join(bm.Directory, bm.BackgroundFile)
	f, err := os.Open(p)
	if err != nil {
		return nil
	}
	defer f.Close()
	img, _, err := image.Decode(f)
	if err != nil {
		return nil
	}
	return img
}

func computeFullUR(sim *simulation.SimTimeline, endTimeMs float64) float64 {
	if sim == nil {
		return 0.0
	}
	evs := sim.RecentHitEvents(endTimeMs+5000.0, 1e12, 1000000)
	var sum, sumSq float64
	cnt := 0
	for _, ev := range evs {
		if ev.Judgement == "0" {
			continue
		}
		sum += ev.ErrorMs
		sumSq += ev.ErrorMs * ev.ErrorMs
		cnt++
	}
	if cnt < 2 {
		return 0.0
	}
	mean := sum / float64(cnt)
	return 10.0 * math.Sqrt(math.Max(0.0, sumSq/float64(cnt)-mean*mean))
}

func buildPlayerEndStats(rep *replay.Replay, meta osuapi.ResolvedMetadata, prof osuapi.PlayerProfile, sim *simulation.SimTimeline, endTimeMs float64) PlayerEndStats {
	name := strings.TrimSpace(rep.PlayerName)
	if name == "" {
		name = "Player"
	}
	rs := []rune(name)
	initLbl := "P"
	if len(rs) >= 2 {
		initLbl = strings.ToUpper(string(rs[:2]))
	} else if len(rs) == 1 {
		initLbl = strings.ToUpper(string(rs[:1]))
	}

	totOsr := int(rep.CountGeki + rep.Count300 + rep.CountKatu + rep.Count100 + rep.Count50 + rep.CountMiss)
	var counts [6]int
	score := int(rep.TotalScore)
	maxCombo := int(rep.MaxCombo)
	var acc float64
	if totOsr > 0 {
		counts = [6]int{int(rep.CountGeki), int(rep.Count300), int(rep.CountKatu), int(rep.Count100), int(rep.Count50), int(rep.CountMiss)}
		acc = 100.0 * float64(300*(counts[0]+counts[1])+200*counts[2]+100*counts[3]+50*counts[4]) / float64(300*totOsr)
	} else if sim != nil {
		ext, _ := sim.ExtendedStatsAt(endTimeMs + 5000.0)
		counts = ext
		score = sim.FinalScore
		acc = sim.FinalAcc
		maxCombo = sim.MaxComboAt(endTimeMs + 5000.0)
	} else {
		acc = 100.0
	}

	early, late := 0, 0
	if sim != nil {
		early, late = sim.EarlyLateAt(endTimeMs + 5000.0)
	}
	ur := computeFullUR(sim, endTimeMs)
	ratio := 0.0
	if counts[1] > 0 {
		ratio = float64(counts[0]) / float64(counts[1])
	} else if counts[0] > 0 {
		ratio = 99.99
	}

	grade, gradeCol := maniaGrade(acc, rep.Mods)
	dateStr := rep.DateString()
	if dateStr == "" {
		dateStr = "Recorded"
	}
	badges := meta.ModBadges
	modsLbl := "NM"
	if len(badges) > 0 {
		modsLbl = strings.Join(badges, "")
	}

	return PlayerEndStats{
		Name:      name,
		Initials:  initLbl,
		Date:      dateStr,
		Score:     score,
		Acc:       acc,
		MaxCombo:  maxCombo,
		PP:        int(math.Round(meta.PPAchieved)),
		UR:        ur,
		Grade:     grade,
		GradeCol:  gradeCol,
		Counts:    counts,
		Early:     early,
		Late:      late,
		Ratio:     ratio,
		ModsLabel: modsLbl,
		Profile:   prof,
	}
}

func BuildDualEndingData(
	bm *beatmap.Beatmap,
	rep1, rep2 *replay.Replay,
	meta1, meta2 osuapi.ResolvedMetadata,
	prof1, prof2 osuapi.PlayerProfile,
	sim1, sim2 *simulation.SimTimeline,
	strains []float64,
) DualEndingData {
	bpm := 0.0
	for _, tp := range bm.TimingPoints {
		if tp.Uninherited && tp.BeatLength > 0 {
			b := 60000.0 / tp.BeatLength
			if b > bpm {
				bpm = b
			}
		}
	}
	lenSec := int(math.Max(0, (bm.LastObjectTime-bm.FirstObjectTime)/1000.0))
	sm := "ScoreV1"
	if sim1 != nil {
		switch sim1.ScoreMode {
		case "v2":
			sm = "ScoreV2"
		case "lazer":
			sm = "Lazer"
		}
	}
	endMs := bm.LastObjectTime + 2500.0
	return DualEndingData{
		MapTitle:   meta1.TitleUnicode,
		MapArtist:  meta1.ArtistUnicode,
		MapVersion: meta1.Version,
		MapCreator: meta1.Creator,
		Keys:       bm.KeyCount,
		SR:         meta1.StarRating,
		HP:         bm.HPDrain,
		OD:         bm.OverallDifficulty,
		BPM:        int(math.Round(bpm)),
		LengthStr:  fmt.Sprintf("%d:%02d", lenSec/60, lenSec%60),
		ScoreMode:  sm,
		Strains:    strains,
		Cover:      loadRawBeatmapCover(bm),
		P1:         buildPlayerEndStats(rep1, meta1, prof1, sim1, endMs),
		P2:         buildPlayerEndStats(rep2, meta2, prof2, sim2, endMs),
	}
}

// ---------- Drawing Canvas & Shared Vector Primitives ----------

type dePt struct{ X, Y float64 }

type deCanvas struct {
	img   *image.RGBA
	reg   *opentype.Font
	bold  *opentype.Font
	faces map[int]font.Face
}

func newDECanvas(regData, boldData []byte) *deCanvas {
	reg, _ := opentype.Parse(regData)
	bold, _ := opentype.Parse(boldData)
	if bold == nil {
		bold = reg
	}
	if reg == nil {
		reg = bold
	}
	return &deCanvas{
		img:   image.NewRGBA(image.Rect(0, 0, deW, deH)),
		reg:   reg,
		bold:  bold,
		faces: make(map[int]font.Face),
	}
}

func (c *deCanvas) close() {
	for _, f := range c.faces {
		f.Close()
	}
}

func (c *deCanvas) face(size int, isBold bool) font.Face {
	key := size * 2
	if isBold {
		key++
	}
	if f, ok := c.faces[key]; ok {
		return f
	}
	src := c.reg
	if isBold {
		src = c.bold
	}
	if src == nil {
		return nil
	}
	f, err := opentype.NewFace(src, &opentype.FaceOptions{Size: float64(size), DPI: 72, Hinting: font.HintingFull})
	if err != nil {
		return nil
	}
	c.faces[key] = f
	return f
}

func blendPixel(pix []byte, off int, c color.RGBA, cov float64) {
	sa := (float64(c.A) / 255.0) * cov
	if sa <= 0.001 {
		return
	}
	da := float64(pix[off+3]) / 255.0
	if da <= 0.001 {
		pix[off+0] = c.R
		pix[off+1] = c.G
		pix[off+2] = c.B
		pix[off+3] = uint8(math.Round(255.0 * sa))
		return
	}
	oa := sa + da*(1.0-sa)
	if oa > 0 {
		pix[off+0] = uint8(math.Min(255, (float64(c.R)*sa+float64(pix[off+0])*da*(1.0-sa))/oa))
		pix[off+1] = uint8(math.Min(255, (float64(c.G)*sa+float64(pix[off+1])*da*(1.0-sa))/oa))
		pix[off+2] = uint8(math.Min(255, (float64(c.B)*sa+float64(pix[off+2])*da*(1.0-sa))/oa))
		pix[off+3] = uint8(math.Min(255, oa*255.0))
	}
}

func (c *deCanvas) rect(x0, y0, x1, y1 int, col color.RGBA) {
	if x0 < 0 {
		x0 = 0
	}
	if y0 < 0 {
		y0 = 0
	}
	if x1 >= deW {
		x1 = deW - 1
	}
	if y1 >= deH {
		y1 = deH - 1
	}
	for y := y0; y <= y1; y++ {
		rowOff := y * c.img.Stride
		for x := x0; x <= x1; x++ {
			blendPixel(c.img.Pix, rowOff+x*4, col, 1.0)
		}
	}
}

func (c *deCanvas) glow(cx, cy, rad int, col color.RGBA) {
	x0, x1 := maxInt(0, cx-rad), minInt(deW-1, cx+rad)
	y0, y1 := maxInt(0, cy-rad), minInt(deH-1, cy+rad)
	rf := float64(rad)
	for y := y0; y <= y1; y++ {
		dy := float64(y - cy)
		rowOff := y * c.img.Stride
		for x := x0; x <= x1; x++ {
			dx := float64(x - cx)
			d := math.Hypot(dx, dy)
			if d >= rf {
				continue
			}
			f := 1.0 - d/rf
			blendPixel(c.img.Pix, rowOff+x*4, col, f*f)
		}
	}
}

func (c *deCanvas) roundBox(x0, y0, x1, y1, radius int, fill, border color.RGBA, borderW int) {
	if radius > (x1-x0)/2 {
		radius = (x1 - x0) / 2
	}
	if radius > (y1-y0)/2 {
		radius = (y1 - y0) / 2
	}
	xs, xe := maxInt(0, x0), minInt(deW-1, x1)
	ys, ye := maxInt(0, y0), minInt(deH-1, y1)
	for y := ys; y <= ye; y++ {
		rowOff := y * c.img.Stride
		dy := 0
		if y < y0+radius {
			dy = (y0 + radius) - y
		} else if y > y1-radius {
			dy = y - (y1 - radius)
		}
		for x := xs; x <= xe; x++ {
			dx := 0
			if x < x0+radius {
				dx = (x0 + radius) - x
			} else if x > x1-radius {
				dx = x - (x1 - radius)
			}
			dist := math.Hypot(float64(dx), float64(dy))
			if dx > 0 && dy > 0 && dist > float64(radius)+0.5 {
				continue
			}
			cov := 1.0
			if dx > 0 && dy > 0 {
				cov = math.Max(0, math.Min(1, float64(radius)+0.5-dist))
			}
			isBorder := false
			if borderW > 0 && border.A > 0 {
				if x < x0+borderW || x > x1-borderW || y < y0+borderW || y > y1-borderW {
					isBorder = true
				} else if dx > 0 && dy > 0 && dist > float64(radius-borderW) {
					isBorder = true
				}
			}
			if isBorder {
				blendPixel(c.img.Pix, rowOff+x*4, border, cov)
			} else if fill.A > 0 {
				blendPixel(c.img.Pix, rowOff+x*4, fill, cov)
			}
		}
	}
}

func (c *deCanvas) polyFill(pts []dePt, fill color.RGBA) {
	if len(pts) < 3 || fill.A == 0 {
		return
	}
	minY, maxY := float64(deH), 0.0
	for _, p := range pts {
		if p.Y < minY {
			minY = p.Y
		}
		if p.Y > maxY {
			maxY = p.Y
		}
	}
	ys := maxInt(0, int(math.Floor(minY)))
	ye := minInt(deH-1, int(math.Ceil(maxY)))
	n := len(pts)
	xs := make([]float64, 0, n)
	for y := ys; y <= ye; y++ {
		yf := float64(y) + 0.5
		xs = xs[:0]
		for i := 0; i < n; i++ {
			a, b := pts[i], pts[(i+1)%n]
			if (a.Y <= yf && b.Y > yf) || (b.Y <= yf && a.Y > yf) {
				t := (yf - a.Y) / (b.Y - a.Y)
				xs = append(xs, a.X+t*(b.X-a.X))
			}
		}
		sort.Float64s(xs)
		rowOff := y * c.img.Stride
		for i := 0; i+1 < len(xs); i += 2 {
			x0 := maxInt(0, int(math.Floor(xs[i])))
			x1 := minInt(deW-1, int(math.Ceil(xs[i+1])))
			for x := x0; x <= x1; x++ {
				blendPixel(c.img.Pix, rowOff+x*4, fill, 1.0)
			}
		}
	}
}

func (c *deCanvas) lineAA(x0, y0, x1, y1 float64, col color.RGBA, width float64) {
	if col.A == 0 {
		return
	}
	rad := width * 0.5
	vx, vy := x1-x0, y1-y0
	vl2 := vx*vx + vy*vy
	xs := maxInt(0, int(math.Floor(math.Min(x0, x1)-rad-1)))
	xe := minInt(deW-1, int(math.Ceil(math.Max(x0, x1)+rad+1)))
	ys := maxInt(0, int(math.Floor(math.Min(y0, y1)-rad-1)))
	ye := minInt(deH-1, int(math.Ceil(math.Max(y0, y1)+rad+1)))
	for y := ys; y <= ye; y++ {
		rowOff := y * c.img.Stride
		py := float64(y) + 0.5
		for x := xs; x <= xe; x++ {
			px := float64(x) + 0.5
			t := 0.0
			if vl2 > 1e-6 {
				t = ((px-x0)*vx + (py-y0)*vy) / vl2
				if t < 0 {
					t = 0
				} else if t > 1 {
					t = 1
				}
			}
			d := math.Hypot(px-(x0+t*vx), py-(y0+t*vy))
			if d <= rad+0.6 {
				cov := math.Max(0, math.Min(1, rad+0.6-d))
				blendPixel(c.img.Pix, rowOff+x*4, col, cov)
			}
		}
	}
}

func (c *deCanvas) polyOutline(pts []dePt, col color.RGBA, width float64) {
	for i := 0; i < len(pts); i++ {
		a, b := pts[i], pts[(i+1)%len(pts)]
		c.lineAA(a.X, a.Y, b.X, b.Y, col, width)
	}
}

func (c *deCanvas) ellipse(cx, cy, r int, fill, border color.RGBA, borderW int) {
	xs, xe := maxInt(0, cx-r-2), minInt(deW-1, cx+r+2)
	ys, ye := maxInt(0, cy-r-2), minInt(deH-1, cy+r+2)
	rf := float64(r)
	rIn := rf - float64(borderW)
	for y := ys; y <= ye; y++ {
		rowOff := y * c.img.Stride
		dy := float64(y) + 0.5 - float64(cy)
		for x := xs; x <= xe; x++ {
			dx := float64(x) + 0.5 - float64(cx)
			d := math.Hypot(dx, dy)
			if d > rf+0.6 {
				continue
			}
			cov := math.Max(0, math.Min(1, rf+0.6-d))
			if borderW > 0 && border.A > 0 && d >= rIn {
				blendPixel(c.img.Pix, rowOff+x*4, border, cov)
			} else if fill.A > 0 {
				blendPixel(c.img.Pix, rowOff+x*4, fill, cov)
			}
		}
	}
}

func (c *deCanvas) circleRingStroke(cx, cy, r int, width float64, col color.RGBA) {
	rOut, rIn := float64(r)+width*0.5, float64(r)-width*0.5
	xs, xe := maxInt(0, int(float64(cx)-rOut-2)), minInt(deW-1, int(float64(cx)+rOut+2))
	ys, ye := maxInt(0, int(float64(cy)-rOut-2)), minInt(deH-1, int(float64(cy)+rOut+2))
	for y := ys; y <= ye; y++ {
		rowOff := y * c.img.Stride
		dy := float64(y) + 0.5 - float64(cy)
		for x := xs; x <= xe; x++ {
			dx := float64(x) + 0.5 - float64(cx)
			d := math.Hypot(dx, dy)
			if d < rIn-0.6 || d > rOut+0.6 {
				continue
			}
			cov := math.Min(math.Min(1, d-(rIn-0.6)), math.Min(1, (rOut+0.6)-d))
			if cov > 0 {
				blendPixel(c.img.Pix, rowOff+x*4, col, cov)
			}
		}
	}
}

func (c *deCanvas) gradeRing(cx, cy, r, ringW int, grade string, acc float64, col color.RGBA) {
	trackCol := color.RGBA{45, 55, 82, 215}
	rOut := float64(r) + float64(ringW)*0.5
	rIn := float64(r) - float64(ringW)*0.5
	accAngle := math.Max(0, math.Min(1, acc/100.0)) * 2.0 * math.Pi
	xs, xe := maxInt(0, int(float64(cx)-rOut-2)), minInt(deW-1, int(float64(cx)+rOut+2))
	ys, ye := maxInt(0, int(float64(cy)-rOut-2)), minInt(deH-1, int(float64(cy)+rOut+2))
	for y := ys; y <= ye; y++ {
		rowOff := y * c.img.Stride
		dy := float64(y) + 0.5 - float64(cy)
		for x := xs; x <= xe; x++ {
			dx := float64(x) + 0.5 - float64(cx)
			d := math.Hypot(dx, dy)
			if d < rIn-0.6 || d > rOut+0.6 {
				continue
			}
			cov := math.Min(math.Min(1, d-(rIn-0.6)), math.Min(1, (rOut+0.6)-d))
			ang := math.Atan2(dy, dx) + math.Pi*0.5
			if ang < 0 {
				ang += 2.0 * math.Pi
			}
			rc := trackCol
			if ang <= accAngle {
				rc = col
			}
			blendPixel(c.img.Pix, rowOff+x*4, rc, cov)
		}
	}
	c.textC(grade, float64(cx), float64(cy), int(float64(r)*0.92), true, col)
}

func (c *deCanvas) avatar(prof osuapi.PlayerProfile, initials string, cx, cy, r, ringW int, ringCol color.RGBA) {
	av := makeCircularAvatar(prof.Avatar, initials, r*2, ringCol, c.bold)
	// Slightly reinforce border ring
	draw.Draw(c.img, image.Rect(cx-r, cy-r, cx+r, cy+r), av, image.Point{}, draw.Over)
}

func (c *deCanvas) flag(prof osuapi.PlayerProfile, x, y, w, h int) {
	if prof.Flag == nil {
		return
	}
	drawRoundedFlag(c.img, prof.Flag, x, y, w, h)
}

func (c *deCanvas) coverCrop(src image.Image, x0, y0, w, h, radius int, squareCrop bool) {
	if src == nil || w <= 0 || h <= 0 {
		c.roundBox(x0, y0, x0+w, y0+h, radius, color.RGBA{22, 28, 44, 255}, color.RGBA{80, 96, 128, 140}, 1)
		return
	}
	sb := src.Bounds()
	sw, sh := sb.Dx(), sb.Dy()
	var cropRect image.Rectangle
	if squareCrop {
		side := minInt(sw, sh)
		ox := sb.Min.X + (sw-side)/2
		oy := sb.Min.Y + (sh-side)/2
		cropRect = image.Rect(ox, oy, ox+side, oy+side)
	} else {
		targetAsp := float64(w) / float64(h)
		srcAsp := float64(sw) / float64(sh)
		if srcAsp > targetAsp {
			nw := int(float64(sh) * targetAsp)
			ox := sb.Min.X + (sw-nw)/2
			cropRect = image.Rect(ox, sb.Min.Y, ox+nw, sb.Max.Y)
		} else {
			nh := int(float64(sw) / targetAsp)
			oy := sb.Min.Y + (sh-nh)/2
			cropRect = image.Rect(sb.Min.X, oy, sb.Max.X, oy+nh)
		}
	}
	scaled := image.NewRGBA(image.Rect(0, 0, w, h))
	xdraw.BiLinear.Scale(scaled, scaled.Bounds(), src, cropRect, xdraw.Src, nil)
	for y := 0; y < h; y++ {
		if y0+y < 0 || y0+y >= deH {
			continue
		}
		for x := 0; x < w; x++ {
			if x0+x < 0 || x0+x >= deW {
				continue
			}
			dx, dy := 0, 0
			if x < radius {
				dx = radius - x
			} else if x > w-1-radius {
				dx = x - (w - 1 - radius)
			}
			if y < radius {
				dy = radius - y
			} else if y > h-1-radius {
				dy = y - (h - 1 - radius)
			}
			if dx > 0 && dy > 0 && math.Hypot(float64(dx), float64(dy)) > float64(radius) {
				continue
			}
			so := y*scaled.Stride + x*4
			do := (y0+y)*c.img.Stride + (x0+x)*4
			c.img.Pix[do+0] = scaled.Pix[so+0]
			c.img.Pix[do+1] = scaled.Pix[so+1]
			c.img.Pix[do+2] = scaled.Pix[so+2]
			c.img.Pix[do+3] = 255
		}
	}
}

func (c *deCanvas) textW(s string, size int, isBold bool) int {
	f := c.face(size, isBold)
	if f == nil {
		return len(s) * size / 2
	}
	return font.MeasureString(f, s).Ceil()
}

func (c *deCanvas) textL(s string, x, y float64, size int, isBold bool, col color.RGBA) {
	f := c.face(size, isBold)
	if f == nil || s == "" {
		return
	}
	d := &font.Drawer{Dst: c.img, Src: image.NewUniform(col), Face: f, Dot: fixed.P(int(math.Round(x)), int(math.Round(y+float64(size)*0.82)))}
	d.DrawString(s)
}

func (c *deCanvas) textC(s string, cx, cy float64, size int, isBold bool, col color.RGBA) {
	f := c.face(size, isBold)
	if f == nil || s == "" {
		return
	}
	tw := font.MeasureString(f, s).Ceil()
	baseY := int(math.Round(cy + float64(size)*0.34))
	d := &font.Drawer{Dst: c.img, Src: image.NewUniform(col), Face: f, Dot: fixed.P(int(math.Round(cx))-tw/2, baseY)}
	d.DrawString(s)
}

func (c *deCanvas) textR(s string, rx, y float64, size int, isBold bool, col color.RGBA) {
	f := c.face(size, isBold)
	if f == nil || s == "" {
		return
	}
	tw := font.MeasureString(f, s).Ceil()
	d := &font.Drawer{Dst: c.img, Src: image.NewUniform(col), Face: f, Dot: fixed.P(int(math.Round(rx))-tw, int(math.Round(y+float64(size)*0.82)))}
	d.DrawString(s)
}

func (c *deCanvas) designTag(title string) {
	emerald := color.RGBA{110, 231, 183, 255}
	c.roundBox(24, deH-46, 610, deH-14, 8, color.RGBA{8, 12, 22, 215}, color.RGBA{110, 231, 183, 130}, 1)
	c.textL(title, 38, float64(deH-40), 15, true, emerald)
}

// ---------- Shared Palette & Formatting Helpers ----------

var (
	deLabels  = [6]string{"MA", "PR", "GR", "GD", "BD", "MS"}
	deJCols   = [6]color.RGBA{{96, 232, 255, 255}, {255, 216, 77, 255}, {82, 232, 134, 255}, {96, 165, 250, 255}, {196, 132, 255, 255}, {251, 86, 106, 255}}
	deEmerald = color.RGBA{74, 234, 178, 255}
	deCyan    = color.RGBA{56, 210, 255, 255}
	deAmber   = color.RGBA{255, 198, 68, 255}
	deCoral   = color.RGBA{255, 99, 132, 255}
	deViolet  = color.RGBA{167, 139, 250, 255}
	deSlate   = color.RGBA{148, 163, 184, 255}
	deWhite   = color.RGBA{248, 250, 255, 255}
)

func fmtRank(p PlayerEndStats) string {
	if p.Profile.GlobalRank > 0 && p.Profile.CountryCode != "" {
		if p.Profile.CountryRank > 0 {
			return fmt.Sprintf("#%s GLB  •  %s #%s", osuapi.FormatWithCommas(p.Profile.GlobalRank), p.Profile.CountryCode, osuapi.FormatWithCommas(p.Profile.CountryRank))
		}
		return fmt.Sprintf("#%s GLB  •  %s", osuapi.FormatWithCommas(p.Profile.GlobalRank), p.Profile.CountryCode)
	}
	if p.Profile.GlobalRank > 0 {
		return "#" + osuapi.FormatWithCommas(p.Profile.GlobalRank) + " Global"
	}
	return p.Date
}

func winLoseSides(data DualEndingData) (p1Win bool, sDiff int, aDiff float64, ppDiff int, urDiff float64) {
	p1Win = data.P1.Score >= data.P2.Score
	if p1Win {
		sDiff = data.P1.Score - data.P2.Score
		aDiff = data.P1.Acc - data.P2.Acc
		ppDiff = data.P1.PP - data.P2.PP
		urDiff = data.P1.UR - data.P2.UR
	} else {
		sDiff = data.P2.Score - data.P1.Score
		aDiff = data.P2.Acc - data.P1.Acc
		ppDiff = data.P2.PP - data.P1.PP
		urDiff = data.P2.UR - data.P1.UR
	}
	return
}

func rankUpsetText(data DualEndingData, p1Win bool) string {
	w, l := data.P1, data.P2
	if !p1Win {
		w, l = data.P2, data.P1
	}
	if w.Profile.GlobalRank > 0 && l.Profile.GlobalRank > 0 && w.Profile.GlobalRank > l.Profile.GlobalRank {
		return fmt.Sprintf("RANK UPSET!  #%s defeats #%s", osuapi.FormatWithCommas(w.Profile.GlobalRank), osuapi.FormatWithCommas(l.Profile.GlobalRank))
	}
	return ""
}

// RenderDualEndingScreen generates the 1920x1080 RGBA ending screen for preset "n1".."n12".
func RenderDualEndingScreen(design string, data DualEndingData, regData, boldData []byte) *image.RGBA {
	c := newDECanvas(regData, boldData)
	defer c.close()

	// Subtle translucent backdrop wash so blurred map background shows cleanly behind cards
	c.rect(0, 0, deW-1, deH-1, color.RGBA{8, 10, 18, 148})

	switch design {
	case "n2":
		renderDE2(c, data)
	case "n3":
		renderDE3(c, data)
	case "n4":
		renderDE4(c, data)
	case "n5":
		renderDE5(c, data)
	case "n6":
		renderDE6(c, data)
	case "n7":
		renderDE7(c, data)
	case "n8":
		renderDE8(c, data)
	case "n9":
		renderDE9(c, data)
	case "n10":
		renderDE10(c, data)
	case "n11":
		renderDE11(c, data)
	case "n12":
		renderDE12(c, data)
	default:
		renderDE1(c, data)
	}
	return c.img
}

// ==============================================================================
// N1: Zseiki Arena Dual Cards
// ==============================================================================
func renderDE1(c *deCanvas, d DualEndingData) {
	p1Win, sDiff, _, _, _ := winLoseSides(d)
	c.rect(0, 0, deW-1, 108, color.RGBA{10, 13, 22, 205})
	c.avatar(d.P1.Profile, d.P1.Initials, 64, 54, 38, 3, deEmerald)
	c.flag(d.P1.Profile, 118, 22, 32, 20)
	tx1 := 118.0
	if d.P1.Profile.Flag != nil {
		tx1 = 158
	}
	c.textL(d.P1.Name, tx1, 16, 28, true, deWhite)
	c.textL(fmtRank(d.P1), 118, 56, 15, true, deCyan)

	c.avatar(d.P2.Profile, d.P2.Initials, deW-64, 54, 38, 3, deWhite)
	c.flag(d.P2.Profile, deW-150, 22, 32, 20)
	tx2 := float64(deW - 118)
	if d.P2.Profile.Flag != nil {
		tx2 = float64(deW - 158)
	}
	c.textR(d.P2.Name, tx2, 16, 28, true, deWhite)
	c.textR(fmtRank(d.P2), float64(deW-118), 56, 15, true, deCyan)

	c.polyFill([]dePt{{670, 6}, {1250, 6}, {1218, 102}, {702, 102}}, color.RGBA{12, 16, 26, 238})
	c.textC("FINAL RESULTS  •  "+d.MapTitle, deW/2, 34, 20, true, deWhite)
	c.textC(fmt.Sprintf("[%s]  •  ★ %.2f  •  %dK", d.MapVersion, d.SR, d.Keys), deW/2, 72, 16, false, color.RGBA{185, 205, 235, 240})

	for side, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (side == 0 && p1Win) || (side == 1 && !p1Win)
		x0 := 70
		if side == 1 {
			x0 = 1010
		}
		x1 := x0 + 840
		bd := color.RGBA{100, 116, 145, 160}
		bw := 1
		if win {
			bd = deEmerald
			bw = 2
		}
		c.roundBox(x0, 146, x1, 932, 18, color.RGBA{14, 18, 30, 225}, bd, bw)
		if win {
			c.roundBox(x0+28, 164, x0+210, 198, 8, color.RGBA{16, 185, 129, 55}, deEmerald, 1)
			c.textC("WINNER  +"+formatWithCommas(sDiff), float64(x0+119), 181, 13, true, deEmerald)
		} else {
			c.roundBox(x0+28, 164, x0+170, 198, 8, color.RGBA{51, 65, 85, 90}, deSlate, 1)
			c.textC("-"+formatWithCommas(sDiff), float64(x0+99), 181, 14, true, deCoral)
		}
		c.textR(p.Date, float64(x1-28), 170, 15, false, deSlate)
		c.gradeRing(x0+140, 315, 76, 12, p.Grade, p.Acc, p.GradeCol)
		c.textL(formatWithCommas(p.Score), float64(x0+250), 240, 62, true, deWhite)
		accC := color.RGBA{210, 225, 245, 255}
		if win {
			accC = deEmerald
		}
		c.textL(fmt.Sprintf("%.2f%%", p.Acc), float64(x0+254), 322, 34, true, accC)
		c.textL(fmt.Sprintf("%dx  •  %dpp", p.MaxCombo, p.PP), float64(x0+420), 330, 24, true, color.RGBA{255, 218, 110, 255})

		c.lineAA(float64(x0+32), 428, float64(x1-32), 428, color.RGBA{255, 255, 255, 35}, 2)
		for ji := 0; ji < 6; ji++ {
			ry := 456 + ji*68
			c.roundBox(x0+42, ry+8, x0+48, ry+44, 3, deJCols[ji], color.RGBA{}, 0)
			c.textL(deLabels[ji], float64(x0+68), float64(ry+8), 24, true, deJCols[ji])
			c.textR(formatWithCommas(p.Counts[ji]), float64(x0+380), float64(ry+6), 28, true, deWhite)
		}
		rx0 := x0 + 440
		ext := []struct {
			l, v string
			c    color.RGBA
		}{
			{"EARLY", fmt.Sprintf("%d", p.Early), color.RGBA{97, 166, 250, 255}},
			{"LATE", fmt.Sprintf("%d", p.Late), color.RGBA{250, 145, 61, 255}},
			{"RATIO (MA:PA)", fmt.Sprintf("%.2f", p.Ratio), deEmerald},
			{"UNSTABLE RATE", fmt.Sprintf("%.2f UR", p.UR), color.RGBA{220, 230, 248, 255}},
			{"PERFORMANCE", fmt.Sprintf("%d pp", p.PP), deEmerald},
		}
		for ei, e := range ext {
			ry := 456 + ei*78
			c.roundBox(rx0, ry, x1-36, ry+62, 10, color.RGBA{22, 28, 44, 210}, color.RGBA{55, 68, 98, 120}, 1)
			c.textL(e.l, float64(rx0+18), float64(ry+18), 15, true, deSlate)
			c.textR(e.v, float64(x1-54), float64(ry+12), 24, true, e.c)
		}
	}
	c.rect(0, 960, deW-1, deH-1, color.RGBA{10, 13, 22, 222})
	c.ellipse(deW/2, 1014, 48, color.RGBA{16, 22, 34, 255}, color.RGBA{240, 245, 255, 255}, 3)
	c.textC("Mavier", deW/2, 1014, 18, true, deWhite)
	c.designTag("N1 — Zseiki Arena Dual Cards")
}

// ==============================================================================
// N2: osu!lazer Split Glass Cards + VS Delta Center
// ==============================================================================
func renderDE2(c *deCanvas, d DualEndingData) {
	p1Win, sDiff, aDiff, _, _ := winLoseSides(d)
	c.roundBox(380, 28, deW-380, 114, 20, color.RGBA{14, 18, 30, 228}, color.RGBA{75, 110, 165, 150}, 1)
	c.textC(d.MapArtist+" - "+d.MapTitle, deW/2, 56, 24, true, deWhite)
	c.textC(fmt.Sprintf("[%s]  •  Mapped by %s  •  ★ %.2f  •  %s", d.MapVersion, d.MapCreator, d.SR, d.ScoreMode), deW/2, 90, 15, false, deCyan)

	for side, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (side == 0 && p1Win) || (side == 1 && !p1Win)
		x0 := 86
		if side == 1 {
			x0 = 1076
		}
		x1 := x0 + 758
		accent := color.RGBA{160, 174, 200, 255}
		if win {
			accent = deEmerald
		}
		c.roundBox(x0, 156, x1, 996, 24, color.RGBA{16, 20, 34, 232}, accent, 2)
		c.roundBox(x0+2, 156, x1-2, 165, 6, accent, color.RGBA{}, 0)
		c.avatar(p.Profile, p.Initials, x0+78, 226, 36, 3, accent)
		c.flag(p.Profile, x0+130, 198, 28, 18)
		nx := float64(x0 + 130)
		if p.Profile.Flag != nil {
			nx = float64(x0 + 166)
		}
		c.textL(p.Name, nx, 192, 26, true, deWhite)
		c.textL(fmtRank(p), float64(x0+130), 228, 14, false, deCyan)
		if win {
			c.roundBox(x1-148, 200, x1-32, 234, 10, color.RGBA{16, 185, 129, 200}, deEmerald, 1)
			c.textC("WINNER", float64(x1-90), 217, 14, true, color.RGBA{8, 18, 14, 255})
		}

		c.gradeRing(x0+379, 342, 82, 12, p.Grade, p.Acc, p.GradeCol)
		c.textC(formatWithCommas(p.Score), float64(x0+379), 482, 54, true, deWhite)

		c.roundBox(x0+34, 546, x1-34, 642, 14, color.RGBA{26, 32, 50, 225}, color.RGBA{70, 86, 120, 120}, 1)
		top3 := [3]struct {
			l, v string
			c    color.RGBA
		}{
			{"ACCURACY", fmt.Sprintf("%.2f%%", p.Acc), deCyan},
			{"MAX COMBO", fmt.Sprintf("%dx", p.MaxCombo), deAmber},
			{"PERFORMANCE", fmt.Sprintf("%dpp", p.PP), deEmerald},
		}
		cw := float64(x1-x0-68) / 3.0
		for i, t := range top3 {
			cx := float64(x0+34) + (float64(i)+0.5)*cw
			c.textC(t.l, cx, 574, 13, true, deSlate)
			c.textC(t.v, cx, 610, 25, true, t.c)
		}

		cellW := (x1 - x0 - 68 - 24) / 3
		for ji := 0; ji < 6; ji++ {
			r, colI := ji/3, ji%3
			bx0 := x0 + 34 + colI*(cellW+12)
			by0 := 664 + r*106
			jc := deJCols[ji]
			c.roundBox(bx0, by0, bx0+cellW, by0+92, 12, color.RGBA{24, 30, 46, 220}, color.RGBA{jc.R, jc.G, jc.B, 110}, 1)
			c.roundBox(bx0+16, by0+10, bx0+cellW-16, by0+14, 2, jc, color.RGBA{}, 0)
			c.textC(deLabels[ji], float64(bx0+cellW/2), float64(by0+34), 14, true, jc)
			c.textC(formatWithCommas(p.Counts[ji]), float64(bx0+cellW/2), float64(by0+64), 26, true, deWhite)
		}
		c.textC(fmt.Sprintf("RATIO %.2f   •   EARLY %d / LATE %d   •   %.2f UR", p.Ratio, p.Early, p.Late, p.UR), float64(x0+379), 926, 17, true, deSlate)
	}
	c.roundBox(deW/2-88, 412, deW/2+88, 560, 18, color.RGBA{16, 22, 36, 240}, deEmerald, 2)
	c.textC("VS", deW/2, 456, 26, true, deWhite)
	c.textC("+"+formatWithCommas(sDiff), deW/2, 496, 20, true, deEmerald)
	c.textC(fmt.Sprintf("+%.2f%% acc", aDiff), deW/2, 526, 14, false, deSlate)
	c.designTag("N2 — osu!lazer Split Glass Cards")
}

// ==============================================================================
// N3: Esports Matchup Head-to-Head VS Bars
// ==============================================================================
func renderDE3(c *deCanvas, d DualEndingData) {
	p1Win, _, _, _, _ := winLoseSides(d)
	c.textC(fmt.Sprintf("%s - %s - [%s]", d.MapArtist, d.MapTitle, d.MapVersion), deW/2, 44, 26, true, deWhite)
	c.textC(fmt.Sprintf("★ %.2f  •  %dK  •  BPM %d  •  %s  •  %s", d.SR, d.Keys, d.BPM, d.LengthStr, d.ScoreMode), deW/2, 80, 15, false, deSlate)

	for side, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (side == 0 && p1Win) || (side == 1 && !p1Win)
		x0 := 96
		if side == 1 {
			x0 = 1044
		}
		x1 := x0 + 780
		bd := color.RGBA{95, 110, 140, 160}
		if win {
			bd = deEmerald
		}
		c.roundBox(x0, 118, x1, 272, 18, color.RGBA{14, 18, 30, 232}, bd, 2)
		if side == 0 {
			c.avatar(p.Profile, p.Initials, x0+72, 195, 48, 3, bd)
			c.flag(p.Profile, x0+142, 140, 28, 18)
			c.textL(p.Name, float64(x0+178), 134, 28, true, deWhite)
			c.textL(fmt.Sprintf("%s  •  %.2f%%", formatWithCommas(p.Score), p.Acc), float64(x0+142), 178, 24, true, deEmerald)
			c.textL(fmt.Sprintf("%s  •  %dpp  •  %dx", fmtRank(p), p.PP, p.MaxCombo), float64(x0+142), 216, 15, true, deAmber)
			c.gradeRing(x1-82, 195, 46, 9, p.Grade, p.Acc, p.GradeCol)
		} else {
			c.avatar(p.Profile, p.Initials, x1-72, 195, 48, 3, bd)
			c.flag(p.Profile, x1-170, 140, 28, 18)
			c.textR(p.Name, float64(x1-178), 134, 28, true, deWhite)
			c.textR(fmt.Sprintf("%s  •  %.2f%%", formatWithCommas(p.Score), p.Acc), float64(x1-142), 178, 24, true, deSlate)
			c.textR(fmt.Sprintf("%s  •  %dpp  •  %dx", fmtRank(p), p.PP, p.MaxCombo), float64(x1-142), 216, 15, true, deSlate)
			c.gradeRing(x0+82, 195, 46, 9, p.Grade, p.Acc, p.GradeCol)
		}
	}
	c.textC("VS", deW/2, 195, 28, true, deEmerald)
	c.roundBox(140, 304, deW-140, 996, 22, color.RGBA{12, 16, 28, 232}, color.RGBA{70, 88, 125, 130}, 1)

	metrics := []struct {
		lbl       string
		v1s, v2s  string
		v1, v2    float64
		lowerWins bool
	}{
		{"SCORE", formatWithCommas(d.P1.Score), formatWithCommas(d.P2.Score), float64(d.P1.Score), float64(d.P2.Score), false},
		{"ACCURACY", fmt.Sprintf("%.2f%%", d.P1.Acc), fmt.Sprintf("%.2f%%", d.P2.Acc), d.P1.Acc, d.P2.Acc, false},
		{"PERFORMANCE", fmt.Sprintf("%d pp", d.P1.PP), fmt.Sprintf("%d pp", d.P2.PP), float64(d.P1.PP), float64(d.P2.PP), false},
		{"MAX COMBO", fmt.Sprintf("%dx", d.P1.MaxCombo), fmt.Sprintf("%dx", d.P2.MaxCombo), float64(d.P1.MaxCombo), float64(d.P2.MaxCombo), false},
		{"MA : PA RATIO", fmt.Sprintf("%.2f", d.P1.Ratio), fmt.Sprintf("%.2f", d.P2.Ratio), d.P1.Ratio, d.P2.Ratio, false},
		{"UNSTABLE RATE", fmt.Sprintf("%.2f UR", d.P1.UR), fmt.Sprintf("%.2f UR", d.P2.UR), d.P1.UR, d.P2.UR, true},
		{"MARVELOUS (MA)", formatWithCommas(d.P1.Counts[0]), formatWithCommas(d.P2.Counts[0]), float64(d.P1.Counts[0]), float64(d.P2.Counts[0]), false},
		{"PERFECT (PR)", formatWithCommas(d.P1.Counts[1]), formatWithCommas(d.P2.Counts[1]), float64(d.P1.Counts[1]), float64(d.P2.Counts[1]), false},
		{"GREAT / GOOD", formatWithCommas(d.P1.Counts[2] + d.P1.Counts[3]), formatWithCommas(d.P2.Counts[2] + d.P2.Counts[3]), float64(d.P1.Counts[2] + d.P1.Counts[3]), float64(d.P2.Counts[2] + d.P2.Counts[3]), true},
		{"MISSES (MS)", formatWithCommas(d.P1.Counts[5]), formatWithCommas(d.P2.Counts[5]), float64(d.P1.Counts[5]), float64(d.P2.Counts[5]), true},
	}
	for i, m := range metrics {
		ry := 334 + i*64
		p1Better := (!m.lowerWins && m.v1 >= m.v2) || (m.lowerWins && m.v1 <= m.v2)
		c1, c2 := deWhite, deWhite
		if p1Better {
			c1 = deEmerald
		} else {
			c2 = deCyan
		}
		c.textL(m.v1s, 200, float64(ry+8), 22, true, c1)
		c.textR(m.v2s, float64(deW-200), float64(ry+8), 22, true, c2)
		c.textC(m.lbl, deW/2, float64(ry+6), 14, true, deSlate)

		denom := math.Max(1e-4, math.Abs(m.v1)+math.Abs(m.v2))
		f1 := math.Max(0.10, math.Min(0.90, m.v1/denom))
		f2 := math.Max(0.10, math.Min(0.90, m.v2/denom))
		c.roundBox(deW/2-340, ry+24, deW/2-18, ry+34, 4, color.RGBA{38, 46, 68, 220}, color.RGBA{}, 0)
		c.roundBox(deW/2+18, ry+24, deW/2+340, ry+34, 4, color.RGBA{38, 46, 68, 220}, color.RGBA{}, 0)
		bar1C := color.RGBA{120, 140, 175, 220}
		bar2C := color.RGBA{120, 140, 175, 220}
		if p1Better {
			bar1C = deEmerald
		} else {
			bar2C = deCyan
		}
		c.roundBox(deW/2-18-int(322*f1), ry+24, deW/2-18, ry+34, 4, bar1C, color.RGBA{}, 0)
		c.roundBox(deW/2+18, ry+24, deW/2+18+int(322*f2), ry+34, 4, bar2C, color.RGBA{}, 0)
	}
	c.designTag("N3 — Esports Matchup VS Bars")
}

// ==============================================================================
// N4: Minimalist Emerald Telemetry + Strain Timeline (Design F Companion)
// ==============================================================================
func renderDE4(c *deCanvas, d DualEndingData) {
	p1Win, _, _, _, _ := winLoseSides(d)
	c.textC(d.MapArtist+" - "+d.MapTitle, deW/2, 54, 30, true, deWhite)
	c.textC(fmt.Sprintf("[%s]  •  mapped by %s  •  ★ %.2f  •  %dK %s", d.MapVersion, d.MapCreator, d.SR, d.Keys, d.ScoreMode), deW/2, 96, 17, true, deEmerald)
	c.lineAA(deW/2, 150, deW/2, 830, color.RGBA{255, 255, 255, 70}, 2)

	for side, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (side == 0 && p1Win) || (side == 1 && !p1Win)
		bx := 150
		if side == 1 {
			bx = 1090
		}
		c.flag(p.Profile, bx, 176, 30, 19)
		nx := float64(bx)
		if p.Profile.Flag != nil {
			nx = float64(bx + 40)
		}
		hdr := p.Name
		colHdr := deSlate
		if win {
			hdr += "  ★ WINNER"
			colHdr = deEmerald
		}
		c.textL(hdr, nx, 168, 28, true, colHdr)
		c.textL(fmtRank(p), float64(bx), 206, 15, true, deCyan)
		c.textL(formatWithCommas(p.Score), float64(bx), 240, 74, true, deWhite)
		subC := deSlate
		if win {
			subC = deEmerald
		}
		c.textL(fmt.Sprintf("%.2f%%  •  %dpp  •  %dx", p.Acc, p.PP, p.MaxCombo), float64(bx+4), 328, 26, true, subC)
		c.gradeRing(bx+610, 290, 56, 10, p.Grade, p.Acc, p.GradeCol)

		for ji := 0; ji < 6; ji++ {
			ry := 424 + ji*54
			c.rect(bx+4, ry+4, bx+10, ry+30, deJCols[ji])
			c.textL(deLabels[ji], float64(bx+26), float64(ry+2), 22, true, deJCols[ji])
			c.textR(formatWithCommas(p.Counts[ji]), float64(bx+290), float64(ry+2), 24, true, deWhite)
		}
		c.textL(fmt.Sprintf("RATIO %.2f", p.Ratio), float64(bx+370), 426, 26, true, deEmerald)
		c.textL(fmt.Sprintf("UR   %.2f", p.UR), float64(bx+370), 478, 24, true, deWhite)
		c.textL(fmt.Sprintf("EARLY %d", p.Early), float64(bx+370), 530, 22, true, color.RGBA{97, 166, 250, 255})
		c.textL(fmt.Sprintf("LATE  %d", p.Late), float64(bx+370), 576, 22, true, color.RGBA{250, 145, 61, 255})
	}

	// Strain graph timeline across bottom
	drawStrainArea(c, d.Strains, 120, deW-120, 886, 1004, color.RGBA{110, 231, 183, 72}, deEmerald)
	c.textC("FULL MAP STRAIN TIMELINE ("+d.LengthStr+")", deW/2, 1026, 15, true, deSlate)
	c.designTag("N4 — Minimalist Emerald Telemetry")
}

func drawStrainArea(c *deCanvas, strains []float64, gx0, gx1, gy0, gy1 int, fillCol, lineCol color.RGBA) {
	n := len(strains)
	if n < 2 {
		n = 64
		strains = make([]float64, n)
		for i := range strains {
			t := float64(i) / float64(n-1)
			strains[i] = 0.5 + 0.35*math.Sin(t*12.0)
		}
	}
	mx := 1e-4
	for _, v := range strains {
		if v > mx {
			mx = v
		}
	}
	pts := make([]dePt, 0, n+2)
	linePts := make([]dePt, 0, n)
	pts = append(pts, dePt{float64(gx0), float64(gy1)})
	spanX := float64(gx1 - gx0)
	spanY := float64(gy1 - gy0)
	for i, v := range strains {
		px := float64(gx0) + (float64(i)/float64(n-1))*spanX
		py := float64(gy1) - (v/mx)*spanY
		pts = append(pts, dePt{px, py})
		linePts = append(linePts, dePt{px, py})
	}
	pts = append(pts, dePt{float64(gx1), float64(gy1)})
	c.polyFill(pts, fillCol)
	for i := 0; i+1 < len(linePts); i++ {
		c.lineAA(linePts[i].X, linePts[i].Y, linePts[i+1].X, linePts[i+1].Y, lineCol, 2.5)
	}
}

// ==============================================================================
// N5: Horizontal Stacked Distribution Banners
// ==============================================================================
func renderDE5(c *deCanvas, d DualEndingData) {
	p1Win, sDiff, _, _, _ := winLoseSides(d)
	c.textC(fmt.Sprintf("%s - %s - [%s]", d.MapArtist, d.MapTitle, d.MapVersion), deW/2, 48, 28, true, deWhite)

	for idx, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (idx == 0 && p1Win) || (idx == 1 && !p1Win)
		y0 := 104 + idx*464
		y1 := y0 + 404
		bd := color.RGBA{100, 116, 145, 160}
		bw := 1
		if win {
			bd = deEmerald
			bw = 2
		}
		c.roundBox(80, y0, deW-80, y1, 22, color.RGBA{14, 18, 30, 232}, bd, bw)
		c.avatar(p.Profile, p.Initials, 174, y0+78, 46, 3, bd)
		c.flag(p.Profile, 244, y0+40, 30, 19)
		c.textL(p.Name, 284, float64(y0+34), 32, true, deWhite)
		subTxt := fmt.Sprintf("RUNNER-UP (-%s)  •  %s", formatWithCommas(sDiff), fmtRank(p))
		subC := deSlate
		if win {
			subTxt = fmt.Sprintf("WINNER (+%s)  •  %s", formatWithCommas(sDiff), fmtRank(p))
			subC = deEmerald
		}
		c.textL(subTxt, 244, float64(y0+78), 16, true, subC)

		c.gradeRing(634, y0+78, 48, 10, p.Grade, p.Acc, p.GradeCol)
		c.textL(formatWithCommas(p.Score), 728, float64(y0+40), 60, true, deWhite)
		accC := color.RGBA{220, 230, 248, 255}
		if win {
			accC = deEmerald
		}
		c.textR(fmt.Sprintf("%.2f%%", p.Acc), float64(deW-120), float64(y0+32), 40, true, accC)
		c.textR(fmt.Sprintf("%dpp  •  %dx  •  RATIO %.2f  •  %.2f UR", p.PP, p.MaxCombo, p.Ratio, p.UR), float64(deW-120), float64(y0+84), 19, true, deAmber)

		tot := 0
		for _, v := range p.Counts {
			tot += v
		}
		if tot < 1 {
			tot = 1
		}
		barX0, barX1, barY0, barY1 := 120, deW-120, y0+156, y0+196
		barW := barX1 - barX0
		curX := barX0
		for ji := 0; ji < 6; ji++ {
			segW := int(math.Round(float64(p.Counts[ji]) / float64(tot) * float64(barW)))
			if ji == 5 {
				segW = barX1 - curX
			}
			if segW > 0 {
				c.rect(curX, barY0, minInt(barX1, curX+segW), barY1, deJCols[ji])
				curX += segW
			}
		}
		for ji := 0; ji < 6; ji++ {
			cx := 120 + int((float64(ji)+0.5)*float64(barW)/6.0)
			c.textC(deLabels[ji], float64(cx), float64(y0+236), 18, true, deJCols[ji])
			c.textC(formatWithCommas(p.Counts[ji]), float64(cx), float64(y0+276), 30, true, deWhite)
			c.textC(fmt.Sprintf("%.1f%%", float64(p.Counts[ji])/float64(tot)*100.0), float64(cx), float64(y0+314), 15, false, deSlate)
		}
		c.textC(fmt.Sprintf("EARLY: %d   |   LATE: %d   |   TOTAL NOTES: %s   |   %s", p.Early, p.Late, formatWithCommas(tot), p.Date), deW/2, float64(y0+362), 16, true, deSlate)
	}
	c.designTag("N5 — Horizontal Stacked Distribution")
}

// ==============================================================================
// N6: Cinematic Diagonal Split Poster
// ==============================================================================
func renderDE6(c *deCanvas, d DualEndingData) {
	p1Win, sDiff, _, _, _ := winLoseSides(d)
	c.polyFill([]dePt{{0, 0}, {1040, 0}, {880, float64(deH)}, {0, float64(deH)}}, color.RGBA{10, 14, 24, 185})
	c.polyFill([]dePt{{1040, 0}, {float64(deW), 0}, {float64(deW), float64(deH)}, {880, float64(deH)}}, color.RGBA{16, 18, 28, 165})
	c.lineAA(1040, 0, 880, float64(deH), deEmerald, 4)

	c.roundBox(540, 26, deW-540, 108, 14, color.RGBA{10, 13, 22, 232}, color.RGBA{255, 255, 255, 65}, 1)
	c.textC(d.MapArtist+" - "+d.MapTitle, deW/2, 54, 22, true, deWhite)
	c.textC(fmt.Sprintf("[%s]  •  ★ %.2f  •  %s", d.MapVersion, d.SR, d.ScoreMode), deW/2, 86, 15, false, deEmerald)

	// P1 Left
	c.avatar(d.P1.Profile, d.P1.Initials, 130, 170, 46, 3, deEmerald)
	c.flag(d.P1.Profile, 196, 144, 30, 19)
	nx1 := 196.0
	if d.P1.Profile.Flag != nil {
		nx1 = 234
	}
	c.textL(d.P1.Name, nx1, 134, 36, true, deWhite)
	sub1 := fmtRank(d.P1)
	sub1C := deCoral
	if p1Win {
		sub1 = "WINNER  •  " + sub1
		sub1C = deEmerald
	}
	c.textL(sub1, 196, 184, 17, true, sub1C)
	c.textL(d.P1.Grade, 90, 255, 190, true, color.RGBA{255, 214, 70, 245})
	c.textL(formatWithCommas(d.P1.Score), 250, 290, 72, true, deWhite)
	c.textL(fmt.Sprintf("%.2f%%   •   %dpp   •   %dx", d.P1.Acc, d.P1.PP, d.P1.MaxCombo), 254, 378, 30, true, deEmerald)
	for ji := 0; ji < 6; ji++ {
		ry := 510 + ji*64
		c.rect(100, ry+8, 108, ry+42, deJCols[ji])
		c.textL(deLabels[ji], 128, float64(ry+6), 26, true, deJCols[ji])
		c.textR(formatWithCommas(d.P1.Counts[ji]), 460, float64(ry+4), 30, true, deWhite)
	}
	c.textL(fmt.Sprintf("RATIO %.2f   •   EARLY %d / LATE %d   •   %.1fUR", d.P1.Ratio, d.P1.Early, d.P1.Late, d.P1.UR), 100, 916, 20, true, deSlate)

	// P2 Right
	c.avatar(d.P2.Profile, d.P2.Initials, deW-130, 170, 46, 3, deSlate)
	c.flag(d.P2.Profile, deW-226, 144, 30, 19)
	nx2 := float64(deW - 196)
	if d.P2.Profile.Flag != nil {
		nx2 = float64(deW - 234)
	}
	c.textR(d.P2.Name, nx2, 134, 36, true, deWhite)
	sub2 := fmt.Sprintf("-%s  •  %s", formatWithCommas(sDiff), fmtRank(d.P2))
	sub2C := deCoral
	if !p1Win {
		sub2 = "WINNER  •  " + fmtRank(d.P2)
		sub2C = deEmerald
	}
	c.textR(sub2, float64(deW-196), 184, 17, false, sub2C)
	c.textR(d.P2.Grade, float64(deW-90), 255, 190, true, color.RGBA{255, 214, 70, 245})
	c.textR(formatWithCommas(d.P2.Score), float64(deW-250), 290, 72, true, deWhite)
	c.textR(fmt.Sprintf("%.2f%%   •   %dpp   •   %dx", d.P2.Acc, d.P2.PP, d.P2.MaxCombo), float64(deW-254), 378, 30, true, color.RGBA{210, 225, 245, 255})
	for ji := 0; ji < 6; ji++ {
		ry := 510 + ji*64
		c.rect(deW-108, ry+8, deW-100, ry+42, deJCols[ji])
		c.textR(deLabels[ji], float64(deW-128), float64(ry+6), 26, true, deJCols[ji])
		c.textL(formatWithCommas(d.P2.Counts[ji]), float64(deW-460), float64(ry+4), 30, true, deWhite)
	}
	c.textR(fmt.Sprintf("RATIO %.2f   •   EARLY %d / LATE %d   •   %.1fUR", d.P2.Ratio, d.P2.Early, d.P2.Late, d.P2.UR), float64(deW-100), 916, 20, true, deSlate)

	c.ellipse(deW/2, deH/2, 64, color.RGBA{12, 16, 26, 250}, deEmerald, 3)
	winLbl := "P1"
	if !p1Win {
		winLbl = "P2"
	}
	c.textC("WIN", deW/2, float64(deH/2-14), 26, true, deEmerald)
	c.textC(winLbl, deW/2, float64(deH/2+20), 22, true, deWhite)
	c.designTag("N6 — Cinematic Diagonal Split Poster")
}

// ==============================================================================
// N7: Cyber-Broadcast HUD + Pentagonal Skill Radar Chart
// ==============================================================================
func renderDE7(c *deCanvas, d DualEndingData) {
	p1Win, sDiff, aDiff, ppDiff, urDiff := winLoseSides(d)
	c.glow(380, 260, 420, color.RGBA{56, 210, 255, 42})
	c.glow(deW-380, 260, 420, color.RGBA{255, 99, 132, 34})

	c.rect(0, 0, deW-1, 88, color.RGBA{12, 16, 28, 232})
	c.polyFill([]dePt{{580, 0}, {1340, 0}, {1296, 98}, {624, 98}}, color.RGBA{18, 24, 42, 250})
	c.polyOutline([]dePt{{580, 0}, {1340, 0}, {1296, 98}, {624, 98}}, color.RGBA{56, 210, 255, 170}, 2)
	c.rect(0, 86, deW-1, 89, color.RGBA{56, 210, 255, 140})
	c.textC(d.MapArtist+" — "+d.MapTitle, deW/2, 34, 21, true, deWhite)
	c.textC(fmt.Sprintf("[%s]  //  ★ %.2f  •  %dK  •  %s", d.MapVersion, d.SR, d.Keys, strings.ToUpper(d.ScoreMode)), deW/2, 68, 14, true, deCyan)

	c.avatar(d.P1.Profile, d.P1.Initials, 68, 44, 34, 3, deCyan)
	c.flag(d.P1.Profile, 130, 50, 30, 19)
	c.textL(d.P1.Name, 130, 14, 28, true, deWhite)
	c.textL(fmtRank(d.P1), 170, 50, 15, true, deEmerald)

	c.avatar(d.P2.Profile, d.P2.Initials, deW-68, 44, 34, 3, deCoral)
	c.flag(d.P2.Profile, deW-160, 50, 30, 19)
	c.textR(d.P2.Name, float64(deW-130), 14, 28, true, deWhite)
	c.textR(fmtRank(d.P2), float64(deW-170), 50, 15, true, deCoral)

	c.roundBox(54, 130, 668, 976, 16, color.RGBA{13, 17, 29, 226}, deCyan, 2)
	c.roundBox(deW-668, 130, deW-54, 976, 16, color.RGBA{13, 17, 29, 226}, color.RGBA{100, 116, 148, 160}, 1)

	for side, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (side == 0 && p1Win) || (side == 1 && !p1Win)
		x0 := 54
		accCol := deCyan
		if side == 1 {
			x0 = deW - 668
			accCol = deCoral
		}
		if side == 0 {
			if win {
				c.polyFill([]dePt{{54, 130}, {360, 130}, {326, 172}, {54, 172}}, color.RGBA{16, 185, 129, 230})
				c.textL("MATCH WINNER  ▲ +"+formatWithCommas(sDiff), 74, 140, 15, true, color.RGBA{6, 16, 14, 255})
			} else {
				c.polyFill([]dePt{{54, 130}, {350, 130}, {318, 172}, {54, 172}}, color.RGBA{255, 99, 132, 60})
				c.textL("CHALLENGER  ▼ -"+formatWithCommas(sDiff), 74, 140, 15, true, deCoral)
			}
		} else {
			if win {
				c.polyFill([]dePt{{float64(deW - 360), 130}, {float64(deW - 54), 130}, {float64(deW - 54), 172}, {float64(deW - 326), 172}}, color.RGBA{16, 185, 129, 230})
				c.textR("MATCH WINNER  ▲ +"+formatWithCommas(sDiff), float64(deW-74), 140, 15, true, color.RGBA{6, 16, 14, 255})
			} else {
				c.polyFill([]dePt{{float64(deW - 350), 130}, {float64(deW - 54), 130}, {float64(deW - 54), 172}, {float64(deW - 318), 172}}, color.RGBA{255, 99, 132, 60})
				c.textR("CHALLENGER  ▼ -"+formatWithCommas(sDiff), float64(deW-74), 140, 15, true, deCoral)
			}
		}

		c.textL(formatWithCommas(p.Score), float64(x0+36), 198, 62, true, deWhite)
		c.gradeRing(x0+516, 244, 58, 10, p.Grade, p.Acc, p.GradeCol)
		c.textL(fmt.Sprintf("%.2f%% ACC  •  %d PP  •  %dx", p.Acc, p.PP, p.MaxCombo), float64(x0+38), 278, 19, true, accCol)

		mx := 1
		for _, v := range p.Counts {
			if v > mx {
				mx = v
			}
		}
		c.lineAA(float64(x0+36), 336, float64(x0+578), 336, color.RGBA{255, 255, 255, 35}, 1)
		for ji := 0; ji < 6; ji++ {
			ry := 360 + ji*68
			c.textL(deLabels[ji], float64(x0+38), float64(ry), 22, true, deJCols[ji])
			c.textR(formatWithCommas(p.Counts[ji]), float64(x0+578), float64(ry), 24, true, deWhite)
			bw := int(float64(p.Counts[ji]) / float64(mx) * 420.0)
			c.roundBox(x0+110, ry+34, x0+578, ry+44, 4, color.RGBA{30, 38, 58, 220}, color.RGBA{}, 0)
			if bw > 4 {
				c.roundBox(x0+110, ry+34, x0+110+bw, ry+44, 4, deJCols[ji], color.RGBA{}, 0)
			}
		}
		stats := [4][2]string{{"RATIO", fmt.Sprintf("%.2f", p.Ratio)}, {"UR", fmt.Sprintf("%.1f", p.UR)}, {"EARLY", fmt.Sprintf("%d", p.Early)}, {"LATE", fmt.Sprintf("%d", p.Late)}}
		for si, st := range stats {
			sx := x0 + 34 + si*138
			c.roundBox(sx, 804, sx+128, 938, 12, color.RGBA{20, 26, 44, 230}, color.RGBA{65, 82, 118, 120}, 1)
			c.textC(st[0], float64(sx+64), 836, 13, true, deSlate)
			vc := deWhite
			if si < 2 {
				vc = accCol
			}
			c.textC(st[1], float64(sx+64), 892, 24, true, vc)
		}
	}

	// Center Radar Chart
	rcx, rcy, rrad := float64(deW/2), 495.0, 190.0
	c.roundBox(698, 130, 1222, 976, 16, color.RGBA{11, 15, 26, 232}, color.RGBA{80, 102, 142, 150}, 1)
	c.textC("PERFORMANCE TELEMETRY RADAR", rcx, 168, 16, true, deSlate)
	if up := rankUpsetText(d, p1Win); up != "" {
		c.textC(up, rcx, 200, 15, true, deAmber)
	}
	axes := [5]string{"SCORE", "ACCURACY", "MA:PA RATIO", "STABILITY", "MAX COMBO"}
	for _, ring := range []float64{0.25, 0.5, 0.75, 1.0} {
		pts := make([]dePt, 5)
		for i := 0; i < 5; i++ {
			a := -math.Pi/2 + float64(i)*(2*math.Pi/5)
			pts[i] = dePt{rcx + math.Cos(a)*rrad*ring, rcy + math.Sin(a)*rrad*ring}
		}
		al := uint8(110)
		if ring > 0.99 {
			al = 190
		}
		c.polyOutline(pts, color.RGBA{100, 120, 160, al}, 1.5)
	}
	for i, ax := range axes {
		a := -math.Pi/2 + float64(i)*(2*math.Pi/5)
		c.lineAA(rcx, rcy, rcx+math.Cos(a)*rrad, rcy+math.Sin(a)*rrad, color.RGBA{100, 120, 160, 95}, 1.2)
		c.textC(ax, rcx+math.Cos(a)*(rrad+34), rcy+math.Sin(a)*(rrad+26), 13, true, deWhite)
	}
	normPair := func(a, b float64, lower bool) (float64, float64) {
		mx := math.Max(1e-4, math.Max(a, b))
		if lower {
			mn := math.Max(1e-4, math.Min(a, b))
			return clampF(mn/math.Max(1e-4, a), 0.35, 0.96), clampF(mn/math.Max(1e-4, b), 0.35, 0.96)
		}
		return clampF(a/mx*0.95, 0.35, 0.96), clampF(b/mx*0.95, 0.35, 0.96)
	}
	s1, s2 := normPair(float64(d.P1.Score), float64(d.P2.Score), false)
	a1, a2 := clampF((d.P1.Acc-70)/30.0, 0.35, 0.96), clampF((d.P2.Acc-70)/30.0, 0.35, 0.96)
	r1, r2 := normPair(d.P1.Ratio, d.P2.Ratio, false)
	u1, u2 := normPair(d.P1.UR, d.P2.UR, true)
	c1, c2 := normPair(float64(d.P1.MaxCombo), float64(d.P2.MaxCombo), false)
	polyPts := func(vals [5]float64) []dePt {
		pts := make([]dePt, 5)
		for i, v := range vals {
			a := -math.Pi/2 + float64(i)*(2*math.Pi/5)
			pts[i] = dePt{rcx + math.Cos(a)*rrad*v, rcy + math.Sin(a)*rrad*v}
		}
		return pts
	}
	p2Poly := polyPts([5]float64{s2, a2, r2, u2, c2})
	p1Poly := polyPts([5]float64{s1, a1, r1, u1, c1})
	c.polyFill(p2Poly, color.RGBA{255, 99, 132, 72})
	c.polyOutline(p2Poly, deCoral, 2.5)
	c.polyFill(p1Poly, color.RGBA{56, 210, 255, 90})
	c.polyOutline(p1Poly, deCyan, 2.5)

	c.roundBox(740, 745, 946, 785, 8, color.RGBA{56, 210, 255, 35}, deCyan, 1)
	c.textC("● "+d.P1.Name, 843, 765, 14, true, deCyan)
	c.roundBox(974, 745, 1180, 785, 8, color.RGBA{255, 99, 132, 35}, deCoral, 1)
	c.textC("● "+d.P2.Name, 1077, 765, 14, true, deCoral)

	c.roundBox(740, 808, 1180, 942, 12, color.RGBA{18, 24, 40, 240}, color.RGBA{65, 85, 125, 130}, 1)
	c.textC("+"+formatWithCommas(sDiff)+" SCORE LEAD", rcx, 848, 28, true, deEmerald)
	c.textC(fmt.Sprintf("+%.2f%% Acc  •  +%d pp  •  %.1fms UR", aDiff, ppDiff, urDiff), rcx, 898, 15, true, deSlate)
	c.designTag("N7 — Cyber-Broadcast HUD + Skill Radar")
}

// ==============================================================================
// N8: Vinyl Sleeve Beatmap Jacket & Studio Lollipop Delta
// ==============================================================================
func renderDE8(c *deCanvas, d DualEndingData) {
	p1Win, sDiff, _, _, _ := winLoseSides(d)
	// Vinyl disc peeking right
	vx, vy, vr := 470, 260, 178
	c.ellipse(vx, vy, vr, color.RGBA{14, 16, 22, 255}, color.RGBA{90, 102, 130, 200}, 3)
	for _, rr := range []int{156, 136, 114, 92} {
		c.circleRingStroke(vx, vy, rr, 1.2, color.RGBA{255, 255, 255, 26})
	}
	c.ellipse(vx, vy, 58, deAmber, deWhite, 2)
	c.ellipse(vx, vy, 12, color.RGBA{14, 16, 22, 255}, color.RGBA{}, 0)

	c.coverCrop(d.Cover, 74, 78, 364, 364, 18, true)
	c.roundBox(74, 78, 74+364, 78+364, 18, color.RGBA{}, color.RGBA{255, 255, 255, 130}, 2)
	c.textL(d.MapTitle, 74, 466, 27, true, deWhite)
	c.textL(fmt.Sprintf("%s  •  [%s]", d.MapArtist, d.MapVersion), 74, 504, 18, false, deCyan)
	c.textL(fmt.Sprintf("Mapped by %s  •  ★ %.2f  •  %d BPM  •  %s", d.MapCreator, d.SR, d.BPM, d.LengthStr), 74, 534, 15, false, deSlate)

	// Studio Lollipop Delta
	c.roundBox(74, 582, 650, 992, 20, color.RGBA{14, 18, 30, 228}, color.RGBA{72, 92, 132, 140}, 1)
	c.textL("HEAD-TO-HEAD METRIC DELTA (P1 vs P2)", 102, 608, 15, true, deSlate)
	midX := 398
	c.lineAA(float64(midX), 656, float64(midX), 960, color.RGBA{255, 255, 255, 55}, 2)
	deltas := []struct {
		lbl  string
		val  string
		frac float64
		pos  bool
	}{
		{"ACCURACY", fmt.Sprintf("%+.2f%%", d.P1.Acc-d.P2.Acc), clampF((d.P1.Acc-d.P2.Acc)/3.0, -0.95, 0.95), d.P1.Acc >= d.P2.Acc},
		{"PERFORMANCE", fmt.Sprintf("%+d pp", d.P1.PP-d.P2.PP), clampF(float64(d.P1.PP-d.P2.PP)/60.0, -0.95, 0.95), d.P1.PP >= d.P2.PP},
		{"MA : PA RATIO", fmt.Sprintf("%+.2f", d.P1.Ratio-d.P2.Ratio), clampF((d.P1.Ratio-d.P2.Ratio)/0.4, -0.95, 0.95), d.P1.Ratio >= d.P2.Ratio},
		{"UNSTABLE RATE", fmt.Sprintf("%+.2f ms", d.P1.UR-d.P2.UR), clampF((d.P2.UR-d.P1.UR)/25.0, -0.95, 0.95), d.P1.UR <= d.P2.UR},
		{"MAX COMBO", fmt.Sprintf("%+dx", d.P1.MaxCombo-d.P2.MaxCombo), clampF(float64(d.P1.MaxCombo-d.P2.MaxCombo)/500.0, -0.95, 0.95), d.P1.MaxCombo >= d.P2.MaxCombo},
	}
	for di, dl := range deltas {
		ry := 682 + di*58
		c.textL(dl.lbl, 102, float64(ry-10), 14, true, deWhite)
		col := deViolet
		if dl.pos {
			col = deEmerald
		}
		ex := midX + int(dl.frac*135.0)
		c.lineAA(float64(midX), float64(ry), float64(ex), float64(ry), col, 4)
		c.ellipse(ex, ry, 7, col, deWhite, 1)
		c.textR(dl.val, 622, float64(ry-10), 16, true, col)
	}

	for idx, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (idx == 0 && p1Win) || (idx == 1 && !p1Win)
		x0, x1, y0 := 696, deW-64, 78+idx*478
		y1 := y0 + 436
		accC := deViolet
		badge := "RUNNER-UP  -" + formatWithCommas(sDiff)
		if win {
			accC = deEmerald
			badge = "WINNER  +" + formatWithCommas(sDiff)
		}
		c.roundBox(x0, y0, x1, y1, 22, color.RGBA{14, 18, 30, 232}, accC, 2)
		c.roundBox(x0+28, y0+24, x0+240, y0+54, 12, color.RGBA{accC.R, accC.G, accC.B, 42}, accC, 1)
		c.textC(badge, float64(x0+134), float64(y0+39), 13, true, accC)
		c.textR(fmt.Sprintf("Played %s  •  %s", p.Date, d.ScoreMode), float64(x1-30), float64(y0+30), 14, false, deSlate)

		c.avatar(p.Profile, p.Initials, x0+74, y0+126, 44, 3, accC)
		c.flag(p.Profile, x0+146, y0+128, 30, 19)
		c.textL(p.Name, float64(x0+146), float64(y0+82), 34, true, deWhite)
		subX := float64(x0 + 146)
		if p.Profile.Flag != nil {
			subX = float64(x0 + 186)
		}
		c.textL(fmtRank(p), subX, float64(y0+128), 15, true, accC)

		c.gradeRing(x1-92, y0+126, 48, 10, p.Grade, p.Acc, p.GradeCol)
		c.textR(formatWithCommas(p.Score), float64(x1-166), float64(y0+84), 56, true, deWhite)
		c.textR(fmt.Sprintf("%.2f%%  •  %dx  •  %dpp", p.Acc, p.MaxCombo, p.PP), float64(x1-166), float64(y0+150), 20, true, deAmber)
		c.lineAA(float64(x0+28), float64(y0+206), float64(x1-28), float64(y0+206), color.RGBA{255, 255, 255, 32}, 1)

		cw := (x1 - x0 - 56 - 60) / 6
		for ji := 0; ji < 6; ji++ {
			cx0 := x0 + 28 + ji*(cw+12)
			jc := deJCols[ji]
			c.roundBox(cx0, y0+226, cx0+cw, y0+344, 14, color.RGBA{22, 28, 46, 235}, color.RGBA{jc.R, jc.G, jc.B, 100}, 1)
			c.roundBox(cx0+16, y0+236, cx0+cw-16, y0+241, 2, jc, color.RGBA{}, 0)
			c.textC(deLabels[ji], float64(cx0+cw/2), float64(y0+266), 16, true, jc)
			c.textC(formatWithCommas(p.Counts[ji]), float64(cx0+cw/2), float64(y0+308), 28, true, deWhite)
		}
		c.textC(fmt.Sprintf("MA:PA RATIO %.2f   •   UNSTABLE RATE %.2f   •   EARLY %d / LATE %d", p.Ratio, p.UR, p.Early, p.Late), float64((x0+x1)/2), float64(y0+394), 16, true, deSlate)
	}
	c.designTag("N8 — Vinyl Jacket & Studio Delta Monitor")
}

// ==============================================================================
// N9: Telemetry + Strain Lead & Early/Late Tug-of-War
// ==============================================================================
func renderDE9(c *deCanvas, d DualEndingData) {
	p1Win, _, _, _, _ := winLoseSides(d)
	c.roundBox(48, 34, deW-48, 306, 18, color.RGBA{10, 14, 24, 234}, color.RGBA{72, 92, 134, 145}, 1)
	c.textL(fmt.Sprintf("%s — %s  [%s]", d.MapArtist, d.MapTitle, d.MapVersion), 78, 54, 24, true, deWhite)
	c.textR(fmt.Sprintf("Mapped by %s  •  ★ %.2f  •  %dK  •  %s  •  %s", d.MapCreator, d.SR, d.Keys, d.LengthStr, d.ScoreMode), float64(deW-78), 60, 16, true, deCyan)

	gx0, gx1, gy0, gy1 := 78, deW-78, 112, 266
	midY := (gy0+gy1)/2 + 10
	c.roundBox(gx0, gy0, gx1, gy1, 12, color.RGBA{16, 22, 36, 220}, color.RGBA{48, 62, 92, 140}, 1)
	c.lineAA(float64(gx0+12), float64(midY), float64(gx1-12), float64(midY), color.RGBA{255, 255, 255, 55}, 1)
	drawStrainArea(c, d.Strains, gx0+14, gx1-14, gy0+12, midY, color.RGBA{74, 234, 178, 68}, deEmerald)
	drawStrainArea(c, d.Strains, gx0+14, gx1-14, midY+2, gy1-8, color.RGBA{255, 99, 132, 46}, deCoral)
	c.roundBox(gx0+12, gy0+6, gx0+320, gy0+30, 6, color.RGBA{10, 14, 24, 215}, color.RGBA{}, 0)
	c.textL("▲ "+d.P1.Name+" STRAIN TRACE", float64(gx0+20), float64(gy0+10), 12, true, deEmerald)
	c.roundBox(gx0+12, gy1-30, gx0+320, gy1-6, 6, color.RGBA{10, 14, 24, 215}, color.RGBA{}, 0)
	c.textL("▼ "+d.P2.Name+" COMPARISON", float64(gx0+20), float64(gy1-26), 12, true, deCoral)
	c.textL("0:00", float64(gx0), 276, 13, true, deSlate)
	c.textC("FULL BEATMAP INTENSITY TIMELINE", deW/2, 282, 13, true, deSlate)
	c.textR(d.LengthStr, float64(gx1), 276, 13, true, deSlate)

	for side, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (side == 0 && p1Win) || (side == 1 && !p1Win)
		x0 := 48
		accC := deEmerald
		if side == 1 {
			x0 = 1004
			accC = deCoral
		}
		x1 := x0 + 868
		bd := color.RGBA{90, 104, 138, 150}
		if win {
			bd = deEmerald
		}
		c.roundBox(x0, 334, x1, 996, 18, color.RGBA{10, 14, 24, 236}, bd, 2)
		c.avatar(p.Profile, p.Initials, x0+78, 402, 46, 3, accC)
		c.flag(p.Profile, x0+148, 410, 30, 19)
		c.textL(p.Name, float64(x0+148), 362, 34, true, deWhite)
		subX := float64(x0 + 148)
		if p.Profile.Flag != nil {
			subX = float64(x0 + 188)
		}
		c.textL(fmtRank(p), subX, 408, 16, true, accC)
		c.gradeRing(x1-78, 402, 46, 10, p.Grade, p.Acc, p.GradeCol)

		c.roundBox(x0+28, 466, x1-28, 566, 12, color.RGBA{18, 24, 38, 245}, color.RGBA{}, 0)
		c.textL(fmt.Sprintf("%07d", p.Score), float64(x0+48), 482, 58, true, deWhite)
		c.textR(fmt.Sprintf("%.2f%%", p.Acc), float64(x1-48), 482, 40, true, accC)
		c.textR(fmt.Sprintf("%dx MAX COMBO  •  %d PP", p.MaxCombo, p.PP), float64(x1-48), 532, 16, true, deAmber)

		for ji := 0; ji < 6; ji++ {
			colI, rowI := ji%2, ji/2
			bx0 := x0 + 28 + colI*412
			by0 := 588 + rowI*78
			jc := deJCols[ji]
			c.roundBox(bx0, by0, bx0+398, by0+66, 10, color.RGBA{20, 26, 42, 230}, color.RGBA{jc.R, jc.G, jc.B, 90}, 1)
			c.rect(bx0+14, by0+14, bx0+20, by0+52, jc)
			c.textL(deLabels[ji], float64(bx0+34), float64(by0+17), 24, true, jc)
			c.textR(formatWithCommas(p.Counts[ji]), float64(bx0+378), float64(by0+15), 28, true, deWhite)
		}

		totEL := maxInt(1, p.Early+p.Late)
		eFrac := float64(p.Early) / float64(totEL)
		bx0, bx1, by0, by1 := x0+28, x1-28, 840, 868
		splitX := bx0 + int(float64(bx1-bx0)*eFrac)
		c.textL(fmt.Sprintf("◀ EARLY %d", p.Early), float64(bx0), 814, 15, true, color.RGBA{96, 165, 250, 255})
		c.textC("TIMING BIAS", float64((bx0+bx1)/2), 822, 13, true, deSlate)
		c.textR(fmt.Sprintf("LATE %d ▶", p.Late), float64(bx1), 814, 15, true, deAmber)
		if splitX > bx0+8 {
			c.roundBox(bx0, by0, splitX-2, by1, 6, color.RGBA{96, 165, 250, 225}, color.RGBA{}, 0)
		}
		if bx1 > splitX+8 {
			c.roundBox(splitX+2, by0, bx1, by1, 6, deAmber, color.RGBA{}, 0)
		}

		c.roundBox(x0+28, 892, x0+426, 970, 10, color.RGBA{20, 26, 42, 230}, color.RGBA{}, 0)
		c.textL("MA:PA RATIO", float64(x0+48), 918, 15, true, deSlate)
		c.textR(fmt.Sprintf("%.2f", p.Ratio), float64(x0+406), 910, 30, true, deEmerald)

		c.roundBox(x0+442, 892, x1-28, 970, 10, color.RGBA{20, 26, 42, 230}, color.RGBA{}, 0)
		c.textL("UNSTABLE RATE", float64(x0+462), 918, 15, true, deSlate)
		c.textR(fmt.Sprintf("%.2f UR", p.UR), float64(x1-48), 910, 28, true, deCyan)
	}
	c.roundBox(932, 468, 988, 868, 14, color.RGBA{14, 20, 34, 240}, color.RGBA{90, 120, 170, 120}, 1)
	c.textC("VS", deW/2, 668, 24, true, deWhite)
	c.designTag("N9 — Telemetry + Strain Lead & Early/Late Tug-of-War")
}

// ==============================================================================
// N10: Fighting Game KO Verdict + Rank Upset Championship
// ==============================================================================
func renderDE10(c *deCanvas, d DualEndingData) {
	p1Win, sDiff, aDiff, _, _ := winLoseSides(d)
	c.glow(490, 440, 480, color.RGBA{74, 234, 178, 52})
	c.glow(deW-490, 440, 420, color.RGBA{167, 139, 250, 36})

	c.rect(0, 0, deW-1, 114, color.RGBA{8, 10, 18, 228})
	c.polyFill([]dePt{{0, 114}, {1020, 114}, {960, 134}, {0, 134}}, deEmerald)
	c.polyFill([]dePt{{1020, 114}, {float64(deW), 114}, {float64(deW), 128}, {960, 128}}, color.RGBA{100, 116, 150, 170})
	c.textL(d.MapArtist+" - "+d.MapTitle, 64, 26, 30, true, deWhite)
	c.textL(fmt.Sprintf("[%s]   •   Mapped by %s   •   ★ %.2f   •   %dK", d.MapVersion, d.MapCreator, d.SR, d.Keys), 64, 68, 17, false, deCyan)

	if up := rankUpsetText(d, p1Win); up != "" {
		c.roundBox(deW-520, 26, deW-56, 86, 12, color.RGBA{255, 198, 68, 36}, deAmber, 2)
		c.textC("★  "+up+"  ★", float64(deW-288), 56, 18, true, deAmber)
	}

	for side, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (side == 0 && p1Win) || (side == 1 && !p1Win)
		x0, x1 := 56, 936
		if side == 1 {
			x0, x1 = 984, 1864
		}
		topY := 192
		accC := deViolet
		if win {
			topY = 168
			accC = deEmerald
		}
		c.roundBox(x0, topY, x1, 994, 22, color.RGBA{11, 16, 28, 234}, accC, 2)
		if win {
			c.polyFill([]dePt{{float64(x0), float64(topY)}, {float64(x0 + 464), float64(topY)}, {float64(x0 + 428), float64(topY + 56)}, {float64(x0), float64(topY + 56)}}, deEmerald)
			c.textL("SET WINNER   //   1 - 0", float64(x0+28), float64(topY+14), 20, true, color.RGBA{6, 18, 16, 255})
		} else {
			c.polyFill([]dePt{{float64(x1 - 428), float64(topY)}, {float64(x1), float64(topY)}, {float64(x1), float64(topY + 52)}, {float64(x1 - 392), float64(topY + 52)}}, color.RGBA{58, 70, 96, 200})
			c.textR("RUNNER-UP   //   -"+formatWithCommas(sDiff), float64(x1-28), float64(topY+13), 18, true, deCoral)
		}

		c.avatar(p.Profile, p.Initials, x0+116, topY+126, 62, 4, accC)
		c.flag(p.Profile, x0+210, topY+135, 32, 21)
		c.textL(p.Name, float64(x0+210), float64(topY+82), 38, true, deWhite)
		subX := float64(x0 + 210)
		if p.Profile.Flag != nil {
			subX = float64(x0 + 252)
		}
		c.textL(fmtRank(p), subX, float64(topY+134), 18, true, accC)
		c.gradeRing(x1-92, topY+134, 54, 11, p.Grade, p.Acc, p.GradeCol)

		c.roundBox(x0+36, topY+212, x1-36, topY+332, 14, color.RGBA{20, 26, 44, 240}, color.RGBA{accC.R, accC.G, accC.B, 120}, 1)
		c.textL(formatWithCommas(p.Score), float64(x0+60), float64(topY+228), 68, true, deWhite)
		c.textR(fmt.Sprintf("%.2f%%", p.Acc), float64(x1-60), float64(topY+230), 42, true, accC)
		c.textR(fmt.Sprintf("%d PP  •  %dx COMBO", p.PP, p.MaxCombo), float64(x1-60), float64(topY+286), 18, true, deAmber)

		baseJ := topY + 360
		for ji := 0; ji < 6; ji++ {
			ry := baseJ + ji*58
			c.roundBox(x0+36, ry, x0+460, ry+46, 8, color.RGBA{22, 28, 46, 225}, color.RGBA{}, 0)
			c.rect(x0+36, ry, x0+44, ry+46, deJCols[ji])
			c.textL(deLabels[ji], float64(x0+64), float64(ry+8), 24, true, deJCols[ji])
			c.textR(formatWithCommas(p.Counts[ji]), float64(x0+440), float64(ry+6), 28, true, deWhite)
		}
		rx0 := x0 + 484
		items := []struct {
			l, v string
			c    color.RGBA
		}{
			{"MA : PA RATIO", fmt.Sprintf("%.2f", p.Ratio), deEmerald},
			{"UNSTABLE RATE", fmt.Sprintf("%.2f", p.UR), deCyan},
			{"EARLY HITS", fmt.Sprintf("%d", p.Early), color.RGBA{96, 165, 250, 255}},
			{"LATE HITS", fmt.Sprintf("%d", p.Late), deAmber},
		}
		for ii, it := range items {
			iy := baseJ + ii*88
			c.roundBox(rx0, iy, x1-36, iy+74, 10, color.RGBA{22, 28, 46, 225}, color.RGBA{65, 82, 118, 110}, 1)
			c.textL(it.l, float64(rx0+18), float64(iy+12), 13, true, deSlate)
			c.textL(it.v, float64(rx0+18), float64(iy+34), 26, true, it.c)
		}
	}

	c.roundBox(deW/2-58, 520, deW/2+58, 636, 24, color.RGBA{10, 14, 24, 252}, deAmber, 3)
	c.textC("K.O.", deW/2, 560, 30, true, deAmber)
	c.textC(fmt.Sprintf("+%.2f%%", aDiff), deW/2, 604, 16, true, deEmerald)
	c.designTag("N10 — Fighting Game KO Verdict + Rank Upset")
}

// ==============================================================================
// N11: Modular Bento Grid Dashboard
// ==============================================================================
func renderDE11(c *deCanvas, d DualEndingData) {
	p1Win, sDiff, aDiff, ppDiff, urDiff := winLoseSides(d)
	tile := func(x0, y0, x1, y1 int, bd color.RGBA, lw int) {
		c.roundBox(x0, y0, x1, y1, 24, color.RGBA{14, 18, 30, 232}, bd, lw)
	}

	// Top Left & Right Hero Bento Tiles
	for side, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (side == 0 && p1Win) || (side == 1 && !p1Win)
		x0 := 48
		if side == 1 {
			x0 = 1252
		}
		x1 := x0 + 620
		bd := color.RGBA{90, 108, 148, 150}
		lw := 1
		accC := deCoral
		badge := fmt.Sprintf("P%d  •  -%s", side+1, formatWithCommas(sDiff))
		if win {
			bd = deEmerald
			lw = 2
			accC = deEmerald
			badge = fmt.Sprintf("P%d  •  WINNER", side+1)
		}
		tile(x0, 44, x1, 566, bd, lw)
		c.roundBox(x0+28, 72, x0+210, 102, 12, color.RGBA{accC.R, accC.G, accC.B, 38}, accC, 1)
		c.textC(badge, float64(x0+119), 87, 13, true, accC)

		c.avatar(p.Profile, p.Initials, x0+76, 166, 48, 3, accC)
		c.flag(p.Profile, x0+148, 174, 30, 19)
		c.textL(p.Name, float64(x0+148), 128, 32, true, deWhite)
		subX := float64(x0 + 148)
		if p.Profile.Flag != nil {
			subX = float64(x0 + 188)
		}
		c.textL(fmtRank(p), subX, 174, 15, true, accC)
		c.gradeRing(x1-82, 166, 46, 10, p.Grade, p.Acc, p.GradeCol)

		c.textL(formatWithCommas(p.Score), float64(x0+28), 256, 70, true, deWhite)
		accTxtC := color.RGBA{205, 218, 240, 255}
		if win {
			accTxtC = deEmerald
		}
		c.textL(fmt.Sprintf("%.2f%% Accuracy", p.Acc), float64(x0+30), 344, 28, true, accTxtC)

		quads := [4][2]string{{"PP", fmt.Sprintf("%dpp", p.PP)}, {"COMBO", fmt.Sprintf("%dx", p.MaxCombo)}, {"UR", fmt.Sprintf("%.1f", p.UR)}, {"RATIO", fmt.Sprintf("%.2f", p.Ratio)}}
		for si, q := range quads {
			sx := x0 + 28 + si*144
			c.roundBox(sx, 412, sx+132, 534, 16, color.RGBA{22, 28, 46, 235}, color.RGBA{}, 0)
			c.textC(q[0], float64(sx+66), 442, 13, true, deSlate)
			vc := deWhite
			if si == 0 {
				vc = deAmber
			}
			c.textC(q[1], float64(sx+66), 494, 25, true, vc)
		}
	}

	// Center Map & Winning Margin Bento
	tile(688, 44, 1232, 566, color.RGBA{82, 100, 138, 150}, 1)
	c.coverCrop(d.Cover, 706, 62, 508, 196, 16, false)
	c.roundBox(706, 62, 1214, 258, 16, color.RGBA{8, 12, 22, 175}, color.RGBA{}, 0)
	c.textC(d.MapTitle, deW/2, 138, 22, true, deWhite)
	c.textC(fmt.Sprintf("%s  •  [%s]", d.MapArtist, d.MapVersion), deW/2, 178, 16, true, deCyan)
	c.textC(fmt.Sprintf("★ %.2f  •  %dK  •  Mapped by %s", d.SR, d.Keys, d.MapCreator), deW/2, 214, 14, false, deWhite)

	c.textC("WINNING MARGIN", deW/2, 304, 13, true, deSlate)
	c.textC("+"+formatWithCommas(sDiff), deW/2, 354, 54, true, deEmerald)
	c.textC(fmt.Sprintf("+%.2f%% ACC   •   +%d PP", aDiff, ppDiff), deW/2, 408, 18, true, deWhite)

	c.roundBox(718, 444, 1202, 536, 16, color.RGBA{22, 28, 46, 235}, color.RGBA{}, 0)
	if d.P1.Profile.GlobalRank > 0 && d.P2.Profile.GlobalRank > 0 {
		c.textC("GLOBAL RANKS", 816, 474, 13, true, deAmber)
		c.textC(fmt.Sprintf("#%s vs #%s", osuapi.FormatWithCommas(d.P1.Profile.GlobalRank), osuapi.FormatWithCommas(d.P2.Profile.GlobalRank)), 816, 504, 16, true, deWhite)
	} else {
		c.textC("PLAYERS", 816, 474, 13, true, deAmber)
		c.textC("P1 vs P2", 816, 504, 16, true, deWhite)
	}
	c.lineAA(934, 458, 934, 522, color.RGBA{255, 255, 255, 35}, 1)
	c.textC("RULESET", 1070, 474, 13, true, deSlate)
	c.textC(fmt.Sprintf("%s • %s • %d BPM", d.ScoreMode, d.LengthStr, d.BPM), 1070, 504, 15, true, deCyan)

	// Bottom Matrix Tile
	tile(48, 586, 1232, 1016, color.RGBA{64, 78, 110, 130}, 1)
	c.textL("JUDGEMENT COMPARISON MATRIX", 78, 610, 16, true, deSlate)
	c.textR(d.P1.Name+"  vs  "+d.P2.Name, 1202, 612, 15, true, deEmerald)
	cwM := (1184 - 60 - 5*14) / 6
	for ji := 0; ji < 6; ji++ {
		bx0 := 78 + ji*(cwM+14)
		jc := deJCols[ji]
		c.roundBox(bx0, 650, bx0+cwM, 988, 16, color.RGBA{20, 26, 44, 235}, color.RGBA{jc.R, jc.G, jc.B, 100}, 1)
		c.roundBox(bx0+18, 666, bx0+cwM-18, 672, 3, jc, color.RGBA{}, 0)
		c.textC(deLabels[ji], float64(bx0+cwM/2), 704, 20, true, jc)
		c.textC("P1", float64(bx0+cwM/2), 746, 12, true, deEmerald)
		c.textC(formatWithCommas(d.P1.Counts[ji]), float64(bx0+cwM/2), 782, 30, true, deWhite)
		c.lineAA(float64(bx0+24), 830, float64(bx0+cwM-24), 830, color.RGBA{255, 255, 255, 30}, 1)
		c.textC("P2", float64(bx0+cwM/2), 862, 12, true, deCoral)
		c.textC(formatWithCommas(d.P2.Counts[ji]), float64(bx0+cwM/2), 898, 30, true, color.RGBA{200, 214, 236, 255})
		diff := d.P1.Counts[ji] - d.P2.Counts[ji]
		dc := deSlate
		if (ji < 2 && diff > 0) || (ji == 5 && diff < 0) {
			dc = deEmerald
		}
		c.textC(fmt.Sprintf("%+d", diff), float64(bx0+cwM/2), 950, 15, true, dc)
	}

	// Bottom Timing & Consistency Tile
	tile(1252, 586, 1872, 1016, color.RGBA{64, 78, 110, 130}, 1)
	c.textL("TIMING & CONSISTENCY BENTO", 1282, 610, 16, true, deSlate)
	mcW, mcSub := d.P1.MaxCombo, "P1 Combo Lead"
	if d.P2.MaxCombo > d.P1.MaxCombo {
		mcW, mcSub = d.P2.MaxCombo, "P2 Combo Lead"
	}
	boxes := [4]struct {
		l, v, s string
		c       color.RGBA
	}{
		{"P1 EARLY / LATE", fmt.Sprintf("%d  /  %d", d.P1.Early, d.P1.Late), fmt.Sprintf("Ratio %.2f", d.P1.Ratio), deCyan},
		{"P2 EARLY / LATE", fmt.Sprintf("%d  /  %d", d.P2.Early, d.P2.Late), fmt.Sprintf("Ratio %.2f", d.P2.Ratio), deCoral},
		{"UR ADVANTAGE", fmt.Sprintf("%.2f UR", math.Min(d.P1.UR, d.P2.UR)), fmt.Sprintf("%.2f UR Delta", math.Abs(urDiff)), deEmerald},
		{"HIGHEST COMBO", fmt.Sprintf("%dx", mcW), mcSub, deAmber},
	}
	for bi, bx := range boxes {
		colI, rowI := bi%2, bi/2
		bx0 := 1282 + colI*288
		by0 := 650 + rowI*176
		c.roundBox(bx0, by0, bx0+272, by0+158, 16, color.RGBA{20, 26, 44, 235}, color.RGBA{bx.c.R, bx.c.G, bx.c.B, 95}, 1)
		c.textL(bx.l, float64(bx0+20), float64(by0+20), 13, true, deSlate)
		c.textL(bx.v, float64(bx0+20), float64(by0+56), 30, true, bx.c)
		c.textL(bx.s, float64(bx0+20), float64(by0+112), 14, false, deWhite)
	}
	c.designTag("N11 — Modular Bento Grid Dashboard")
}

// ==============================================================================
// N12: Holographic Collector Trading Cards Duel
// ==============================================================================
func renderDE12(c *deCanvas, d DualEndingData) {
	p1Win, sDiff, _, _, _ := winLoseSides(d)
	c.glow(560, 480, 440, color.RGBA{56, 210, 255, 52})
	c.glow(deW-560, 500, 420, color.RGBA{167, 139, 250, 44})

	winName := d.P1.Name
	if !p1Win {
		winName = d.P2.Name
	}
	c.roundBox(390, 28, deW-390, 104, 38, color.RGBA{10, 14, 24, 236}, color.RGBA{110, 231, 183, 180}, 2)
	c.textC(fmt.Sprintf("▶  %s - %s  [%s]", d.MapArtist, d.MapTitle, d.MapVersion), deW/2, 52, 20, true, deWhite)
	c.textC(fmt.Sprintf("★ %.2f  •  %dK  •  Mapped by %s  •  WINNER: %s (+%s)", d.SR, d.Keys, d.MapCreator, winName, formatWithCommas(sDiff)), deW/2, 82, 14, true, deEmerald)

	const cw, ch = 610, 818
	for side, p := range [2]PlayerEndStats{d.P1, d.P2} {
		win := (side == 0 && p1Win) || (side == 1 && !p1Win)
		x0, y0 := 270, 158
		if side == 1 {
			x0 = 1040
		}
		if win {
			y0 = 134
		}
		x1, y1 := x0+cw, y0+ch
		edge1, edge2, tag := deViolet, deCoral, "CHALLENGER FOIL"
		bw := 2
		if win {
			edge1, edge2, tag = deCyan, deEmerald, "CHAMPION FOIL"
			bw = 3
		}
		c.roundBox(x0+12, y0+16, x1+12, y1+16, 28, color.RGBA{0, 0, 0, 155}, color.RGBA{}, 0)
		c.roundBox(x0, y0, x1, y1, 26, color.RGBA{12, 16, 28, 242}, edge1, bw)
		c.roundBox(x0+18, y0+16, x1-18, y0+28, 6, edge1, color.RGBA{}, 0)

		c.coverCrop(d.Cover, x0+18, y0+40, cw-36, 164, 18, false)
		c.roundBox(x0+18, y0+40, x1-18, y0+204, 18, color.RGBA{10, 14, 24, 155}, color.RGBA{}, 0)
		c.roundBox(x0+34, y0+54, x0+200, y0+80, 10, color.RGBA{10, 14, 24, 210}, edge2, 1)
		c.textC(tag, float64(x0+117), float64(y0+67), 12, true, edge2)
		if p.Profile.GlobalRank > 0 {
			c.textR("RANK #"+osuapi.FormatWithCommas(p.Profile.GlobalRank), float64(x1-36), float64(y0+56), 16, true, deAmber)
		}

		c.avatar(p.Profile, p.Initials, x0+84, y0+142, 48, 3, edge1)
		c.flag(p.Profile, x0+150, y0+156, 28, 18)
		c.textL(p.Name, float64(x0+150), float64(y0+114), 30, true, deWhite)
		subX := float64(x0 + 150)
		if p.Profile.Flag != nil {
			subX = float64(x0 + 188)
		}
		c.textL(fmtRank(p), subX, float64(y0+156), 14, true, edge2)

		c.roundBox(x0+24, y0+224, x1-24, y0+356, 18, color.RGBA{20, 26, 44, 236}, color.RGBA{edge1.R, edge1.G, edge1.B, 125}, 1)
		c.textL("FINAL SCORE", float64(x0+46), float64(y0+236), 12, true, deSlate)
		c.textL(formatWithCommas(p.Score), float64(x0+46), float64(y0+258), 58, true, deWhite)
		c.gradeRing(x1-84, y0+290, 44, 9, p.Grade, p.Acc, p.GradeCol)

		pills := [3]struct {
			l, v string
			c    color.RGBA
		}{
			{"ACCURACY", fmt.Sprintf("%.2f%%", p.Acc), edge2},
			{"MAX COMBO", fmt.Sprintf("%dx", p.MaxCombo), deAmber},
			{"PERFORMANCE", fmt.Sprintf("%d pp", p.PP), deCyan},
		}
		pw := (cw - 48 - 20) / 3
		for pi, pl := range pills {
			px0 := x0 + 24 + pi*(pw+10)
			c.roundBox(px0, y0+372, px0+pw, y0+452, 14, color.RGBA{20, 26, 44, 230}, color.RGBA{}, 0)
			c.textC(pl.l, float64(px0+pw/2), float64(y0+394), 12, true, deSlate)
			c.textC(pl.v, float64(px0+pw/2), float64(y0+426), 23, true, pl.c)
		}

		tot := 0
		for _, v := range p.Counts {
			tot += v
		}
		if tot < 1 {
			tot = 1
		}
		for ji := 0; ji < 6; ji++ {
			ry := y0 + 474 + ji*40
			jc := deJCols[ji]
			c.textL(deLabels[ji], float64(x0+30), float64(ry), 18, true, jc)
			bwBar := int(float64(p.Counts[ji]) / float64(tot) * 330.0)
			if bwBar < 8 {
				bwBar = 8
			}
			c.roundBox(x0+90, ry+8, x0+440, ry+20, 5, color.RGBA{28, 36, 56, 220}, color.RGBA{}, 0)
			c.roundBox(x0+90, ry+8, x0+90+bwBar, ry+20, 5, jc, color.RGBA{}, 0)
			c.textR(formatWithCommas(p.Counts[ji]), float64(x1-30), float64(ry), 19, true, deWhite)
		}

		c.lineAA(float64(x0+28), float64(y1-92), float64(x1-28), float64(y1-92), color.RGBA{255, 255, 255, 35}, 1)
		c.textC(fmt.Sprintf("RATIO %.2f   •   %.2f UR   •   EARLY %d / LATE %d", p.Ratio, p.UR, p.Early, p.Late), float64(x0+cw/2), float64(y1-62), 15, true, edge2)
		c.textC(fmt.Sprintf("RECORDED %s   •   MAVIER FOIL EDITION", p.Date), float64(x0+cw/2), float64(y1-30), 12, true, deSlate)
	}
	c.ellipse(deW/2, 540, 54, color.RGBA{10, 14, 24, 250}, deAmber, 3)
	c.textC("VS", deW/2, 540, 28, true, deAmber)
	c.designTag("N12 — Holographic Trading Card Duel")
}

func clampF(v, lo, hi float64) float64 {
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}
func maxInt(a, b int) int {
	if a > b {
		return a
	}
	return b
}
func minInt(a, b int) int {
	if a < b {
		return a
	}
	return b
}
