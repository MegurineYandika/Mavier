package skin

import (
	"archive/zip"
	"bytes"
	"image"
	"image/color"
	"image/draw"
	_ "image/jpeg"
	_ "image/png"
	"io"
	"io/fs"
	"math"
	"os"
	"path/filepath"
	"strconv"
	"strings"

	xdraw "golang.org/x/image/draw"
	"golang.org/x/image/font"
	"golang.org/x/image/font/opentype"
	"golang.org/x/image/math/fixed"
)

type ManiaLayout struct {
	Keys           int
	ColumnWidths   []float64
	ColumnSpacings []float64
	ColumnStart             float64
	HitPosition             float64
	LightPosition           float64
	ComboPosition           float64
	ScorePosition           float64
	ColumnLineWidth         float64
	KeysUnderNotes          bool
	UpsideDown     bool
	JudgementLine  bool
	BarlineHeight           float64
	WidthForNoteHeightScale float64
	ColourBarline           color.RGBA
	ColumnColors   []color.RGBA
}

type SkinTextures struct {
	Layout     ManiaLayout
	KeyUp         []*image.RGBA
	KeyDown       []*image.RGBA
	KeyUpLogicalH []float64
	KeyDnLogicalH []float64
	Note          []*image.RGBA
	NoteHead   []*image.RGBA
	NoteBody      []*image.RGBA
	NoteTail      []*image.RGBA
	BodyHasTopCap []bool
	Judgements    map[string]*image.RGBA
	StageLeft  *image.RGBA
	StageRight *image.RGBA
	StageHint  *image.RGBA
	StageLight *image.RGBA
	LightingN  *image.RGBA
}

func defaultPalette(keys int) []color.RGBA {
	cyan := color.RGBA{90, 210, 255, 255}
	pink := color.RGBA{255, 110, 190, 255}
	gold := color.RGBA{255, 210, 75, 255}
	white := color.RGBA{235, 240, 250, 255}
	palettes := map[int][]color.RGBA{
		4:  {white, cyan, cyan, white},
		5:  {white, cyan, gold, cyan, white},
		6:  {white, cyan, white, white, cyan, white},
		7:  {white, cyan, white, gold, white, cyan, white},
		8:  {gold, white, cyan, white, white, cyan, white, gold},
		9:  {white, cyan, white, pink, gold, pink, white, cyan, white},
		10: {gold, white, cyan, white, pink, pink, white, cyan, white, gold},
	}
	if p, ok := palettes[keys]; ok {
		return p
	}
	out := make([]color.RGBA, keys)
	for i := 0; i < keys; i++ {
		if i%2 == 1 {
			out[i] = cyan
		} else {
			out[i] = white
		}
	}
	return out
}

func parseRGBA(text string, def color.RGBA) color.RGBA {
	var vals []uint8
	for _, p := range strings.Split(text, ",") {
		p = strings.TrimSpace(p)
		if p == "" {
			continue
		}
		fv, err := strconv.ParseFloat(p, 64)
		if err != nil {
			continue
		}
		if fv < 0 {
			fv = 0
		} else if fv > 255 {
			fv = 255
		}
		vals = append(vals, uint8(fv))
	}
	if len(vals) < 3 {
		return def
	}
	a := uint8(255)
	if len(vals) >= 4 {
		a = vals[3]
	}
	return color.RGBA{vals[0], vals[1], vals[2], a}
}

func parseFloatList(text string, count int, def float64) []float64 {
	var vals []float64
	for _, p := range strings.Split(text, ",") {
		p = strings.TrimSpace(p)
		if p == "" {
			continue
		}
		if fv, err := strconv.ParseFloat(p, 64); err == nil {
			vals = append(vals, fv)
		}
	}
	for len(vals) < count {
		if len(vals) > 0 {
			vals = append(vals, vals[len(vals)-1])
		} else {
			vals = append(vals, def)
		}
	}
	return vals[:count]
}

type skinArchive struct {
	zipReader *zip.ReadCloser
	zipFiles  map[string]*zip.File
	dirFiles  map[string]string
	imgCache  map[string]*image.RGBA
}

func openSkinArchive(skinPath string) *skinArchive {
	sa := &skinArchive{
		zipFiles: make(map[string]*zip.File),
		dirFiles: make(map[string]string),
		imgCache: make(map[string]*image.RGBA),
	}
	if skinPath == "" {
		return sa
	}
	info, err := os.Stat(skinPath)
	if err != nil {
		return sa
	}
	if !info.IsDir() {
		ext := strings.ToLower(filepath.Ext(skinPath))
		if ext == ".osk" || ext == ".zip" {
			if zr, err := zip.OpenReader(skinPath); err == nil {
				sa.zipReader = zr
				for _, f := range zr.File {
					norm := strings.ToLower(strings.TrimPrefix(strings.ReplaceAll(f.Name, "\\", "/"), "./"))
					sa.zipFiles[norm] = f
				}
			}
		}
		return sa
	}
	_ = filepath.WalkDir(skinPath, func(p string, d fs.DirEntry, err error) error {
		if err != nil || d.IsDir() {
			return nil
		}
		rel, err := filepath.Rel(skinPath, p)
		if err != nil {
			return nil
		}
		norm := strings.ToLower(filepath.ToSlash(rel))
		sa.dirFiles[norm] = p
		return nil
	})
	return sa
}

func (sa *skinArchive) close() {
	if sa.zipReader != nil {
		_ = sa.zipReader.Close()
	}
}

func (sa *skinArchive) readBytes(relPath string) []byte {
	norm := strings.ToLower(strings.TrimPrefix(strings.ReplaceAll(relPath, "\\", "/"), "./"))
	if f, ok := sa.zipFiles[norm]; ok {
		rc, err := f.Open()
		if err != nil {
			return nil
		}
		defer rc.Close()
		b, _ := io.ReadAll(rc)
		return b
	}
	if full, ok := sa.dirFiles[norm]; ok {
		b, _ := os.ReadFile(full)
		return b
	}
	return nil
}

func ToNRGBAAsRGBA(src image.Image) *image.RGBA {
	b := src.Bounds()
	dst := image.NewRGBA(image.Rect(0, 0, b.Dx(), b.Dy()))
	// Copy raw non-premultiplied or standard RGBA cleanly
	switch im := src.(type) {
	case *image.NRGBA:
		for y := 0; y < b.Dy(); y++ {
			copy(dst.Pix[y*dst.Stride:y*dst.Stride+b.Dx()*4], im.Pix[(b.Min.Y+y-im.Rect.Min.Y)*im.Stride+(b.Min.X-im.Rect.Min.X)*4:])
		}
		return dst
	case *image.RGBA:
		draw.Draw(dst, dst.Bounds(), im, b.Min, draw.Src)
		return dst
	default:
		for y := 0; y < b.Dy(); y++ {
			for x := 0; x < b.Dx(); x++ {
				c := color.NRGBAModel.Convert(src.At(b.Min.X+x, b.Min.Y+y)).(color.NRGBA)
				off := y*dst.Stride + x*4
				dst.Pix[off+0] = c.R
				dst.Pix[off+1] = c.G
				dst.Pix[off+2] = c.B
				dst.Pix[off+3] = c.A
			}
		}
		return dst
	}
}

func resizeRGBA(src *image.RGBA, nw, nh int) *image.RGBA {
	if nw < 1 {
		nw = 1
	}
	if nh < 1 {
		nh = 1
	}
	dst := image.NewRGBA(image.Rect(0, 0, nw, nh))
	xdraw.BiLinear.Scale(dst, dst.Bounds(), src, src.Bounds(), xdraw.Src, nil)
	return dst
}

func (sa *skinArchive) loadImage(baseName string, maxW, maxH int) *image.RGBA {
	if baseName == "" {
		return nil
	}
	clean := strings.TrimSpace(strings.ReplaceAll(baseName, "\\", "/"))
	if strings.HasSuffix(strings.ToLower(clean), ".png") {
		clean = clean[:len(clean)-4]
	}
	cacheKey := strings.ToLower(clean)
	if cached, ok := sa.imgCache[cacheKey]; ok {
		return cached
	}
	candidates := []string{clean + "@2x.png", clean + ".png"}
	for _, cand := range candidates {
		raw := sa.readBytes(cand)
		if raw == nil {
			continue
		}
		img, _, err := image.Decode(bytes.NewReader(raw))
		if err != nil {
			continue
		}
		rgba := ToNRGBAAsRGBA(img)
		w := rgba.Bounds().Dx()
		h := rgba.Bounds().Dy()
		if w > maxW || h > maxH {
			scale := math.Min(float64(maxW)/float64(w), float64(maxH)/float64(h))
			nw := int(math.Max(1, math.Round(float64(w)*scale)))
			nh := int(math.Max(1, math.Round(float64(h)*scale)))
			if h > w*8 && w <= maxW {
				nw = w
				nh = maxH
			}
			rgba = resizeRGBA(rgba, nw, nh)
		}
		sa.imgCache[cacheKey] = rgba
		return rgba
	}
	sa.imgCache[cacheKey] = nil
	return nil
}

func flipVerticalRGBA(src *image.RGBA) *image.RGBA {
	if src == nil {
		return nil
	}
	w, h := src.Bounds().Dx(), src.Bounds().Dy()
	dst := image.NewRGBA(image.Rect(0, 0, w, h))
	rowBytes := w * 4
	for y := 0; y < h; y++ {
		srcOff := (h - 1 - y) * src.Stride
		dstOff := y * dst.Stride
		copy(dst.Pix[dstOff:dstOff+rowBytes], src.Pix[srcOff:srcOff+rowBytes])
	}
	return dst
}

func (sa *skinArchive) loadImageInfo(baseName string, maxW, maxH int) (*image.RGBA, int, bool) {
	if baseName == "" {
		return nil, 0, false
	}
	clean := strings.TrimSpace(strings.ReplaceAll(baseName, "\\", "/"))
	if strings.HasSuffix(strings.ToLower(clean), ".png") {
		clean = clean[:len(clean)-4]
	}
	candidates := []struct {
		name string
		is2x bool
	}{{clean + "@2x.png", true}, {clean + ".png", false}}
	for _, cand := range candidates {
		raw := sa.readBytes(cand.name)
		if raw == nil {
			continue
		}
		img, _, err := image.Decode(bytes.NewReader(raw))
		if err != nil {
			continue
		}
		rgba := ToNRGBAAsRGBA(img)
		w := rgba.Bounds().Dx()
		h := rgba.Bounds().Dy()
		origH := h
		if w > maxW || h > maxH {
			scale := math.Min(float64(maxW)/float64(w), float64(maxH)/float64(h))
			nw := int(math.Max(1, math.Round(float64(w)*scale)))
			nh := int(math.Max(1, math.Round(float64(h)*scale)))
			if h > w*8 && w <= maxW {
				nw = w
				nh = maxH
			}
			rgba = resizeRGBA(rgba, nw, nh)
		}
		return rgba, origH, cand.is2x
	}
	return nil, 0, false
}

func (sa *skinArchive) firstImageInfo(maxW, maxH int, names ...string) (*image.RGBA, int, bool) {
	for _, n := range names {
		if n == "" {
			continue
		}
		if img, oh, is2x := sa.loadImageInfo(n, maxW, maxH); img != nil {
			return img, oh, is2x
		}
	}
	return nil, 0, false
}

func (sa *skinArchive) firstImageSized(maxW, maxH int, names ...string) *image.RGBA {
	for _, n := range names {
		if n == "" {
			continue
		}
		if img := sa.loadImage(n, maxW, maxH); img != nil {
			return img
		}
	}
	return nil
}

func (sa *skinArchive) loadRawImage(baseName string) *image.RGBA {
	if baseName == "" {
		return nil
	}
	clean := strings.TrimSpace(strings.ReplaceAll(baseName, "\\", "/"))
	if strings.HasSuffix(strings.ToLower(clean), ".png") {
		clean = clean[:len(clean)-4]
	}
	for _, cand := range []string{clean + "@2x.png", clean + ".png"} {
		if raw := sa.readBytes(cand); raw != nil {
			if img, _, err := image.Decode(bytes.NewReader(raw)); err == nil {
				return ToNRGBAAsRGBA(img)
			}
		}
	}
	return nil
}

func cropRGBA(src *image.RGBA, y0, y1 int) *image.RGBA {
	b := src.Bounds()
	w := b.Dx()
	if y0 < 0 {
		y0 = 0
	}
	if y1 > b.Dy() {
		y1 = b.Dy()
	}
	h := y1 - y0
	if h < 1 {
		h = 1
	}
	dst := image.NewRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		copy(dst.Pix[y*dst.Stride:y*dst.Stride+w*4], src.Pix[(y0+y)*src.Stride:(y0+y)*src.Stride+w*4])
	}
	return dst
}

func maxAlphaRGBA(src *image.RGBA) uint8 {
	if src == nil {
		return 0
	}
	var mx uint8
	for i := 3; i < len(src.Pix); i += 4 {
		if src.Pix[i] > mx {
			mx = src.Pix[i]
		}
	}
	return mx
}

func (sa *skinArchive) firstImage(names ...string) *image.RGBA {
	return sa.firstImageSized(256, 256, names...)
}

func parseManiaSections(iniText string) map[int]map[string]string {
	blocks := make(map[int]map[string]string)
	inMania := false
	cur := make(map[string]string)

	flush := func() {
		if ks, ok := cur["keys"]; ok {
			if kf, err := strconv.ParseFloat(ks, 64); err == nil {
				cp := make(map[string]string, len(cur))
				for k, v := range cur {
					cp[k] = v
				}
				blocks[int(kf)] = cp
			}
		}
	}

	for _, raw := range strings.Split(iniText, "\n") {
		line := strings.TrimSpace(raw)
		if idx := strings.Index(line, "//"); idx >= 0 {
			line = strings.TrimSpace(line[:idx])
		}
		if line == "" {
			continue
		}
		if strings.HasPrefix(line, "[") && strings.HasSuffix(line, "]") {
			if inMania {
				flush()
			}
			sec := strings.ToLower(strings.TrimSpace(line[1 : len(line)-1]))
			inMania = sec == "mania"
			cur = make(map[string]string)
			continue
		}
		if inMania {
			if idx := strings.IndexByte(line, ':'); idx >= 0 {
				k := strings.ToLower(strings.TrimSpace(line[:idx]))
				v := strings.TrimSpace(line[idx+1:])
				cur[k] = v
			}
		}
	}
	if inMania {
		flush()
	}
	return blocks
}

func fillRoundedRect(img *image.RGBA, x0, y0, x1, y1, radius int, fill, border color.RGBA, borderW int) {
	for y := y0; y <= y1; y++ {
		for x := x0; x <= x1; x++ {
			dx := 0
			dy := 0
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
			isBorder := x < x0+borderW || x > x1-borderW || y < y0+borderW || y > y1-borderW ||
				(dx > 0 && dy > 0 && dist > float64(radius-borderW))
			c := fill
			if isBorder && border.A > 0 {
				c = border
			}
			img.SetRGBA(x, y, c)
		}
	}
}

func makeProceduralNote(c color.RGBA, w, h int, variant string) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	if variant == "body" {
		bodyCol := color.RGBA{uint8(float64(c.R) * 0.72), uint8(float64(c.G) * 0.72), uint8(float64(c.B) * 0.72), 185}
		for y := 0; y < h; y++ {
			for x := 6; x < w-6; x++ {
				col := bodyCol
				if (x >= 10 && x <= 15) || (x >= w-16 && x <= w-11) {
					col = color.RGBA{255, 255, 255, 110}
				}
				img.SetRGBA(x, y, col)
			}
		}
		return img
	}
	if variant == "tail" {
		fillRoundedRect(img, 6, 2, w-7, h-1, 10, color.RGBA{c.R, c.G, c.B, 220}, color.RGBA{255, 255, 255, 220}, 3)
		return img
	}
	fillRoundedRect(img, 4, 2, w-5, h-3, 10, color.RGBA{c.R, c.G, c.B, 245}, color.RGBA{255, 255, 255, 240}, 3)
	fillRoundedRect(img, 12, 7, w-13, h/2, 5, color.RGBA{255, 255, 255, 95}, color.RGBA{}, 0)
	return img
}

func makeProceduralKey(c color.RGBA, pressed bool, w, h int) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	fill := color.RGBA{30, 34, 46, 230}
	outline := color.RGBA{c.R, c.G, c.B, 190}
	if pressed {
		fill = color.RGBA{c.R, c.G, c.B, 230}
		outline = color.RGBA{255, 255, 255, 255}
	}
	fillRoundedRect(img, 3, 6, w-4, h-6, 10, fill, outline, 4)
	barA := uint8(90)
	if pressed {
		barA = 210
	}
	for y := 12; y <= 22; y++ {
		for x := 10; x <= w-11; x++ {
			img.SetRGBA(x, y, color.RGBA{255, 255, 255, barA})
		}
	}
	return img
}

func makeProceduralLighting() *image.RGBA {
	w, h := 128, 128
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			d := math.Hypot(float64(x-64), float64(y-64))
			if d < 56 {
				a := uint8(math.Pow(1.0-d/56.0, 1.8) * 210)
				img.SetRGBA(x, y, color.RGBA{255, 255, 255, a})
			}
		}
	}
	return img
}

func makeProceduralJudgement(label string, col color.RGBA, fontData []byte) *image.RGBA {
	w, h := 280, 96
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	if len(fontData) > 0 {
		if f, err := opentype.Parse(fontData); err == nil {
			if face, err := opentype.NewFace(f, &opentype.FaceOptions{Size: 44, DPI: 72, Hinting: font.HintingFull}); err == nil {
				defer face.Close()
				adv := font.MeasureString(face, label).Ceil()
				x := (w - adv) / 2
				y := (h + 32) / 2
				d := &font.Drawer{Dst: img, Src: image.NewUniform(color.RGBA{0, 0, 0, 200}), Face: face, Dot: fixed.P(x+2, y+3)}
				d.DrawString(label)
				d.Src = image.NewUniform(col)
				d.Dot = fixed.P(x, y)
				d.DrawString(label)
				return img
			}
		}
	}
	fillRoundedRect(img, 40, 22, w-40, h-22, 12, color.RGBA{col.R, col.G, col.B, 220}, color.RGBA{255, 255, 255, 220}, 2)
	return img
}

func LoadSkin(skinPath string, keyCount int, fontData []byte) *SkinTextures {
	sa := openSkinArchive(skinPath)
	defer sa.close()

	var maniaBlocks map[int]map[string]string
	if iniBytes := sa.readBytes("skin.ini"); iniBytes != nil {
		txt := strings.TrimPrefix(string(iniBytes), "\xef\xbb\xbf")
		maniaBlocks = parseManiaSections(txt)
	}
	kv := maniaBlocks[keyCount]
	if kv == nil {
		kv = map[string]string{}
	}

	defColW := 46.0
	if keyCount > 7 {
		defColW = 32.0
	} else if keyCount > 5 {
		defColW = 38.0
	}
	colWidths := parseFloatList(kv["columnwidth"], keyCount, defColW)
	for i := range colWidths {
		if colWidths[i] < 10.0 {
			colWidths[i] = 10.0
		} else if colWidths[i] > 120.0 {
			colWidths[i] = 120.0
		}
	}
	spacingCount := keyCount - 1
	if spacingCount < 0 {
		spacingCount = 0
	}
	colSpacings := parseFloatList(kv["columnspacing"], spacingCount, 0.0)

	totalW := 0.0
	for _, w := range colWidths {
		totalW += w
	}
	for _, s := range colSpacings {
		totalW += s
	}
	colStart := 426.667 - totalW*0.5
	if csStr, ok := kv["columnstart"]; ok && csStr != "" {
		if cs, err := strconv.ParseFloat(csStr, 64); err == nil {
			colStart = cs + (853.333-640.0)*0.5
		}
	}

	hitPos := 402.0
	if hpStr, ok := kv["hitposition"]; ok && hpStr != "" {
		if hp, err := strconv.ParseFloat(hpStr, 64); err == nil {
			hitPos = hp
		}
	}
	if hitPos < 240 {
		hitPos = 240
	} else if hitPos > 480 {
		hitPos = 480
	}
	lightPos := 413.0
	if lpStr, ok := kv["lightposition"]; ok && lpStr != "" {
		if lp, err := strconv.ParseFloat(lpStr, 64); err == nil {
			lightPos = lp
		}
	}
	comboPos := 111.0
	if cpStr, ok := kv["comboposition"]; ok && cpStr != "" {
		if cp, err := strconv.ParseFloat(cpStr, 64); err == nil {
			comboPos = cp
		}
	}
	scorePos := 300.0
	if spStr, ok := kv["scoreposition"]; ok && spStr != "" {
		if sp, err := strconv.ParseFloat(spStr, 64); err == nil {
			scorePos = sp
		}
	}
	colLineWidth := 2.0
	if clwStr, ok := kv["columnlinewidth"]; ok && clwStr != "" {
		parts := strings.Split(clwStr, ",")
		if len(parts) > 0 {
			if clw, err := strconv.ParseFloat(strings.TrimSpace(parts[0]), 64); err == nil && clw >= 0 {
				colLineWidth = clw
			}
		}
	}

	keysUnderNotes := kv["keysundernotes"] != "0"
	upsideDown := kv["upsidedown"] == "1"
	judgementLine := kv["judgementline"] != "0"
	barlineHeight := 1.2
	if bhStr, ok := kv["barlineheight"]; ok && bhStr != "" {
		if bh, err := strconv.ParseFloat(bhStr, 64); err == nil {
			barlineHeight = bh
		}
	}
	widthForNoteH := 0.0
	if wnhStr, ok := kv["widthfornoteheightscale"]; ok && wnhStr != "" {
		if wnh, err := strconv.ParseFloat(wnhStr, 64); err == nil {
			widthForNoteH = wnh
		}
	}
	colourBarline := parseRGBA(kv["colourbarline"], color.RGBA{255, 255, 255, 140})

	palette := defaultPalette(keyCount)
	colColors := make([]color.RGBA, keyCount)
	for i := 0; i < keyCount; i++ {
		colColors[i] = parseRGBA(kv["colour"+strconv.Itoa(i+1)], color.RGBA{15, 18, 26, 215})
	}

	layout := ManiaLayout{
		Keys:           keyCount,
		ColumnWidths:   colWidths,
		ColumnSpacings: colSpacings,
		ColumnStart:             colStart,
		HitPosition:             hitPos,
		LightPosition:           lightPos,
		ComboPosition:           comboPos,
		ScorePosition:           scorePos,
		ColumnLineWidth:         colLineWidth,
		KeysUnderNotes:          keysUnderNotes,
		UpsideDown:     upsideDown,
		JudgementLine:  judgementLine,
		BarlineHeight:           barlineHeight,
		WidthForNoteHeightScale: widthForNoteH,
		ColourBarline:           colourBarline,
		ColumnColors:   colColors,
	}

	st := &SkinTextures{
		Layout:        layout,
		KeyUp:         make([]*image.RGBA, keyCount),
		KeyDown:       make([]*image.RGBA, keyCount),
		KeyUpLogicalH: make([]float64, keyCount),
		KeyDnLogicalH: make([]float64, keyCount),
		Note:          make([]*image.RGBA, keyCount),
		NoteHead:   make([]*image.RGBA, keyCount),
		NoteBody:      make([]*image.RGBA, keyCount),
		NoteTail:      make([]*image.RGBA, keyCount),
		BodyHasTopCap: make([]bool, keyCount),
		Judgements:    make(map[string]*image.RGBA),
	}

	for i := 0; i < keyCount; i++ {
		idxStr := strconv.Itoa(i)
		alt := "1"
		if i%2 == 1 {
			alt = "2"
		}
		pcol := palette[i]

		ku, kuOH, ku2x := sa.firstImageInfo(256, 1024, kv["keyimage"+idxStr], "mania-key"+alt)
		kuLH := math.Max(48.0, 480.0-hitPos)
		if ku == nil {
			ku = makeProceduralKey(pcol, false, 128, 180)
		} else if ku2x {
			kuLH = float64(kuOH) * 0.3125
		} else {
			kuLH = float64(kuOH) * 0.625
		}
		kd, kdOH, kd2x := sa.firstImageInfo(256, 1024, kv["keyimage"+idxStr+"d"], "mania-key"+alt+"D")
		kdLH := math.Max(48.0, 480.0-hitPos)
		if kd == nil {
			kd = makeProceduralKey(pcol, true, 128, 180)
		} else if kd2x {
			kdLH = float64(kdOH) * 0.3125
		} else {
			kdLH = float64(kdOH) * 0.625
		}
		nt := sa.firstImage(kv["noteimage"+idxStr], "mania-note"+alt)
		if nt == nil {
			nt = makeProceduralNote(pcol, 128, 44, "note")
		}
		nh := sa.firstImage(kv["noteimage"+idxStr+"h"])
		if nh == nil {
			nh = nt
		}
		nl, nlOH, _ := sa.firstImageInfo(256, 512, kv["noteimage"+idxStr+"l"], "mania-note"+alt+"L")
		ntail := sa.firstImage(kv["noteimage"+idxStr+"t"], "mania-note"+alt+"T")
		tailExplicit := ntail != nil && maxAlphaRGBA(ntail) >= 8
		bodyHasTopCap := false
		if nl != nil && nlOH > 2048 {
			rawName := kv["noteimage"+idxStr+"l"]
			if rawName == "" {
				rawName = "mania-note" + alt + "L"
			}
			if fullNL := sa.loadRawImage(rawName); fullNL != nil {
				fw, fh := fullNL.Bounds().Dx(), fullNL.Bounds().Dy()
				if fh > 2048 && fw > 0 {
					// Auto-detect exact row where rounded cap transitions to uniform straight body
					refY := fh / 2
					refOff := refY * fullNL.Stride
					capEndY := 256
					if fh/2 < capEndY {
						capEndY = fh / 2
					}
					maxScan := 2048
					if fh-2 < maxScan {
						maxScan = fh - 2
					}
					for y := 0; y < maxScan; y++ {
						rowOff := y * fullNL.Stride
						same := true
						for x := 0; x < fw*4; x++ {
							d := int(fullNL.Pix[rowOff+x]) - int(fullNL.Pix[refOff+x])
							if d < -2 || d > 2 {
								same = false
								break
							}
						}
						if same {
							capEndY = y
							break
						}
					}
					capH := capEndY + 2
					if capH < 16 {
						capH = 16
					}
					if capH > fh/2 {
						capH = fh / 2
					}
					capImg := cropRGBA(fullNL, 0, capH)
					bodyEnd := capH + 64
					if bodyEnd > fh {
						bodyEnd = fh
					}
					bodyImg := cropRGBA(fullNL, capH, bodyEnd)
					if fw > 256 {
						sc := 256.0 / float64(fw)
						capImg = resizeRGBA(capImg, 256, int(math.Max(1, math.Round(float64(capH)*sc))))
						bodyImg = resizeRGBA(bodyImg, 256, int(math.Max(1, math.Round(float64(bodyImg.Bounds().Dy())*sc))))
					}
					nl = bodyImg
					if !tailExplicit {
						ntail = capImg
						bodyHasTopCap = true
					}
				}
			}
		}
		if tailExplicit {
			// LegacyHoldNoteTailPiece flips NoteImage*T vertically in downscroll
			ntail = flipVerticalRGBA(ntail)
		}
		if nl == nil {
			nl = makeProceduralNote(pcol, 128, 64, "body")
		}
		if ntail == nil {
			ntail = flipVerticalRGBA(nh)
		}

		st.KeyUp[i] = ku
		st.KeyDown[i] = kd
		st.KeyUpLogicalH[i] = kuLH
		st.KeyDnLogicalH[i] = kdLH
		st.Note[i] = nt
		st.NoteHead[i] = nh
		st.NoteBody[i] = nl
		st.NoteTail[i] = ntail
		st.BodyHasTopCap[i] = bodyHasTopCap
	}

	jSpecs := []struct {
		key   string
		field string
		def   string
		label string
		col   color.RGBA
	}{
		{"300g", "hit300g", "mania-hit300g", "MAX", color.RGBA{180, 245, 255, 255}},
		{"300", "hit300", "mania-hit300", "300", color.RGBA{255, 225, 100, 255}},
		{"200", "hit200", "mania-hit200", "200", color.RGBA{110, 235, 140, 255}},
		{"100", "hit100", "mania-hit100", "100", color.RGBA{105, 175, 255, 255}},
		{"50", "hit50", "mania-hit50", "50", color.RGBA{220, 150, 255, 255}},
		{"0", "hit0", "mania-hit0", "MISS", color.RGBA{255, 85, 85, 255}},
	}
	for _, js := range jSpecs {
		name := kv[js.field]
		if name == "" {
			name = js.def
		}
		tex := sa.loadImage(name, 256, 256)
		if tex == nil {
			tex = makeProceduralJudgement(js.label, js.col, fontData)
		}
		st.Judgements[js.key] = tex
	}

	st.StageLeft = sa.loadImage(orDefault(kv["stageleft"], "mania-stage-left"), 256, 256)
	st.StageRight = sa.loadImage(orDefault(kv["stageright"], "mania-stage-right"), 256, 256)
	st.StageHint = sa.loadImage(orDefault(kv["stagehint"], "mania-stage-hint"), 256, 256)
	st.StageLight = sa.loadImage(orDefault(kv["stagelight"], "mania-stage-light"), 256, 512)
	if st.StageLight == nil {
		// Smooth vertical gradient fallback (bright at bottom, fading to 0 at top)
		sl := image.NewRGBA(image.Rect(0, 0, 32, 128))
		for y := 0; y < 128; y++ {
			t := float64(y) / 127.0
			a := uint8(math.Round(t * t * 140.0))
			for x := 0; x < 32; x++ {
				sl.SetRGBA(x, y, color.RGBA{130, 215, 255, a})
			}
		}
		st.StageLight = sl
	}
	st.LightingN = sa.loadImage(orDefault(kv["lightingn"], "lightingN"), 256, 256)
	if st.LightingN == nil {
		st.LightingN = makeProceduralLighting()
	}

	return st
}

func orDefault(v, d string) string {
	if v != "" {
		return v
	}
	return d
}
