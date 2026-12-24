package render

import (
	"fmt"
	"image"
	"image/color"
	"image/draw"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/go-gl/gl/v3.3-core/gl"
	"github.com/go-gl/glfw/v3.3/glfw"
	xdraw "golang.org/x/image/draw"
	"golang.org/x/image/font"
	"golang.org/x/image/font/opentype"
	"golang.org/x/image/math/fixed"

	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/config"
	"mavier/go-engine/internal/difficulty"
	"mavier/go-engine/internal/osuapi"
	"mavier/go-engine/internal/replay"
	"mavier/go-engine/internal/simulation"
	"mavier/go-engine/internal/skin"
)

func makeCircularAvatar(src image.Image, name string, size int, accent color.RGBA, boldFont *opentype.Font) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	cx := float64(size) * 0.5
	cy := float64(size) * 0.5
	rOut := cx - 2.0
	rIn := rOut - float64(size)*0.05

	var scaled *image.RGBA
	if src != nil {
		sb := src.Bounds()
		sw, sh := sb.Dx(), sb.Dy()
		if sw > 0 && sh > 0 {
			scaled = image.NewRGBA(image.Rect(0, 0, size, size))
			// Center-crop to square
			side := sw
			if sh < side {
				side = sh
			}
			ox := sb.Min.X + (sw-side)/2
			oy := sb.Min.Y + (sh-side)/2
			xdraw.BiLinear.Scale(scaled, scaled.Bounds(), src, image.Rect(ox, oy, ox+side, oy+side), xdraw.Src, nil)
		}
	}

	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			d := math.Hypot(float64(x)+0.5-cx, float64(y)+0.5-cy)
			if d > rOut+1.0 {
				continue
			}
			off := y*img.Stride + x*4
			if d <= rIn {
				if scaled != nil {
					so := y*scaled.Stride + x*4
					img.Pix[off+0] = scaled.Pix[so+0]
					img.Pix[off+1] = scaled.Pix[so+1]
					img.Pix[off+2] = scaled.Pix[so+2]
					img.Pix[off+3] = 255
				} else {
					img.Pix[off+0] = 24
					img.Pix[off+1] = 30
					img.Pix[off+2] = 46
					img.Pix[off+3] = 255
				}
			} else {
				cov := math.Max(0, math.Min(1, rOut-d+0.5))
				img.Pix[off+0] = accent.R
				img.Pix[off+1] = accent.G
				img.Pix[off+2] = accent.B
				img.Pix[off+3] = uint8(math.Round(255 * cov))
			}
		}
	}

	if scaled == nil && boldFont != nil {
		label := "P"
		trim := strings.TrimSpace(name)
		if len(trim) > 0 {
			rs := []rune(trim)
			if len(rs) >= 2 {
				label = strings.ToUpper(string(rs[:2]))
			} else {
				label = strings.ToUpper(string(rs[0]))
			}
		}
		face, err := opentype.NewFace(boldFont, &opentype.FaceOptions{Size: float64(size) * 0.34, DPI: 72, Hinting: font.HintingFull})
		if err == nil {
			defer face.Close()
			d := &font.Drawer{Dst: img, Src: image.NewUniform(color.RGBA{245, 250, 255, 255}), Face: face}
			w := d.MeasureString(label).Ceil()
			d.Dot = fixed.P((size-w)/2, size/2+int(float64(size)*0.11))
			d.DrawString(label)
		}
	}
	return img
}

func renderTextLabel(txt string, w, h int, fontSize float64, col color.RGBA, align int, fnt *opentype.Font) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	if fnt == nil || txt == "" {
		return img
	}
	face, err := opentype.NewFace(fnt, &opentype.FaceOptions{Size: fontSize, DPI: 72, Hinting: font.HintingFull})
	if err != nil {
		return img
	}
	defer face.Close()

	// Truncate if needed
	d := &font.Drawer{Face: face}
	maxW := w - 8
	runes := []rune(txt)
	if d.MeasureString(txt).Ceil() > maxW {
		for len(runes) > 1 {
			runes = runes[:len(runes)-1]
			cand := string(runes) + "..."
			if d.MeasureString(cand).Ceil() <= maxW {
				txt = cand
				break
			}
		}
	}
	tw := d.MeasureString(txt).Ceil()
	x := 4
	if align == 1 {
		x = (w - tw) / 2
	} else if align == 2 {
		x = w - tw - 4
	}
	y := (h + int(fontSize*0.72)) / 2

	d.Dst = img
	d.Src = image.NewUniform(color.RGBA{0, 0, 0, 190})
	d.Dot = fixed.P(x+2, y+2)
	d.DrawString(txt)

	d.Src = image.NewUniform(col)
	d.Dot = fixed.P(x, y)
	d.DrawString(txt)
	return img
}

func renderCompareTopTrapezoid(meta osuapi.ResolvedMetadata, boldFont, regFont *opentype.Font) *image.RGBA {
	const w, h = 580, 96
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		inset := int(math.Round(float64(y) / float64(h) * 32.0))
		for x := inset; x < w-inset; x++ {
			off := y*img.Stride + x*4
			img.Pix[off+0] = 10
			img.Pix[off+1] = 13
			img.Pix[off+2] = 20
			img.Pix[off+3] = 228
		}
	}
	top := renderTextLabel("\u25B6  "+meta.ArtistUnicode+" - "+meta.TitleUnicode, w-76, 44, 21, color.RGBA{255, 255, 255, 255}, 1, boldFont)
	sub := renderTextLabel(meta.Version, w-96, 36, 17, color.RGBA{210, 224, 245, 240}, 1, regFont)
	draw.Draw(img, image.Rect(38, 12, w-38, 56), top, image.Point{}, draw.Over)
	draw.Draw(img, image.Rect(48, 52, w-48, 88), sub, image.Point{}, draw.Over)
	return img
}

func renderCompareMetaTable(bm *beatmap.Beatmap, meta osuapi.ResolvedMetadata, boldFont, regFont *opentype.Font) *image.RGBA {
	const w, h = 760, 122
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		inset := int(math.Round((1.0 - float64(y)/float64(h)) * 56.0))
		for x := inset; x < w; x++ {
			off := y*img.Stride + x*4
			img.Pix[off+0] = 10
			img.Pix[off+1] = 13
			img.Pix[off+2] = 20
			img.Pix[off+3] = 226
		}
	}
	bpm := 0.0
	for _, tp := range bm.TimingPoints {
		if tp.Uninherited && tp.BeatLength > 0 {
			b := 60000.0 / tp.BeatLength
			if bpm == 0 || b > bpm {
				bpm = b
			}
		}
	}
	lenSec := int(math.Max(0, (bm.LastObjectTime-bm.FirstObjectTime)/1000.0))
	lenStr := fmt.Sprintf("%d:%02d", lenSec/60, lenSec%60)

	cells := []struct {
		lbl string
		val string
		col int
		row int
	}{
		{"Key Count", fmt.Sprintf(": %d", bm.KeyCount), 0, 0},
		{"HP Drain", fmt.Sprintf(": %.1f", bm.HPDrain), 1, 0},
		{"BPM", fmt.Sprintf(": %.0f", bpm), 2, 0},
		{"Star Rating", fmt.Sprintf(": %.2f", meta.StarRating), 0, 1},
		{"Accuracy", fmt.Sprintf(": %.1f", bm.OverallDifficulty), 1, 1},
		{"Length", ": " + lenStr, 2, 1},
	}
	colX := []int{66, 300, 520}
	rowY := []int{18, 66}
	for _, c := range cells {
		ll := renderTextLabel(c.lbl, 128, 34, 17, color.RGBA{200, 212, 232, 230}, 0, regFont)
		vl := renderTextLabel(c.val, 108, 34, 19, color.RGBA{255, 255, 255, 255}, 0, boldFont)
		draw.Draw(img, image.Rect(colX[c.col], rowY[c.row], colX[c.col]+128, rowY[c.row]+34), ll, image.Point{}, draw.Over)
		draw.Draw(img, image.Rect(colX[c.col]+116, rowY[c.row], colX[c.col]+224, rowY[c.row]+34), vl, image.Point{}, draw.Over)
	}
	return img
}

func renderMavierEmblem(size int, boldFont *opentype.Font) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	cx, cy := float64(size)*0.5, float64(size)*0.5
	rOut, rIn := cx-2.0, cx-7.0
	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			d := math.Hypot(float64(x)+0.5-cx, float64(y)+0.5-cy)
			if d > rOut+1.0 {
				continue
			}
			off := y*img.Stride + x*4
			if d <= rIn {
				img.Pix[off+0] = 16
				img.Pix[off+1] = 22
				img.Pix[off+2] = 34
				img.Pix[off+3] = 240
			} else {
				cov := math.Max(0, math.Min(1, rOut-d+0.5))
				img.Pix[off+0] = 240
				img.Pix[off+1] = 245
				img.Pix[off+2] = 255
				img.Pix[off+3] = uint8(math.Round(255 * cov))
			}
		}
	}
	lbl := renderTextLabel("Mavier", size-12, 44, float64(size)*0.19, color.RGBA{245, 250, 255, 255}, 1, boldFont)
	draw.Draw(img, image.Rect(6, (size-44)/2, size-6, (size+44)/2), lbl, image.Point{}, draw.Over)
	return img
}

func drawRoundedFlag(dst *image.RGBA, flag image.Image, dx, dy, fw, fh int) {
	if flag == nil || fw <= 0 || fh <= 0 {
		return
	}
	sb := flag.Bounds()
	if sb.Dx() <= 0 || sb.Dy() <= 0 {
		return
	}
	scaled := image.NewRGBA(image.Rect(0, 0, fw, fh))
	xdraw.BiLinear.Scale(scaled, scaled.Bounds(), flag, sb, xdraw.Src, nil)
	rad := 4.0
	for y := 0; y < fh; y++ {
		if dy+y < 0 || dy+y >= dst.Bounds().Dy() {
			continue
		}
		for x := 0; x < fw; x++ {
			if dx+x < 0 || dx+x >= dst.Bounds().Dx() {
				continue
			}
			// Rounded corners clip + 1px subtle dark outline
			rx, ry := 0.0, 0.0
			if float64(x) < rad {
				rx = rad - float64(x)
			} else if float64(x) > float64(fw-1)-rad {
				rx = float64(x) - (float64(fw-1) - rad)
			}
			if float64(y) < rad {
				ry = rad - float64(y)
			} else if float64(y) > float64(fh-1)-rad {
				ry = float64(y) - (float64(fh-1) - rad)
			}
			if rx > 0 && ry > 0 && math.Hypot(rx, ry) > rad {
				continue
			}
			so := y*scaled.Stride + x*4
			do := (dy+y)*dst.Stride + (dx+x)*4
			sa := float64(scaled.Pix[so+3]) / 255.0
			if sa <= 0 {
				continue
			}
			dst.Pix[do+0] = uint8(float64(scaled.Pix[so+0])*sa + float64(dst.Pix[do+0])*(1-sa))
			dst.Pix[do+1] = uint8(float64(scaled.Pix[so+1])*sa + float64(dst.Pix[do+1])*(1-sa))
			dst.Pix[do+2] = uint8(float64(scaled.Pix[so+2])*sa + float64(dst.Pix[do+2])*(1-sa))
			dst.Pix[do+3] = 255
		}
	}
}

func renderPlayerBannerTag(prof osuapi.PlayerProfile, fallbackName string, w, h int, alignRight bool, boldFont, regFont *opentype.Font) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	name := prof.Username
	if name == "" {
		name = fallbackName
	}
	sub := osuapi.FormatProfileSubline(prof)
	hasSub := sub != ""
	hasFlag := prof.Flag != nil
	const flagW, flagH = 34, 22
	const gap = 10

	if boldFont != nil {
		face, err := opentype.NewFace(boldFont, &opentype.FaceOptions{Size: 26, DPI: 72, Hinting: font.HintingFull})
		if err == nil {
			defer face.Close()
			d := &font.Drawer{Face: face}
			avail := w - 8
			if hasFlag {
				avail -= flagW + gap
			}
			txt := name
			runes := []rune(txt)
			if d.MeasureString(txt).Ceil() > avail {
				for len(runes) > 1 {
					runes = runes[:len(runes)-1]
					cand := string(runes) + "..."
					if d.MeasureString(cand).Ceil() <= avail {
						txt = cand
						break
					}
				}
			}
			tw := d.MeasureString(txt).Ceil()
			topY := 14
			if !hasSub {
				topY = (h - 28) / 2
			}
			textBaseY := topY + 23
			if alignRight {
				textX := w - 4 - tw
				if hasFlag {
					fx := w - 4 - flagW
					fy := topY + 3
					drawRoundedFlag(img, prof.Flag, fx, fy, flagW, flagH)
					textX = fx - gap - tw
				}
				d.Dst = img
				d.Src = image.NewUniform(color.RGBA{0, 0, 0, 195})
				d.Dot = fixed.P(textX+2, textBaseY+2)
				d.DrawString(txt)
				d.Src = image.NewUniform(color.RGBA{255, 255, 255, 255})
				d.Dot = fixed.P(textX, textBaseY)
				d.DrawString(txt)
			} else {
				textX := 4
				if hasFlag {
					fy := topY + 3
					drawRoundedFlag(img, prof.Flag, 4, fy, flagW, flagH)
					textX = 4 + flagW + gap
				}
				d.Dst = img
				d.Src = image.NewUniform(color.RGBA{0, 0, 0, 195})
				d.Dot = fixed.P(textX+2, textBaseY+2)
				d.DrawString(txt)
				d.Src = image.NewUniform(color.RGBA{255, 255, 255, 255})
				d.Dot = fixed.P(textX, textBaseY)
				d.DrawString(txt)
			}
		}
	}

	if hasSub && regFont != nil {
		align := 0
		if alignRight {
			align = 2
		}
		subImg := renderTextLabel(sub, w, 26, 15, color.RGBA{125, 228, 255, 240}, align, regFont)
		draw.Draw(img, image.Rect(0, h-28, w, h-2), subImg, image.Point{}, draw.Over)
	}
	return img
}

func RenderCompareVideo(
	bm *beatmap.Beatmap,
	rep1, rep2 *replay.Replay,
	meta1, meta2 osuapi.ResolvedMetadata,
	prof1, prof2 osuapi.PlayerProfile,
	sk1, sk2 *skin.SkinTextures,
	sim1, sim2 *simulation.SimTimeline,
	mixedPCMBytes []byte,
	regFontData, boldFontData []byte,
	outPath string,
	cfg config.RenderConfig,
	videoStartMapMs float64,
	totalVideoSec float64,
	noAudio bool,
) (RenderStats, error) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()

	width := cfg.Width
	height := cfg.Height
	fps := cfg.FPS
	sRes := float32(height) / 1080.0

	absOut, err := filepath.Abs(outPath)
	if err != nil {
		absOut = outPath
	}
	_ = os.MkdirAll(filepath.Dir(absOut), 0o755)

	regFont, _ := opentype.Parse(regFontData)
	boldFont, _ := opentype.Parse(boldFontData)
	if boldFont == nil {
		boldFont = regFont
	}
	glyphAtlas := BuildHUDGlyphAtlas(boldFontData, 56)
	av1 := makeCircularAvatar(prof1.Avatar, rep1.PlayerName, 84, color.RGBA{245, 250, 255, 255}, boldFont)
	av2 := makeCircularAvatar(prof2.Avatar, rep2.PlayerName, 84, color.RGBA{245, 250, 255, 255}, boldFont)
	p1Tag := renderPlayerBannerTag(prof1, rep1.PlayerName, 410, 74, false, boldFont, regFont)
	p2Tag := renderPlayerBannerTag(prof2, rep2.PlayerName, 410, 74, true, boldFont, regFont)
	topTrap := renderCompareTopTrapezoid(meta1, boldFont, regFont)
	metaTable := renderCompareMetaTable(bm, meta1, boldFont, regFont)
	emblem := renderMavierEmblem(112, boldFont)
	botTitle := renderTextLabel(meta1.ArtistUnicode+" - "+meta1.TitleUnicode, 740, 46, 28, color.RGBA{255, 255, 255, 255}, 0, boldFont)
	botCreator := renderTextLabel("Beatmap by: "+meta1.Creator, 520, 30, 17, color.RGBA{225, 232, 245, 235}, 0, regFont)
	d1Str := rep1.DateString()
	if d1Str == "" {
		d1Str = "P1"
	}
	d2Str := rep2.DateString()
	if d2Str == "" {
		d2Str = "P2"
	}
	date1Img := renderTextLabel(d1Str, 200, 28, 17, color.RGBA{235, 242, 255, 230}, 0, regFont)
	date2Img := renderTextLabel(d2Str, 200, 28, 17, color.RGBA{235, 242, 255, 230}, 2, regFont)

	atlas := NewTextureAtlas(4096, 4096)
	whiteImg := image.NewRGBA(image.Rect(0, 0, 4, 4))
	for i := range whiteImg.Pix {
		whiteImg.Pix[i] = 255
	}
	whiteUV := atlas.Add("white", whiteImg, false)
	glyphUV := atlas.Add("glyphs", glyphAtlas.Image, false)
	av1UV := atlas.Add("av1", av1, false)
	av2UV := atlas.Add("av2", av2, false)
	p1TagUV := atlas.Add("p1tag", p1Tag, false)
	p2TagUV := atlas.Add("p2tag", p2Tag, false)
	topTrapUV := atlas.Add("toptrap", topTrap, false)
	metaTableUV := atlas.Add("metatable", metaTable, false)
	emblemUV := atlas.Add("emblem", emblem, false)
	botTitleUV := atlas.Add("bottitle", botTitle, false)
	botCreatorUV := atlas.Add("botcreator", botCreator, false)
	date1UV := atlas.Add("date1", date1Img, false)
	date2UV := atlas.Add("date2", date2Img, false)

	addSkin := func(prefix string, sk *skin.SkinTextures) {
		for i := 0; i < sk.Layout.Keys; i++ {
			id := strconv.Itoa(i)
			atlas.Add(prefix+"key_up_"+id, sk.KeyUp[i], false)
			atlas.Add(prefix+"key_dn_"+id, sk.KeyDown[i], false)
			atlas.Add(prefix+"note_"+id, sk.Note[i], false)
			atlas.Add(prefix+"head_"+id, sk.NoteHead[i], false)
			atlas.Add(prefix+"body_"+id, sk.NoteBody[i], true)
			atlas.Add(prefix+"tail_"+id, sk.NoteTail[i], false)
		}
		for jk, jim := range sk.Judgements {
			atlas.Add(prefix+"judge_"+jk, jim, false)
		}
	}
	addSkin("p1_", sk1)
	if sk2 != sk1 {
		addSkin("p2_", sk2)
	}
	bgImg := loadBackground(bm, width, height, math.Max(0.25, cfg.BGDim*0.75))

	if err := glfw.Init(); err != nil {
		return RenderStats{}, fmt.Errorf("glfw init: %w", err)
	}
	defer glfw.Terminate()
	glfw.WindowHint(glfw.Visible, glfw.False)
	glfw.WindowHint(glfw.ContextVersionMajor, 3)
	glfw.WindowHint(glfw.ContextVersionMinor, 3)
	glfw.WindowHint(glfw.OpenGLProfile, glfw.OpenGLCoreProfile)
	win, err := glfw.CreateWindow(64, 64, "mavier-compare", nil, nil)
	if err != nil {
		return RenderStats{}, fmt.Errorf("glfw create: %w", err)
	}
	defer win.Destroy()
	win.MakeContextCurrent()
	if err := gl.Init(); err != nil {
		return RenderStats{}, fmt.Errorf("gl init: %w", err)
	}
	gl.Enable(gl.BLEND)
	gl.BlendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA)

	outFBO, _, err := createFBO(width, height, gl.RGBA8, gl.UNSIGNED_BYTE, gl.LINEAR)
	if err != nil {
		return RenderStats{}, err
	}
	gl.BindFramebuffer(gl.FRAMEBUFFER, outFBO)
	gl.Viewport(0, 0, int32(width), int32(height))

	prog, err := createProgram(vertexShaderSrc, fragmentShaderSrc)
	if err != nil {
		return RenderStats{}, err
	}
	gl.UseProgram(prog)
	gl.Uniform2f(gl.GetUniformLocation(prog, gl.Str("u_resolution\x00")), float32(width), float32(height))
	gl.Uniform1i(gl.GetUniformLocation(prog, gl.Str("u_atlas\x00")), 0)

	var atlasTex uint32
	gl.GenTextures(1, &atlasTex)
	gl.ActiveTexture(gl.TEXTURE0)
	gl.BindTexture(gl.TEXTURE_2D, atlasTex)
	gl.TexImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, int32(atlas.Width), int32(atlas.Height), 0, gl.RGBA, gl.UNSIGNED_BYTE, gl.Ptr(atlas.Pix))
	gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR)
	gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR)
	gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE)
	gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE)

	var bgTex uint32
	hasBG := bgImg != nil
	if hasBG {
		gl.GenTextures(1, &bgTex)
		gl.BindTexture(gl.TEXTURE_2D, bgTex)
		gl.TexImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, int32(width), int32(height), 0, gl.RGBA, gl.UNSIGNED_BYTE, gl.Ptr(bgImg.Pix))
		gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR)
		gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR)
	}

	var vao, quadVBO, instVBO uint32
	gl.GenVertexArrays(1, &vao)
	gl.BindVertexArray(vao)
	quadData := []float32{0, 0, 1, 0, 0, 1, 1, 1}
	gl.GenBuffers(1, &quadVBO)
	gl.BindBuffer(gl.ARRAY_BUFFER, quadVBO)
	gl.BufferData(gl.ARRAY_BUFFER, len(quadData)*4, gl.Ptr(quadData), gl.STATIC_DRAW)
	gl.EnableVertexAttribArray(0)
	gl.VertexAttribPointer(0, 2, gl.FLOAT, false, 8, nil)

	const maxInst = 16384
	const stride = 12
	instBuf := make([]float32, maxInst*stride)
	gl.GenBuffers(1, &instVBO)
	gl.BindBuffer(gl.ARRAY_BUFFER, instVBO)
	gl.BufferData(gl.ARRAY_BUFFER, len(instBuf)*4, nil, gl.DYNAMIC_DRAW)
	for attr := uint32(1); attr <= 3; attr++ {
		gl.EnableVertexAttribArray(attr)
		gl.VertexAttribPointer(attr, 4, gl.FLOAT, false, stride*4, gl.PtrOffset(int(attr-1)*16))
		gl.VertexAttribDivisor(attr, 1)
	}

	// Audio temp raw f32le 48kHz stereo (matches audio.BuildMixedPCM + audio.PCMToBytes, music-only!)
	tempAudioPath := ""
	if !noAudio && len(mixedPCMBytes) > 0 {
		tf, err := os.CreateTemp("", "mavier_cmp_*.pcm")
		if err == nil {
			tempAudioPath = tf.Name()
			_, _ = tf.Write(mixedPCMBytes)
			_ = tf.Close()
			defer os.Remove(tempAudioPath)
		}
	}

	ffArgs := []string{
		"-y", "-loglevel", "error",
		"-f", "rawvideo", "-vcodec", "rawvideo", "-pix_fmt", "rgba",
		"-s", fmt.Sprintf("%dx%d", width, height),
		"-r", strconv.Itoa(fps),
		"-i", "-",
	}
	if tempAudioPath != "" {
		ffArgs = append(ffArgs, "-f", "f32le", "-ar", "48000", "-ac", "2", "-i", tempAudioPath)
	}
	ffArgs = append(ffArgs, "-c:v", cfg.Codec, "-preset", "p4")
	if cfg.RC == "cqp" {
		ffArgs = append(ffArgs, "-rc", "constqp", "-qp", strconv.Itoa(cfg.CQ))
	} else {
		ffArgs = append(ffArgs, "-rc", "vbr", "-cq", strconv.Itoa(cfg.CQ), "-b:v", cfg.Bitrate, "-maxrate", cfg.Maxrate)
	}
	ffArgs = append(ffArgs, "-pix_fmt", "yuv420p", "-movflags", "+faststart")
	if tempAudioPath != "" {
		ffArgs = append(ffArgs, "-c:a", "aac", "-b:a", cfg.AudioBitrate, "-shortest")
	} else {
		ffArgs = append(ffArgs, "-an")
	}
	ffArgs = append(ffArgs, absOut)

	cmd := exec.Command("ffmpeg", ffArgs...)
	ffStdin, err := cmd.StdinPipe()
	if err != nil {
		return RenderStats{}, err
	}
	if err := cmd.Start(); err != nil {
		return RenderStats{}, err
	}

	frameLen := width * height * 4
	frameBuf := make([]byte, frameLen)
	writeCh := make(chan []byte, 4)
	poolCh := make(chan []byte, 4)
	for i := 0; i < 4; i++ {
		poolCh <- make([]byte, frameLen)
	}
	var wg sync.WaitGroup
	wg.Add(1)
	go func() {
		defer wg.Done()
		for b := range writeCh {
			_, _ = ffStdin.Write(b)
			poolCh <- b
		}
	}()

	pushInst := func(idx int, x, y, w, h float32, uv UVRect, r, g, b, a float32) int {
		if idx >= maxInst {
			return idx
		}
		o := idx * stride
		instBuf[o+0], instBuf[o+1], instBuf[o+2], instBuf[o+3] = x, y, w, h
		instBuf[o+4], instBuf[o+5], instBuf[o+6], instBuf[o+7] = uv.U0, uv.V0, uv.U1, uv.V1
		instBuf[o+8], instBuf[o+9], instBuf[o+10], instBuf[o+11] = r, g, b, a
		return idx + 1
	}
	gUSpan := glyphUV.U1 - glyphUV.U0
	pushText := func(idx int, txt string, x, y, sc, r, g, b, a float32, alignRight bool) int {
		if alignRight {
			tw := float32(0)
			for _, ch := range txt {
				if gp, ok := glyphAtlas.Glyphs[ch]; ok {
					tw += gp.Advance * sc
				} else {
					tw += 20 * sc
				}
			}
			x -= tw
		}
		gh := float32(glyphAtlas.LineHeight) * sc
		for _, ch := range txt {
			gp, ok := glyphAtlas.Glyphs[ch]
			if !ok {
				x += 20 * sc
				continue
			}
			if ch != ' ' {
				uv := UVRect{
					U0: glyphUV.U0 + gp.U0*gUSpan,
					V0: glyphUV.V0,
					U1: glyphUV.U0 + gp.U1*gUSpan,
					V1: glyphUV.V1,
				}
				idx = pushInst(idx, x, y, gp.Width*sc, gh, uv, r, g, b, a)
			}
			x += gp.Advance * sc
		}
		return idx
	}

	objs := bm.HitObjects
	startTimes := make([]float64, len(objs))
	for i, o := range objs {
		startTimes[i] = o.StartTime
	}
	rate := rep1.Mods.RateMultiplier()
	scrollTimeSpanMs := (11485.0 / math.Max(1.0, cfg.ScrollSpeed)) * rate
	arenaTop := float32(108.0) * sRes
	arenaBot := float32(958.0) * sRes
	arenaH := arenaBot - arenaTop
	pfScaleY := arenaH / 480.0
	scrollScale := arenaH / float32(scrollTimeSpanMs)
	timedDiff1 := difficulty.ComputeTimedDifficulty(bm, rate, meta1.StarRating, 64)
	timedDiff2 := difficulty.ComputeTimedDifficulty(bm, rate, meta2.StarRating, 64)

	var dualEndTex uint32
	hasDualEnd := cfg.EndingDuration > 0 && cfg.EndingDesign != "n0"
	if hasDualEnd {
		endData := BuildDualEndingData(bm, rep1, rep2, meta1, meta2, prof1, prof2, sim1, sim2, timedDiff1.SectionStrains)
		endImg := RenderDualEndingScreen(cfg.EndingDesign, endData, regFontData, boldFontData)
		if endImg != nil {
			gl.GenTextures(1, &dualEndTex)
			gl.BindTexture(gl.TEXTURE_2D, dualEndTex)
			gl.TexImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, int32(endImg.Bounds().Dx()), int32(endImg.Bounds().Dy()), 0, gl.RGBA, gl.UNSIGNED_BYTE, gl.Ptr(endImg.Pix))
			gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR)
			gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR)
			gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE)
			gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE)
		} else {
			hasDualEnd = false
		}
	}

	drawPane := func(idx int, sim *simulation.SimTimeline, rep *replay.Replay, meta osuapi.ResolvedMetadata, sk *skin.SkinTextures, prefix string, td *difficulty.TimedDifficulty, pfCenterX, statsX float32, statsAlignRight bool, tMap float64, paneX0, paneW float32) int {
		k := sk.Layout.Keys
		colW := make([]float32, k)
		var totalW float32
		for i := 0; i < k; i++ {
			lw := float32(sk.Layout.ColumnWidths[i])
			if cfg.ColWidthOverride > 0 {
				lw = float32(cfg.ColWidthOverride)
			}
			cw := lw * pfScaleY
			if cw < 24*sRes {
				cw = 24 * sRes
			}
			colW[i] = cw
			totalW += cw
		}
		// Uniform fit scale only if playfield exceeds half-screen budget (preserves 1:1 aspect ratio!)
		fitScale := float32(1.0)
		maxPFW := float32(580.0) * sRes
		if totalW > maxPFW && totalW > 0 {
			fitScale = maxPFW / totalW
			for i := range colW {
				colW[i] *= fitScale
			}
			totalW = maxPFW
		}
		pfX0 := pfCenterX - totalW*0.5
		colX := make([]float32, k)
		cx := pfX0
		for i := 0; i < k; i++ {
			colX[i] = cx
			cx += colW[i]
		}
		effHitPos := float32(sk.Layout.HitPosition)
		if cfg.HitPosOverride > 0 {
			effHitPos = float32(cfg.HitPosOverride)
		}
		hitY := arenaTop + effHitPos*pfScaleY

		// Lane background
		idx = pushInst(idx, pfX0, arenaTop, totalW, arenaH, whiteUV, 0.01, 0.015, 0.025, float32(cfg.LaneOpacity))
		// Hit line / receptors anchored to bottom of playfield with uniform fitScale (matching Single Mode!)
		keyMask := sim.KeyMaskAt(tMap)
		for i := 0; i < k; i++ {
			id := strconv.Itoa(i)
			relAge := tMap - sim.LastReleaseBefore(i, tMap)
			visPressed := ((keyMask & (1 << i)) != 0) || (relAge >= 0 && relAge < 80.0)
			kuv := atlas.Entries[prefix+"key_up_"+id]
			kh := float32(math.Max(1.0, sk.KeyUpLogicalH[i]*float64(pfScaleY)*float64(fitScale)))
			if visPressed {
				kuv = atlas.Entries[prefix+"key_dn_"+id]
				kh = float32(math.Max(1.0, sk.KeyDnLogicalH[i]*float64(pfScaleY)*float64(fitScale)))
			}
			ky := arenaBot - kh
			idx = pushInst(idx, colX[i], ky, colW[i], kh, kuv, 1, 1, 1, 1)
		}

		// Visible notes culling O(log N)
		curScroll := bm.ScrollAt(tMap)
		minVis := curScroll - scrollTimeSpanMs*0.35
		maxVis := curScroll + scrollTimeSpanMs*1.35
		firstIdx, lastIdx := bm.VisibleScrollRange(minVis, maxVis)
		for i := firstIdx; i < lastIdx; i++ {
			o := objs[i]
			st := sim.ObjectStates[i]
			col := o.Column
			if col < 0 || col >= k {
				continue
			}
			id := strconv.Itoa(col)
			if o.IsHold {
				if st.HasReleaseTime && tMap >= st.ReleaseTime && !st.Dropped {
					continue
				}
				isHolding := st.HasPressTime && tMap >= st.PressTime && (!st.HasReleaseTime || tMap < st.ReleaseTime)
				isHoldingClamped := isHolding && tMap >= o.StartTime
				yHead := hitY - float32(o.StartScroll-curScroll)*scrollScale
				yTail := hitY - float32(o.EndScroll-curScroll)*scrollScale
				if isHoldingClamped {
					yHead = hitY
				}
				huv := atlas.Entries[prefix+"head_"+id]
				buv := atlas.Entries[prefix+"body_"+id]
				tuvBase := atlas.Entries[prefix+"tail_"+id]
				hh := colW[col] / float32(math.Max(0.15, float64(huv.Aspect)))
				th := colW[col] / float32(math.Max(0.15, float64(tuvBase.Aspect)))
				tint := float32(1.0)
				if st.HasMissingTime && tMap >= st.MissingStartTime {
					mt := float32(math.Min(1.0, (tMap-st.MissingStartTime)/60.0))
					tint = 1.0 - 0.55*mt
				}
				headTop := yHead - hh
				clipY := hitY - hh*0.5

				if sk.BodyHasTopCap[col] {
					bodyStartY := yTail
					bodyEndY := yHead - hh*0.5
					if isHoldingClamped && bodyEndY > clipY {
						bodyEndY = clipY
					}
					if bodyStartY > arenaBot+hh || yHead < arenaTop-hh {
						continue
					}
					if bodyEndY > bodyStartY {
						splitY := bodyStartY + th
						if bodyEndY >= splitY {
							if splitY > arenaTop && bodyStartY < arenaBot {
								cT := bodyStartY
								cB := splitY
								tv := tuvBase
								if cT < arenaTop {
									frac := (arenaTop - cT) / th
									tv.V0 = tuvBase.V0 + (tuvBase.V1-tuvBase.V0)*frac
									cT = arenaTop
								}
								if cB > arenaBot {
									frac := (arenaBot - bodyStartY) / th
									tv.V1 = tuvBase.V0 + (tuvBase.V1-tuvBase.V0)*frac
									cB = arenaBot
								}
								if cB > cT {
									idx = pushInst(idx, colX[col], cT, colW[col], cB-cT, tv, tint, tint, tint, 1.0)
								}
							}
							bT := splitY
							bB := bodyEndY
							if bT < arenaTop {
								bT = arenaTop
							}
							if bB > arenaBot {
								bB = arenaBot
							}
							if bB > bT {
								idx = pushInst(idx, colX[col], bT, colW[col], bB-bT, buv, tint, tint, tint, 1.0)
							}
						} else {
							visH := bodyEndY - bodyStartY
							cT := bodyStartY
							cB := bodyEndY
							tv := tuvBase
							if cT < arenaTop {
								cT = arenaTop
							}
							if cB > arenaBot {
								cB = arenaBot
							}
							if cB > cT && visH > 0 {
								tv.V0 = tuvBase.V0 + (tuvBase.V1-tuvBase.V0)*((cT-bodyStartY)/th)
								tv.V1 = tuvBase.V0 + (tuvBase.V1-tuvBase.V0)*((cB-bodyStartY)/th)
								idx = pushInst(idx, colX[col], cT, colW[col], cB-cT, tv, tint, tint, tint, 1.0)
							}
						}
					}
				} else {
					bodyBot := yHead - hh*0.5
					bodyTop := yTail // non-overlapping: starts strictly at bottom of tail
					if isHoldingClamped && bodyBot > clipY {
						bodyBot = clipY
					}
					maxH := hh
					if th > maxH {
						maxH = th
					}
					if bodyTop-th > arenaBot+maxH || yHead < arenaTop-maxH {
						continue
					}
					if bodyBot > bodyTop && yTail < yHead {
						bT := bodyTop
						bB := bodyBot
						if bT < arenaTop {
							bT = arenaTop
						}
						if bB > arenaBot {
							bB = arenaBot
						}
						if bB > bT {
							idx = pushInst(idx, colX[col], bT, colW[col], bB-bT, buv, tint, tint, tint, 1.0)
						}
					}
					// Progressive UV clipping of LN Tail (strictly above bodyTop!)
					tailTop := yTail - th
					tailBot := yTail
					drawTail := !isHoldingClamped && yTail < yHead
					var tv UVRect = tuvBase
					cT := tailTop
					cB := tailBot
					if isHoldingClamped && tailTop < clipY {
						drawTail = true
						if tailBot > clipY {
							cB = clipY
						}
					}
					if drawTail && cB > arenaTop && cT < arenaBot {
						if cT < arenaTop {
							cT = arenaTop
						}
						if cB > arenaBot {
							cB = arenaBot
						}
						if cB > cT {
							tv.V0 = tuvBase.V0 + (tuvBase.V1-tuvBase.V0)*((cT-tailTop)/th)
							tv.V1 = tuvBase.V0 + (tuvBase.V1-tuvBase.V0)*((cB-tailTop)/th)
							idx = pushInst(idx, colX[col], cT, colW[col], cB-cT, tv, tint, tint, tint, 1.0)
						}
					}
				}
				// Head anchored strictly with bottom at yHead (matching single-replay renderer.go)
				if headTop < arenaBot && yHead > arenaTop {
					idx = pushInst(idx, colX[col], headTop, colW[col], hh, huv, tint, tint, tint, 1.0)
				}
			} else {
				if st.HasHitTime && tMap >= st.HitTime {
					continue
				}
				headY := hitY - float32(o.StartScroll-curScroll)*scrollScale
				if headY >= arenaTop-60*sRes && headY <= arenaBot+40*sRes {
					nuv := atlas.Entries[prefix+"note_"+id]
					nh := colW[col] / float32(math.Max(0.2, float64(nuv.Aspect)))
					idx = pushInst(idx, colX[col], headY-nh*0.5, colW[col], nh, nuv, 1, 1, 1, 1)
				}
			}
		}

		// Live stats
		combo, score, acc, lastEv := sim.StatsAt(tMap)
		counts, _ := sim.ExtendedStatsAt(tMap)
		earlyCnt, lateCnt := sim.EarlyLateAt(tMap)
		totalHits := counts[0] + counts[1] + counts[2] + counts[3] + counts[4] + counts[5]

		// On-lane combo + judgement sprite (faithful to skin!)
		if combo > 0 {
			cStr := strconv.Itoa(combo)
			cs := float32(0.46) * pfScaleY * 0.45
			tw := float32(0)
			for _, ch := range cStr {
				if gp, ok := glyphAtlas.Glyphs[ch]; ok {
					tw += gp.Advance * cs
				}
			}
			cy := arenaTop + float32(sk.Layout.ComboPosition)*pfScaleY + 120*sRes
			idx = pushText(idx, cStr, pfCenterX-tw*0.5, cy, cs, 1, 1, 1, 0.96, false)
		}
		if lastEv != nil {
			age := tMap - lastEv.TimeMs
			if age >= 0 && age < 220 {
				if juv, ok := atlas.Entries[prefix+"judge_"+lastEv.Judgement]; ok {
					jw := float32(150) * sRes
					jh := jw / float32(math.Max(0.25, float64(juv.Aspect)))
					jy := arenaTop + float32(sk.Layout.ScorePosition)*pfScaleY + 190*sRes
					idx = pushInst(idx, pfCenterX-jw*0.5, jy-jh*0.5, jw, jh, juv, 1, 1, 1, float32(math.Max(0, 1.0-age/220.0)))
				}
			}
		}

		// Compact UR bar below playfield
		urW := totalW
		urH := float32(14) * sRes
		urY := arenaBot - urH - 4*sRes
		maxErr := math.Max(1.0, sim.HitWindows.W50)
		idx = pushInst(idx, pfX0, urY, urW, urH, whiteUV, 0.02, 0.03, 0.05, 0.78)
		zones := []struct {
			w          float64
			r, g, b, a float32
		}{
			{sim.HitWindows.W50, 0.98, 0.18, 0.14, 0.85},
			{sim.HitWindows.W100, 0.85, 0.68, 0.27, 0.90},
			{sim.HitWindows.W200, 0.44, 0.98, 0.18, 0.92},
			{sim.HitWindows.W300, 0.20, 0.80, 1.00, 0.94},
			{sim.HitWindows.W300g, 0.58, 0.95, 1.00, 0.96},
		}
		for _, z := range zones {
			zw := float32(z.w/maxErr) * urW
			idx = pushInst(idx, pfCenterX-zw*0.5, urY+urH*0.25, zw, urH*0.5, whiteUV, z.r, z.g, z.b, z.a)
		}
		idx = pushInst(idx, pfCenterX-1*sRes, urY, 2*sRes, urH, whiteUV, 1, 1, 1, 0.95)
		sumE, sumSq, urCnt := 0.0, 0.0, 0
		for _, ev := range sim.RecentHitEvents(tMap, 5000.0, 45) {
			if ev.Judgement == "0" {
				continue
			}
			norm := math.Max(-1.0, math.Min(1.0, ev.ErrorMs/maxErr))
			tx := pfCenterX + float32(norm)*urW*0.5
			idx = pushInst(idx, tx-1*sRes, urY+1*sRes, 2*sRes, urH-2*sRes, whiteUV, 0.62, 0.96, 1.0, 0.72)
			sumE += ev.ErrorMs
			sumSq += ev.ErrorMs * ev.ErrorMs
			urCnt++
		}
		urVal := 0.0
		if urCnt >= 2 {
			mean := sumE / float64(urCnt)
			urVal = 10.0 * math.Sqrt(math.Max(0, sumSq/float64(urCnt)-mean*mean))
		}

		// Score & Acc top corner inside pane (aligned cleanly outside stats column)
		scoreX := pfX0 + totalW - 8*sRes
		if !statsAlignRight {
			scoreX = paneX0 + paneW - 18*sRes
		}
		idx = pushText(idx, fmt.Sprintf("%07d", score), scoreX, arenaTop+12*sRes, 0.42*sRes, 1, 1, 1, 0.98, true)
		idx = pushText(idx, fmt.Sprintf("%.2f%%", acc), scoreX, arenaTop+52*sRes, 0.25*sRes, 0.85, 0.92, 1, 0.92, true)

		// Center-facing Stats Column (MA, PR, GR, GD, BD, MS, EARLY, LATE, TOTAL, RATIO, PP)
		stW := float32(256) * sRes
		stX := statsX
		if statsAlignRight {
			stX = statsX - stW
		}
		idx = pushInst(idx, stX-8*sRes, arenaTop, stW+16*sRes, arenaH, whiteUV, 0.03, 0.04, 0.08, 0.58)
		idx = pushText(idx, fmt.Sprintf("%.2f%%", acc), stX+stW-4*sRes, arenaTop+148*sRes, 0.34*sRes, 1, 1, 1, 0.98, true)
		idx = pushText(idx, fmt.Sprintf("%.2fUR", urVal), stX+stW-4*sRes, arenaTop+184*sRes, 0.30*sRes, 0.90, 0.94, 1, 0.94, true)

		jLabels := []string{"MA", "PR", "GR", "GD", "BD", "MS"}
		jCols := [][3]float32{
			{0.49, 0.91, 1.0}, {1.0, 0.85, 0.31}, {0.38, 0.91, 0.52},
			{0.38, 0.66, 1.0}, {0.81, 0.52, 1.0}, {1.0, 0.34, 0.38},
		}
		ry0 := arenaTop + 240*sRes
		rh := float32(42) * sRes
		for ji := 0; ji < 6; ji++ {
			ry := ry0 + float32(ji)*rh
			c := jCols[ji]
			idx = pushInst(idx, stX, ry+4*sRes, 4*sRes, 26*sRes, whiteUV, c[0], c[1], c[2], 0.96)
			idx = pushText(idx, jLabels[ji], stX+12*sRes, ry+4*sRes, 0.25*sRes, c[0], c[1], c[2], 0.96, false)
			idx = pushText(idx, strconv.Itoa(counts[ji]), stX+stW-4*sRes, ry+2*sRes, 0.27*sRes, 1, 1, 1, 0.98, true)
		}

		// Divider + EARLY, LATE, TOTAL, RATIO (MA:PA)
		dy := ry0 + 6*rh + 6*sRes
		idx = pushInst(idx, stX, dy, stW, 1.5*sRes, whiteUV, 1, 1, 1, 0.25)
		ratioStr := "0.00"
		if counts[1] > 0 {
			ratioStr = fmt.Sprintf("%.2f", float64(counts[0])/float64(counts[1]))
		} else if counts[0] > 0 {
			ratioStr = "MAX"
		}
		extRows := []struct {
			lbl     string
			val     string
			r, g, b float32
		}{
			{"EARLY", strconv.Itoa(earlyCnt), 0.38, 0.65, 0.98},
			{"LATE", strconv.Itoa(lateCnt), 0.98, 0.57, 0.24},
			{"TOTAL", strconv.Itoa(totalHits), 0.92, 0.94, 0.98},
			{"RATIO", ratioStr, 0.43, 0.91, 0.72},
		}
		for ei, er := range extRows {
			ry := dy + 10*sRes + float32(ei)*36*sRes
			idx = pushText(idx, er.lbl, stX+4*sRes, ry, 0.23*sRes, er.r, er.g, er.b, 0.96, false)
			idx = pushText(idx, er.val, stX+stW-4*sRes, ry, 0.25*sRes, er.r, er.g, er.b, 0.98, true)
		}

		// Live PP / Max PP
		liveSR := td.StarRatingAt(tMap)
		livePP := difficulty.CalculateManiaPPFromCounts(liveSR, counts[0], counts[1], counts[2], counts[3], counts[4], counts[5], rep.Mods)
		ppY := arenaBot - 68*sRes
		idx = pushText(idx, fmt.Sprintf("%dpp / %dpp", int(math.Round(livePP)), int(math.Round(meta.PPAchieved))), stX+stW-4*sRes, ppY, 0.28*sRes, 0.43, 0.91, 0.72, 0.98, true)
		return idx
	}

	totalFrames := int(math.Max(1, math.Ceil(totalVideoSec*float64(fps))))
	tRenderStart := time.Now()
	fmt.Printf("STAGE rendering total_frames=%d\n", totalFrames)

	for fi := 0; fi < totalFrames; fi++ {
		videoSec := float64(fi) / float64(fps)
		tMap := videoStartMapMs + videoSec*1000.0*rate

		gl.BindFramebuffer(gl.FRAMEBUFFER, outFBO)
		gl.ClearColor(0.03, 0.04, 0.06, 1.0)
		gl.Clear(gl.COLOR_BUFFER_BIT)

		if hasBG {
			gl.BindTexture(gl.TEXTURE_2D, bgTex)
			instBuf[0], instBuf[1], instBuf[2], instBuf[3] = 0, 0, float32(width), float32(height)
			instBuf[4], instBuf[5], instBuf[6], instBuf[7] = 0, 0, 1, 1
			instBuf[8], instBuf[9], instBuf[10], instBuf[11] = 1, 1, 1, 1
			gl.BindBuffer(gl.ARRAY_BUFFER, instVBO)
			gl.BufferSubData(gl.ARRAY_BUFFER, 0, stride*4, gl.Ptr(instBuf[:stride]))
			gl.DrawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, 1)
		}

		gl.BindTexture(gl.TEXTURE_2D, atlasTex)
		n := 0
		halfW := float32(width) * 0.5

		// P1 (Left) & P2 (Right) split-screen arena
		n = drawPane(n, sim1, rep1, meta1, sk1, "p1_", timedDiff1, 355*sRes, halfW-16*sRes, true, tMap, 0, halfW)
		p2Prefix := "p1_"
		if sk2 != sk1 {
			p2Prefix = "p2_"
		}
		n = drawPane(n, sim2, rep2, meta2, sk2, p2Prefix, timedDiff2, float32(width)-355*sRes, halfW+16*sRes, false, tMap, halfW, halfW)

		// Center divider
		n = pushInst(n, halfW-1*sRes, arenaTop, 2*sRes, arenaH, whiteUV, 1, 1, 1, 0.35)

		// Top Banner (0..108)
		n = pushInst(n, 0, 0, float32(width), arenaTop, whiteUV, 0.04, 0.05, 0.09, 0.72)
		n = pushInst(n, 22*sRes, 12*sRes, 84*sRes, 84*sRes, av1UV, 1, 1, 1, 1)
		n = pushInst(n, 118*sRes, 17*sRes, 410*sRes, 74*sRes, p1TagUV, 1, 1, 1, 1)
		n = pushInst(n, float32(width)-106*sRes, 12*sRes, 84*sRes, 84*sRes, av2UV, 1, 1, 1, 1)
		n = pushInst(n, float32(width)-528*sRes, 17*sRes, 410*sRes, 74*sRes, p2TagUV, 1, 1, 1, 1)
		n = pushInst(n, halfW-290*sRes, 6*sRes, 580*sRes, 96*sRes, topTrapUV, 1, 1, 1, 1)

		// Replay Dates neatly above UR bar at outer corners of split arena
		n = pushInst(n, 12*sRes, arenaBot-50*sRes, 200*sRes, 28*sRes, date1UV, 1, 1, 1, 1)
		n = pushInst(n, float32(width)-212*sRes, arenaBot-50*sRes, 200*sRes, 28*sRes, date2UV, 1, 1, 1, 1)

		// Bottom Banner (958..1080)
		n = pushInst(n, 0, arenaBot, float32(width), float32(height)-arenaBot, whiteUV, 0.04, 0.05, 0.09, 0.78)
		n = pushInst(n, 28*sRes, arenaBot+18*sRes, 740*sRes, 46*sRes, botTitleUV, 1, 1, 1, 1)
		n = pushInst(n, 28*sRes, arenaBot+70*sRes, 520*sRes, 30*sRes, botCreatorUV, 1, 1, 1, 1)
		n = pushInst(n, float32(width)-760*sRes, arenaBot, 760*sRes, 122*sRes, metaTableUV, 1, 1, 1, 1)
		n = pushInst(n, halfW-56*sRes, arenaBot+4*sRes, 112*sRes, 112*sRes, emblemUV, 1, 1, 1, 1)

		if n > 0 {
			gl.BindBuffer(gl.ARRAY_BUFFER, instVBO)
			gl.BufferSubData(gl.ARRAY_BUFFER, 0, n*stride*4, gl.Ptr(instBuf[:n*stride]))
			gl.DrawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, int32(n))
		}

		if hasDualEnd && tMap >= bm.LastObjectTime+1000.0 {
			endingStartSec := totalVideoSec - cfg.EndingDuration
			if evis, dimA, cardA, slideY, sc := EndingAnimationState(videoSec, endingStartSec, cfg.EndingDuration); evis && cardA > 0.01 {
				dimN := pushInst(0, 0, 0, float32(width), float32(height), whiteUV, 0.02, 0.03, 0.06, float32(dimA))
				gl.BindBuffer(gl.ARRAY_BUFFER, instVBO)
				gl.BufferSubData(gl.ARRAY_BUFFER, 0, dimN*stride*4, gl.Ptr(instBuf[:dimN*stride]))
				gl.DrawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, int32(dimN))

				ew := float32(width) * float32(sc)
				eh := float32(height) * float32(sc)
				ex := (float32(width) - ew) * 0.5
				ey := (float32(height)-eh)*0.5 + float32(slideY)*sRes
				gl.BindTexture(gl.TEXTURE_2D, dualEndTex)
				instBuf[0], instBuf[1], instBuf[2], instBuf[3] = ex, ey, ew, eh
				instBuf[4], instBuf[5], instBuf[6], instBuf[7] = 0, 0, 1, 1
				instBuf[8], instBuf[9], instBuf[10], instBuf[11] = 1, 1, 1, float32(cardA)
				gl.BufferSubData(gl.ARRAY_BUFFER, 0, stride*4, gl.Ptr(instBuf[:stride]))
				gl.DrawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, 1)
			}
		}

		gl.ReadPixels(0, 0, int32(width), int32(height), gl.RGBA, gl.UNSIGNED_BYTE, gl.Ptr(frameBuf))
		outSlice := <-poolCh
		copy(outSlice, frameBuf)
		writeCh <- outSlice

		if (fi+1)%15 == 0 || fi+1 == totalFrames {
			elapsed := time.Since(tRenderStart).Seconds()
			curFPS := float64(fi+1) / math.Max(0.001, elapsed)
			eta := float64(totalFrames-(fi+1)) / math.Max(0.001, curFPS)
			fmt.Printf("PROGRESS frame=%d/%d fps=%.2f elapsed=%.2f eta=%.2f\n", fi+1, totalFrames, curFPS, elapsed, eta)
		}
	}

	close(writeCh)
	wg.Wait()
	_ = ffStdin.Close()
	_ = cmd.Wait()

	renderSec := time.Since(tRenderStart).Seconds()
	return RenderStats{
		TotalFrames:   totalFrames,
		RenderTimeSec: renderSec,
		AvgFPS:        float64(totalFrames) / math.Max(0.001, renderSec),
	}, nil
}
