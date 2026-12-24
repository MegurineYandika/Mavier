package render

import (
	"fmt"
	"image"
	"image/color"
	_ "image/jpeg"
	_ "image/png"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
	"unsafe"

	"github.com/go-gl/gl/v3.3-core/gl"
	"github.com/go-gl/glfw/v3.3/glfw"
	xdraw "golang.org/x/image/draw"

	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/config"
	"mavier/go-engine/internal/difficulty"
	"mavier/go-engine/internal/osuapi"
	"mavier/go-engine/internal/replay"
	"mavier/go-engine/internal/simulation"
	"mavier/go-engine/internal/skin"
)

const vertexShaderSrc = `#version 330 core
layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec4 in_rect;
layout(location = 2) in vec4 in_uv;
layout(location = 3) in vec4 in_color;

uniform vec2 u_resolution;

out vec2 v_uv;
out vec4 v_color;

void main() {
    vec2 px = in_rect.xy + in_pos * in_rect.zw;
    vec2 ndc = (px / u_resolution) * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);
    v_uv = mix(in_uv.xy, in_uv.zw, in_pos);
    v_color = in_color;
}
` + "\x00"

const fragmentShaderSrc = `#version 330 core
uniform sampler2D u_atlas;

in vec2 v_uv;
in vec4 v_color;
out vec4 frag_color;

void main() {
    vec4 tex = texture(u_atlas, v_uv);
    frag_color = tex * v_color;
}
` + "\x00"

type UVRect struct {
	U0, V0, U1, V1 float32
	Aspect         float32
}

type TextureAtlas struct {
	Width, Height int
	Pix           []uint8
	CurX, CurY    int
	RowH          int
	Entries       map[string]UVRect
}

func NewTextureAtlas(w, h int) *TextureAtlas {
	return &TextureAtlas{
		Width:   w,
		Height:  h,
		Pix:     make([]uint8, w*h*4),
		CurX:    2,
		CurY:    2,
		Entries: make(map[string]UVRect),
	}
}

func (a *TextureAtlas) Add(name string, img *image.RGBA, insetV bool) UVRect {
	w := img.Bounds().Dx()
	h := img.Bounds().Dy()
	if a.CurX+w+4 > a.Width {
		a.CurX = 2
		a.CurY += a.RowH + 4
		a.RowH = 0
	}
	if a.CurY+h+4 > a.Height {
		panic(fmt.Sprintf("TextureAtlas overflow adding %s (%dx%d)", name, w, h))
	}

	for y := 0; y < h; y++ {
		dstOff := ((a.CurY+y)*a.Width + a.CurX) * 4
		srcOff := y * img.Stride
		copy(a.Pix[dstOff:dstOff+w*4], img.Pix[srcOff:srcOff+w*4])
		copy(a.Pix[dstOff-4:dstOff], img.Pix[srcOff:srcOff+4])
		copy(a.Pix[dstOff+w*4:dstOff+w*4+4], img.Pix[srcOff+(w-1)*4:srcOff+w*4])
	}
	// Extrude 1px top and bottom rows (with corners) to prevent bilinear dark seams
	rowBytes := (w + 2) * 4
	topSrc := ((a.CurY)*a.Width + (a.CurX - 1)) * 4
	topDst := ((a.CurY-1)*a.Width + (a.CurX - 1)) * 4
	copy(a.Pix[topDst:topDst+rowBytes], a.Pix[topSrc:topSrc+rowBytes])
	botSrc := ((a.CurY+h-1)*a.Width + (a.CurX - 1)) * 4
	botDst := ((a.CurY+h)*a.Width + (a.CurX - 1)) * 4
	copy(a.Pix[botDst:botDst+rowBytes], a.Pix[botSrc:botSrc+rowBytes])

	padY := float32(0)
	if insetV && h > 2 {
		padY = 0.5 / float32(a.Height)
	}
	asp := float32(1)
	if h > 0 {
		asp = float32(w) / float32(h)
	}
	uv := UVRect{
		U0:     (float32(a.CurX) + 0.25) / float32(a.Width),
		V0:     (float32(a.CurY)+0.25)/float32(a.Height) + padY,
		U1:     (float32(a.CurX+w) - 0.25) / float32(a.Width),
		V1:     (float32(a.CurY+h)-0.25)/float32(a.Height) - padY,
		Aspect: asp,
	}
	a.CurX += w + 4
	if h > a.RowH {
		a.RowH = h
	}
	a.Entries[name] = uv
	return uv
}

func loadBackground(bm *beatmap.Beatmap, w, h int, bgDim float64) *image.RGBA {
	if bm.BackgroundFile == "" || bgDim >= 0.999 {
		return nil
	}
	p := filepath.Join(bm.Directory, bm.BackgroundFile)
	f, err := os.Open(p)
	if err != nil {
		return nil
	}
	defer f.Close()
	src, _, err := image.Decode(f)
	if err != nil {
		return nil
	}
	b := src.Bounds()
	iw, ih := b.Dx(), b.Dy()
	scale := math.Max(float64(w)/float64(iw), float64(h)/float64(ih))
	nw := int(math.Round(float64(iw) * scale))
	nh := int(math.Round(float64(ih) * scale))

	scaled := image.NewRGBA(image.Rect(0, 0, nw, nh))
	xdraw.BiLinear.Scale(scaled, scaled.Bounds(), src, b, xdraw.Src, nil)

	brightness := float32(math.Max(0, math.Min(1, 1.0-bgDim)))
	left := (nw - w) / 2
	top := (nh - h) / 2
	out := image.NewRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		srcOff := (top+y)*scaled.Stride + left*4
		dstOff := y * out.Stride
		for x := 0; x < w; x++ {
			so := srcOff + x*4
			do := dstOff + x*4
			out.Pix[do+0] = uint8(float32(scaled.Pix[so+0]) * brightness)
			out.Pix[do+1] = uint8(float32(scaled.Pix[so+1]) * brightness)
			out.Pix[do+2] = uint8(float32(scaled.Pix[so+2]) * brightness)
			out.Pix[do+3] = 255
		}
	}
	return out
}

type pboBuffer struct {
	handle uint32
	ptr    unsafe.Pointer
	data   []byte
	sync   uintptr
}

func createPBO(byteLen int) *pboBuffer {
	p := &pboBuffer{}
	gl.GenBuffers(1, &p.handle)
	gl.BindBuffer(gl.PIXEL_PACK_BUFFER, p.handle)
	flags := uint32(gl.MAP_READ_BIT | gl.MAP_PERSISTENT_BIT | gl.MAP_COHERENT_BIT)
	gl.BufferStorage(gl.PIXEL_PACK_BUFFER, byteLen, nil, flags)
	p.ptr = gl.MapBufferRange(gl.PIXEL_PACK_BUFFER, 0, byteLen, flags)
	p.data = unsafe.Slice((*byte)(p.ptr), byteLen)
	gl.BindBuffer(gl.PIXEL_PACK_BUFFER, 0)
	return p
}

func createFBO(width, height int, internalFmt int32, pixType uint32, filter int32) (uint32, uint32, error) {
	var fbo, tex uint32
	gl.GenTextures(1, &tex)
	gl.BindTexture(gl.TEXTURE_2D, tex)
	gl.TexImage2D(gl.TEXTURE_2D, 0, internalFmt, int32(width), int32(height), 0, gl.RGBA, pixType, nil)
	gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter)
	gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter)
	gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE)
	gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE)

	gl.GenFramebuffers(1, &fbo)
	gl.BindFramebuffer(gl.FRAMEBUFFER, fbo)
	gl.FramebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, tex, 0)
	if gl.CheckFramebufferStatus(gl.FRAMEBUFFER) != gl.FRAMEBUFFER_COMPLETE {
		return 0, 0, fmt.Errorf("incomplete framebuffer (fmt=0x%x)", internalFmt)
	}
	return fbo, tex, nil
}

func compileShader(src string, shaderType uint32) (uint32, error) {
	sh := gl.CreateShader(shaderType)
	cstr, free := gl.Strs(src)
	gl.ShaderSource(sh, 1, cstr, nil)
	free()
	gl.CompileShader(sh)
	var status int32
	gl.GetShaderiv(sh, gl.COMPILE_STATUS, &status)
	if status == gl.FALSE {
		var logLen int32
		gl.GetShaderiv(sh, gl.INFO_LOG_LENGTH, &logLen)
		msg := strings.Repeat("\x00", int(logLen+1))
		gl.GetShaderInfoLog(sh, logLen, nil, gl.Str(msg))
		return 0, fmt.Errorf("shader compile error: %s", msg)
	}
	return sh, nil
}

func createProgram(vSrc, fSrc string) (uint32, error) {
	vs, err := compileShader(vSrc, gl.VERTEX_SHADER)
	if err != nil {
		return 0, err
	}
	fs, err := compileShader(fSrc, gl.FRAGMENT_SHADER)
	if err != nil {
		return 0, err
	}
	prog := gl.CreateProgram()
	gl.AttachShader(prog, vs)
	gl.AttachShader(prog, fs)
	gl.LinkProgram(prog)
	var status int32
	gl.GetProgramiv(prog, gl.LINK_STATUS, &status)
	if status == gl.FALSE {
		var logLen int32
		gl.GetProgramiv(prog, gl.INFO_LOG_LENGTH, &logLen)
		msg := strings.Repeat("\x00", int(logLen+1))
		gl.GetProgramInfoLog(prog, logLen, nil, gl.Str(msg))
		return 0, fmt.Errorf("program link error: %s", msg)
	}
	gl.DeleteShader(vs)
	gl.DeleteShader(fs)
	return prog, nil
}

type RenderStats struct {
	TotalFrames   int
	RenderTimeSec float64
	AvgFPS        float64
}

func RenderVideo(
	bm *beatmap.Beatmap,
	rep *replay.Replay,
	meta osuapi.ResolvedMetadata,
	prof osuapi.PlayerProfile,
	sk *skin.SkinTextures,
	sim *simulation.SimTimeline,
	mixedPCMBytes []byte,
	regFontData, boldFontData []byte,
	outPath string,
	cfg config.RenderConfig,
	videoStartMapMs, totalVideoSec float64,
	noAudio bool,
) (RenderStats, error) {
	runtime.LockOSThread()
	defer runtime.UnlockOSThread()

	width := cfg.Width
	height := cfg.Height
	fps := cfg.FPS

	absOut, err := filepath.Abs(outPath)
	if err != nil {
		return RenderStats{}, err
	}
	if err := os.MkdirAll(filepath.Dir(absOut), 0o755); err != nil {
		return RenderStats{}, err
	}

	introImg := RenderIntroCardWithProfile(meta, prof, regFontData, boldFontData)
	endingImg := RenderEndingCard(meta, rep, regFontData, boldFontData)
	ringDiscImg := RenderProgressRingDisc(128)
	headerImg := RenderTopLeftHeader(meta, regFontData, boldFontData)
	playerTagImg := RenderPlayerTag(rep.PlayerName, boldFontData)
	timedDiffPre := difficulty.ComputeTimedDifficulty(bm, rep.Mods.RateMultiplier(), meta.StarRating, 100)
	fgPlayedImg, fgUnplayedImg := RenderFastGraphSprites(timedDiffPre.SectionStrains, 560, 88, color.RGBA{110, 231, 183, 255})
	glyphAtlas := BuildHUDGlyphAtlas(boldFontData, 56)

	atlas := NewTextureAtlas(4096, 4096)
	whiteImg := image.NewRGBA(image.Rect(0, 0, 4, 4))
	for i := 0; i < len(whiteImg.Pix); i++ {
		whiteImg.Pix[i] = 255
	}
	ringDiscUV := atlas.Add("ring_disc", ringDiscImg, false)
	headerUV := atlas.Add("hud_header", headerImg, false)
	playerTagUV := atlas.Add("player_tag", playerTagImg, false)
	fgPlayedUV := atlas.Add("fg_played", fgPlayedImg, false)
	fgUnplayedUV := atlas.Add("fg_unplayed", fgUnplayedImg, false)
	gradVImg := image.NewRGBA(image.Rect(0, 0, 4, 128))
	for y := 0; y < 128; y++ {
		a := uint8(math.Round(float64(y) / 127.0 * 255.0))
		for x := 0; x < 4; x++ {
			off := y*gradVImg.Stride + x*4
			gradVImg.Pix[off+3] = a
		}
	}
	whiteUV := atlas.Add("white", whiteImg, false)
	gradVUV := atlas.Add("grad_v", gradVImg, true)
	introUV := atlas.Add("intro", introImg, false)
	endingUV := atlas.Add("ending", endingImg, false)
	glyphUV := atlas.Add("glyphs", glyphAtlas.Image, false)

	for i := 0; i < sk.Layout.Keys; i++ {
		idx := strconv.Itoa(i)
		atlas.Add("key_up_"+idx, sk.KeyUp[i], false)
		atlas.Add("key_dn_"+idx, sk.KeyDown[i], false)
		atlas.Add("note_"+idx, sk.Note[i], false)
		atlas.Add("head_"+idx, sk.NoteHead[i], false)
		atlas.Add("body_"+idx, sk.NoteBody[i], true)
		atlas.Add("tail_"+idx, sk.NoteTail[i], false)
	}
	for jk, jim := range sk.Judgements {
		atlas.Add("judge_"+jk, jim, false)
	}
	if sk.LightingN != nil {
		atlas.Add("lighting", sk.LightingN, false)
	}
	if sk.StageLeft != nil {
		atlas.Add("stage_left", sk.StageLeft, false)
	}
	if sk.StageRight != nil {
		atlas.Add("stage_right", sk.StageRight, false)
	}
	if sk.StageHint != nil {
		atlas.Add("stage_hint", sk.StageHint, false)
	}
	if sk.StageLight != nil {
		atlas.Add("stage_light", sk.StageLight, false)
	}
	bgImg := loadBackground(bm, width, height, cfg.BGDim)

	if err := glfw.Init(); err != nil {
		return RenderStats{}, fmt.Errorf("glfw init: %w", err)
	}
	defer glfw.Terminate()

	glfw.WindowHint(glfw.Visible, glfw.False)
	glfw.WindowHint(glfw.ContextVersionMajor, 3)
	glfw.WindowHint(glfw.ContextVersionMinor, 3)
	glfw.WindowHint(glfw.OpenGLProfile, glfw.OpenGLCoreProfile)
	win, err := glfw.CreateWindow(64, 64, "mavier-offscreen", nil, nil)
	if err != nil {
		return RenderStats{}, fmt.Errorf("glfw create window: %w", err)
	}
	defer win.Destroy()
	win.MakeContextCurrent()

	if err := gl.Init(); err != nil {
		return RenderStats{}, fmt.Errorf("gl init: %w", err)
	}

	gl.Enable(gl.BLEND)
	gl.BlendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA)

	// Offscreen FBOs (Output RGBA8 + optional Sub-Frame RGBA8 & GL_RGBA16F Motion Blur Accumulator)
	outFBO, _, err := createFBO(width, height, gl.RGBA8, gl.UNSIGNED_BYTE, gl.LINEAR)
	if err != nil {
		return RenderStats{}, err
	}

	mbActive := cfg.MBEnabled && cfg.MBSamples >= 2
	var subFBO, subTex, accumFBO, accumTex uint32
	if mbActive {
		if subFBO, subTex, err = createFBO(width, height, gl.RGBA8, gl.UNSIGNED_BYTE, gl.NEAREST); err != nil {
			return RenderStats{}, err
		}
		if accumFBO, accumTex, err = createFBO(width, height, gl.RGBA16F, gl.HALF_FLOAT, gl.NEAREST); err != nil {
			return RenderStats{}, err
		}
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

	// Upload TextureAtlas to VRAM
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
	if bgImg != nil {
		gl.GenTextures(1, &bgTex)
		gl.BindTexture(gl.TEXTURE_2D, bgTex)
		gl.TexImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, int32(width), int32(height), 0, gl.RGBA, gl.UNSIGNED_BYTE, gl.Ptr(bgImg.Pix))
		gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR)
		gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR)
		gl.BindTexture(gl.TEXTURE_2D, atlasTex)
	}

	const maxInstances = 16384
	const floatsPerInst = 12
	instCPU := make([]float32, maxInstances*floatsPerInst)

	var vao, quadVBO, instVBO uint32
	gl.GenVertexArrays(1, &vao)
	gl.BindVertexArray(vao)

	quadVerts := []float32{0, 0, 1, 0, 0, 1, 1, 1}
	gl.GenBuffers(1, &quadVBO)
	gl.BindBuffer(gl.ARRAY_BUFFER, quadVBO)
	gl.BufferData(gl.ARRAY_BUFFER, len(quadVerts)*4, gl.Ptr(quadVerts), gl.STATIC_DRAW)
	gl.EnableVertexAttribArray(0)
	gl.VertexAttribPointerWithOffset(0, 2, gl.FLOAT, false, 8, 0)

	gl.GenBuffers(1, &instVBO)
	gl.BindBuffer(gl.ARRAY_BUFFER, instVBO)
	gl.BufferData(gl.ARRAY_BUFFER, maxInstances*floatsPerInst*4, nil, gl.DYNAMIC_DRAW)
	stride := int32(floatsPerInst * 4)
	gl.EnableVertexAttribArray(1)
	gl.VertexAttribPointerWithOffset(1, 4, gl.FLOAT, false, stride, 0)
	gl.VertexAttribDivisor(1, 1)
	gl.EnableVertexAttribArray(2)
	gl.VertexAttribPointerWithOffset(2, 4, gl.FLOAT, false, stride, 16)
	gl.VertexAttribDivisor(2, 1)
	gl.EnableVertexAttribArray(3)
	gl.VertexAttribPointerWithOffset(3, 4, gl.FLOAT, false, stride, 32)
	gl.VertexAttribDivisor(3, 1)

	// Build FFmpeg NVENC pipeline
	var tempAudioPath string
	ffArgs := []string{
		"-y", "-v", "error",
		"-f", "rawvideo", "-pix_fmt", "rgba",
		"-s", fmt.Sprintf("%dx%d", width, height),
		"-r", strconv.Itoa(fps),
		"-i", "pipe:0",
	}
	if !noAudio && len(mixedPCMBytes) > 0 {
		tf, err := os.CreateTemp("", "mavier_go_audio_*.f32")
		if err != nil {
			return RenderStats{}, err
		}
		tempAudioPath = tf.Name()
		_, _ = tf.Write(mixedPCMBytes)
		_ = tf.Close()
		defer os.Remove(tempAudioPath)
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
	var ffStderr strings.Builder
	cmd.Stderr = &ffStderr
	if err := cmd.Start(); err != nil {
		return RenderStats{}, fmt.Errorf("ffmpeg start: %w", err)
	}

	// Async PBO ring buffer (6 persistent coherent PBOs + FenceSync + writer goroutine)
	const pboCount = 6
	frameByteLen := width * height * 4
	freePBOs := make(chan *pboBuffer, pboCount)
	for i := 0; i < pboCount; i++ {
		freePBOs <- createPBO(frameByteLen)
	}
	writeChan := make(chan *pboBuffer, pboCount)
	var pendingQueue []*pboBuffer

	var writeErr error
	var wg sync.WaitGroup
	wg.Add(1)
	go func() {
		defer wg.Done()
		for pbo := range writeChan {
			if writeErr == nil {
				if _, err := ffStdin.Write(pbo.data); err != nil {
					writeErr = err
				}
			}
			freePBOs <- pbo
		}
	}()

	drainPBOs := func(waitFirst, waitAll bool) {
		for i := 0; len(pendingQueue) > 0; i++ {
			pbo := pendingQueue[0]
			status := int32(gl.SIGNALED)
			if (i == 0 && waitFirst) || waitAll {
				for {
					res := gl.ClientWaitSync(pbo.sync, 0, gl.TIMEOUT_IGNORED)
					if res == gl.ALREADY_SIGNALED || res == gl.CONDITION_SATISFIED {
						break
					}
				}
			} else {
				gl.GetSynciv(pbo.sync, gl.SYNC_STATUS, 1, nil, &status)
			}
			if status != gl.SIGNALED {
				return
			}
			gl.DeleteSync(pbo.sync)
			pendingQueue = pendingQueue[1:]
			writeChan <- pbo
		}
	}

	// Playfield geometry with Non-Destructive Overrides
	scaleY := float32(height) / 480.0
	layout := sk.Layout
	k := layout.Keys
	colWidths := make([]float32, k)
	colSpacings := make([]float32, len(layout.ColumnSpacings))
	totalPFW := float32(0)
	for i := 0; i < k; i++ {
		if cfg.ColWidthOverride > 0 {
			colWidths[i] = float32(cfg.ColWidthOverride) * scaleY
		} else {
			colWidths[i] = float32(layout.ColumnWidths[i]) * scaleY
		}
		totalPFW += colWidths[i]
	}
	for i := range layout.ColumnSpacings {
		colSpacings[i] = float32(layout.ColumnSpacings[i]) * scaleY
		totalPFW += colSpacings[i]
	}
	pfX0 := (float32(width)-totalPFW)*0.5 + float32(cfg.PlayfieldXOffset)
	colXs := make([]float32, k)
	cx := pfX0
	for i := 0; i < k; i++ {
		colXs[i] = cx
		cx += colWidths[i]
		if i < len(colSpacings) {
			cx += colSpacings[i]
		}
	}

	effHitPos := layout.HitPosition
	if cfg.HitPosOverride > 0 {
		effHitPos = float64(cfg.HitPosOverride)
	}
	effUpsideDown := cfg.UpsideDown || layout.UpsideDown
	hitY := float32(effHitPos) * scaleY
	scrollDir := float32(1.0)
	if effUpsideDown {
		hitY = float32(480.0-effHitPos) * scaleY
		scrollDir = -1.0
	}

	keyUpHeights := make([]float32, k)
	keyDnHeights := make([]float32, k)
	noteHeights := make([]float32, k)
	headHeights := make([]float32, k)
	tailHeights := make([]float32, k)
	for i := 0; i < k; i++ {
		is := strconv.Itoa(i)
		hScaleW := colWidths[i]
		if layout.WidthForNoteHeightScale > 0 {
			hScaleW = float32(layout.WidthForNoteHeightScale) * scaleY
		}
		calcH := func(w, asp, minAsp, minH float32) float32 {
			if asp < minAsp {
				asp = minAsp
			}
			h := w / asp
			if h < minH {
				h = minH
			}
			return h
		}
		keyUpHeights[i] = float32(math.Max(1.0, sk.KeyUpLogicalH[i]*float64(scaleY)))
		keyDnHeights[i] = float32(math.Max(1.0, sk.KeyDnLogicalH[i]*float64(scaleY)))
		noteHeights[i] = calcH(hScaleW, atlas.Entries["note_"+is].Aspect, 0.15, 8.0)
		headHeights[i] = calcH(hScaleW, atlas.Entries["head_"+is].Aspect, 0.15, 8.0)
		tailHeights[i] = calcH(hScaleW, atlas.Entries["tail_"+is].Aspect, 0.15, 8.0)
	}

	gUSpan := glyphUV.U1 - glyphUV.U0
	keyUpUVs := make([]UVRect, k)
	keyDnUVs := make([]UVRect, k)
	noteUVs := make([]UVRect, k)
	headUVs := make([]UVRect, k)
	bodyUVs := make([]UVRect, k)
	tailUVs := make([]UVRect, k)
	for i := 0; i < k; i++ {
		is := strconv.Itoa(i)
		keyUpUVs[i] = atlas.Entries["key_up_"+is]
		keyDnUVs[i] = atlas.Entries["key_dn_"+is]
		noteUVs[i] = atlas.Entries["note_"+is]
		headUVs[i] = atlas.Entries["head_"+is]
		bodyUVs[i] = atlas.Entries["body_"+is]
		tailUVs[i] = atlas.Entries["tail_"+is]
	}
	lightUV := atlas.Entries["lighting"]
	stageLeftUV, hasStageLeft := atlas.Entries["stage_left"]
	stageRightUV, hasStageRight := atlas.Entries["stage_right"]
	stageHintUV, hasStageHint := atlas.Entries["stage_hint"]
	stageLightUV, hasStageLight := atlas.Entries["stage_light"]
	scrollScale := scaleY / float32(math.Max(0.25, rep.Mods.RateMultiplier()))

	pushInst := func(n int, x, y, w, h float32, uv UVRect, r, g, b, a float32) int {
		if n >= maxInstances {
			return n
		}
		base := n * floatsPerInst
		instCPU[base+0] = x
		instCPU[base+1] = y
		instCPU[base+2] = w
		instCPU[base+3] = h
		instCPU[base+4] = uv.U0
		instCPU[base+5] = uv.V0
		instCPU[base+6] = uv.U1
		instCPU[base+7] = uv.V1
		instCPU[base+8] = r
		instCPU[base+9] = g
		instCPU[base+10] = b
		instCPU[base+11] = a
		return n + 1
	}

	pushText := func(n int, text string, x, y, scale, r, g, b, a float32, alignRight bool) int {
		if alignRight {
			tw := float32(0)
			for _, ch := range text {
				if glp, ok := glyphAtlas.Glyphs[ch]; ok {
					tw += glp.Advance * scale
				} else {
					tw += 24.0 * scale
				}
			}
			x -= tw
		}
		gh := float32(glyphAtlas.LineHeight) * scale
		for _, ch := range text {
			glp, ok := glyphAtlas.Glyphs[ch]
			adv := float32(24.0) * scale
			if ok {
				adv = glp.Advance * scale
				if ch != ' ' && n < maxInstances {
					u0 := glyphUV.U0 + glp.U0*gUSpan
					u1 := glyphUV.U0 + glp.U1*gUSpan
					gw := (glp.U1 - glp.U0) * float32(glyphAtlas.Image.Bounds().Dx()) * scale
					base := n * floatsPerInst
					instCPU[base+0] = x
					instCPU[base+1] = y
					instCPU[base+2] = gw
					instCPU[base+3] = gh
					instCPU[base+4] = u0
					instCPU[base+5] = glyphUV.V0
					instCPU[base+6] = u1
					instCPU[base+7] = glyphUV.V1
					instCPU[base+8] = r
					instCPU[base+9] = g
					instCPU[base+10] = b
					instCPU[base+11] = a
					n++
				}
			}
			x += adv
		}
		return n
	}

	bgQuad := []float32{0, 0, float32(width), float32(height), 0, 0, 1, 1, 1, 1, 1, 1}
	subW := float32(1.0)
	if mbActive {
		subW = 1.0 / float32(cfg.MBSamples)
	}
	subBlitQuad := []float32{0, 0, float32(width), float32(height), 0, 0, 1, 1, subW, subW, subW, subW}
	finalBlitQuad := []float32{0, 0, float32(width), float32(height), 0, 0, 1, 1, 1, 1, 1, 1}

	rate := rep.Mods.RateMultiplier()
	timedDiff, _, _ := difficulty.ComputeTimedDifficultyWithSC(
		bm,
		rep.Mods,
		int(rep.CountGeki),
		int(rep.Count300),
		int(rep.CountKatu),
		int(rep.Count100),
		int(rep.Count50),
		int(rep.CountMiss),
		int(rep.TotalScore),
		64,
		meta.StarRating,
		"",
	)
	totalFrames := int(math.Ceil(totalVideoSec * float64(fps)))
	if totalFrames < 1 {
		totalFrames = 1
	}

	maxSpanY := math.Max(float64(hitY), float64(float32(height)-hitY))
	maxVisScrollDist := (maxSpanY / float64(scaleY)) + 80.0
	minVisScrollDist := -(maxSpanY / float64(scaleY)) - 60.0
	objs := bm.HitObjects
	states := sim.ObjectStates
	hw := sim.HitWindows
	laneAlpha := float32(cfg.LaneOpacity)

	renderPlayfieldPass := func(tMap float64) {
		if cfg.BGDim >= 0.999 {
			gl.ClearColor(0.0, 0.0, 0.0, 1.0)
		} else {
			gl.ClearColor(0.03, 0.04, 0.06, 1.0)
		}
		gl.Clear(gl.COLOR_BUFFER_BIT)

		if bgTex != 0 {
			gl.BindTexture(gl.TEXTURE_2D, bgTex)
			gl.BindBuffer(gl.ARRAY_BUFFER, instVBO)
			gl.BufferSubData(gl.ARRAY_BUFFER, 0, len(bgQuad)*4, gl.Ptr(bgQuad))
			gl.DrawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, 1)
			gl.BindTexture(gl.TEXTURE_2D, atlasTex)
		}

		nInst := 0
		nInst = pushInst(nInst, pfX0-6*scaleY, 0, totalPFW+12*scaleY, float32(height), whiteUV, 0.04, 0.05, 0.08, laneAlpha*0.95)
		for col := 0; col < k; col++ {
			cc := layout.ColumnColors[col]
			nInst = pushInst(nInst, colXs[col], 0, colWidths[col], float32(height), whiteUV,
				float32(cc.R)/255.0, float32(cc.G)/255.0, float32(cc.B)/255.0, laneAlpha)
		}

		curScroll := bm.ScrollAt(tMap)
		// 1. Stage Chrome: StageLeft / StageRight + Column Dividers + StageHint + StageLight
		if hasStageLeft {
			slW := float32(math.Max(4.0*float64(scaleY), float64(12.0*scaleY)))
			nInst = pushInst(nInst, pfX0-slW, 0, slW, float32(height), stageLeftUV, 1, 1, 1, 0.95)
		}
		if hasStageRight {
			srW := float32(math.Max(4.0*float64(scaleY), float64(12.0*scaleY)))
			nInst = pushInst(nInst, pfX0+totalPFW, 0, srW, float32(height), stageRightUV, 1, 1, 1, 0.95)
		}
		if layout.ColumnLineWidth > 0 {
			clw := float32(layout.ColumnLineWidth) * 0.74 * scaleY
			if clw < 1.0 {
				clw = 1.0
			}
			for col := 1; col < k; col++ {
				lx := colXs[col] - clw*0.5
				nInst = pushInst(nInst, lx, 0, clw, float32(height), whiteUV, 1, 1, 1, 0.22)
			}
		}

		if hasStageHint {
			shH := totalPFW / float32(math.Max(0.5, float64(stageHintUV.Aspect))) * 0.25 * 1.44225
			if shH < 24*scaleY {
				shH = 24 * scaleY
			}
			nInst = pushInst(nInst, pfX0, hitY-shH*0.5, totalPFW, shH, stageHintUV, 1, 1, 1, 0.92)
		}
		if layout.JudgementLine || !hasStageHint {
			nInst = pushInst(nInst, pfX0, hitY-1.5*scaleY, totalPFW, 3.0*scaleY, whiteUV, 0.92, 0.96, 1.0, 0.85)
		}

		// StageLight (LegacyColumnBackground: instant on, 250ms fade + scaleY collapse on release)
		keyMask := sim.KeyMaskAt(tMap)
		if hasStageLight {
			lightY := float32(layout.LightPosition) * scaleY
			if effUpsideDown {
				lightY = float32(height) - lightY
			}
			lightMaxH := float32(height) * 0.42
			for col := 0; col < k; col++ {
				pressed := (keyMask & (1 << col)) != 0
				f := float32(0.0)
				if pressed {
					f = 1.0
				} else {
					relAge := tMap - sim.LastReleaseBefore(col, tMap)
					if relAge >= 0 && relAge < 250.0 {
						f = float32(1.0 - relAge/250.0)
					}
				}
				if f > 0.01 {
					lh := lightMaxH * f
					ly := lightY - lh
					if effUpsideDown {
						ly = lightY
					}
					nInst = pushInst(nInst, colXs[col], ly, colWidths[col], lh, stageLightUV, 1, 1, 1, f*0.82)
				}
			}
		}

		// BarLines (150ms fade-out past HitPosition)
		if len(bm.BarlineScrolls) > 0 {
			minS := curScroll + minVisScrollDist*float64(rate)
			maxS := curScroll + maxVisScrollDist*float64(rate)
			bLo := sort.SearchFloat64s(bm.BarlineScrolls, minS)
			bHi := sort.Search(len(bm.BarlineScrolls), func(i int) bool { return bm.BarlineScrolls[i] > maxS })
			bc := layout.ColourBarline
			bh := float32(math.Max(1.0, layout.BarlineHeight*float64(scaleY)))
			for bi := bLo; bi < bHi; bi++ {
				ds := bm.BarlineScrolls[bi] - curScroll
				by := hitY - float32(ds)*scrollScale*scrollDir
				if by >= -4 && by <= float32(height)+4 {
					ba := float32(bc.A) / 255.0
					if ds < 0 {
						// Past hit line: fade out smoothly
						fade := float32(math.Max(0.0, 1.0+ds/(bm.ScrollPxPerMsBase*150.0+1e-6)))
						ba *= fade
					}
					if ba > 0.01 {
						nInst = pushInst(nInst, pfX0, by-bh*0.5, totalPFW, bh, whiteUV,
							float32(bc.R)/255.0, float32(bc.G)/255.0, float32(bc.B)/255.0, ba)
					}
				}
			}
		}

		// KeysUnderNotes (with 80ms release hold from LegacyKeyArea)
		if layout.KeysUnderNotes {
			for col := 0; col < k; col++ {
				relAge := tMap - sim.LastReleaseBefore(col, tMap)
				visPressed := ((keyMask & (1 << col)) != 0) || (relAge >= 0 && relAge < 80.0)
				uv := keyUpUVs[col]
				kh := keyUpHeights[col]
				if visPressed {
					uv = keyDnUVs[col]
					kh = keyDnHeights[col]
				}
				ky := float32(height) - kh
				if effUpsideDown {
					ky = 0
				}
				nInst = pushInst(nInst, colXs[col], ky, colWidths[col], kh, uv, 1, 1, 1, 1)
			}
		}

		loIdx, hiIdx := bm.VisibleScrollRange(curScroll+minVisScrollDist*float64(rate), curScroll+maxVisScrollDist*float64(rate))
		for oi := loIdx; oi < hiIdx; oi++ {
			obj := objs[oi]
			st := states[oi]
			col := obj.Column
			cxCol := colXs[col]
			cw := colWidths[col]
			nh := noteHeights[col]

			if obj.IsHold {
				if st.HasReleaseTime && tMap >= st.ReleaseTime && !st.Dropped {
					continue
				}
				isHolding := st.HasPressTime && tMap >= st.PressTime && (!st.HasReleaseTime || tMap < st.ReleaseTime)
				// DrawableHoldNote: do NOT snap/clamp head on early hold (tMap < obj.StartTime)
				isHoldingClamped := isHolding && tMap >= obj.StartTime
				yHead := hitY - float32(obj.StartScroll-curScroll)*scrollScale*scrollDir
				yTail := hitY - float32(obj.EndScroll-curScroll)*scrollScale*scrollDir
				if isHoldingClamped {
					yHead = hitY
				}
				hh := headHeights[col]
				th := tailHeights[col]
				// Smooth 60ms DarkGray dim on miss/drop (LegacyBodyPiece/Head/Tail)
				tint := float32(1.0)
				if st.HasMissingTime && tMap >= st.MissingStartTime {
					mt := float32(math.Min(1.0, (tMap-st.MissingStartTime)/60.0))
					tint = 1.0 - 0.55*mt
				}

				if !effUpsideDown {
					headTop := yHead - hh
					clipY := hitY - hh*0.5
					if sk.BodyHasTopCap[col] {
						// Percy / tail-in-body strip (e.g. Josh's skin): single non-overlapping strip from yTail down to bodyEndY
						bodyStartY := yTail
						bodyEndY := yHead - hh*0.5
						if isHoldingClamped && bodyEndY > clipY {
							bodyEndY = clipY
						}
						capH := cw / float32(math.Max(0.15, float64(tailUVs[col].Aspect)))
						if bodyStartY > float32(height)+hh || yHead < -hh {
							continue
						}
						if bodyEndY > bodyStartY {
							splitY := bodyStartY + capH
							if bodyEndY >= splitY {
								nInst = pushInst(nInst, cxCol, bodyStartY, cw, capH, tailUVs[col], tint, tint, tint, 1.0)
								nInst = pushInst(nInst, cxCol, splitY, cw, bodyEndY-splitY, bodyUVs[col], tint, tint, tint, 1.0)
							} else {
								visH := bodyEndY - bodyStartY
								tuv := tailUVs[col]
								tuv.V1 = tuv.V0 + (tuv.V1-tuv.V0)*(visH/capH)
								nInst = pushInst(nInst, cxCol, bodyStartY, cw, visH, tuv, tint, tint, tint, 1.0)
							}
						}
						nInst = pushInst(nInst, cxCol, headTop, cw, hh, headUVs[col], tint, tint, tint, 1.0)
					} else {
						bodyBot := yHead - hh*0.5
						bodyTop := yTail - th*0.5
						if isHoldingClamped && bodyBot > clipY {
							bodyBot = clipY
						}
						maxH := hh
						if th > maxH {
							maxH = th
						}
						if bodyTop > float32(height)+maxH || yHead < -maxH {
							continue
						}
						if bodyBot > bodyTop && yTail < yHead {
							nInst = pushInst(nInst, cxCol, bodyTop, cw, bodyBot-bodyTop, bodyUVs[col], tint, tint, tint, 1.0)
						}
						// Progressive UV clipping of LN Tail at clipY when held
						tailTop := yTail - th
						tailBot := yTail
						if isHoldingClamped {
							if tailTop < clipY {
								if tailBot > clipY {
									visH := clipY - tailTop
									frac := visH / th
									tuv := tailUVs[col]
									tuv.V1 = tuv.V0 + (tuv.V1-tuv.V0)*frac
									nInst = pushInst(nInst, cxCol, tailTop, cw, visH, tuv, tint, tint, tint, 1.0)
								} else {
									nInst = pushInst(nInst, cxCol, tailTop, cw, th, tailUVs[col], tint, tint, tint, 1.0)
								}
							}
						} else if yTail < yHead {
							nInst = pushInst(nInst, cxCol, tailTop, cw, th, tailUVs[col], tint, tint, tint, 1.0)
						}
						nInst = pushInst(nInst, cxCol, headTop, cw, hh, headUVs[col], tint, tint, tint, 1.0)
					}
				} else {
					headTop := yHead
					clipY := hitY + hh*0.5
					if sk.BodyHasTopCap[col] {
						bodyStartY := yTail
						bodyEndY := yHead + hh*0.5
						if isHoldingClamped && bodyEndY < clipY {
							bodyEndY = clipY
						}
						capH := cw / float32(math.Max(0.15, float64(tailUVs[col].Aspect)))
						if yHead > float32(height)+hh || bodyStartY < -hh {
							continue
						}
						if bodyStartY > bodyEndY {
							splitY := bodyStartY - capH
							tuv := tailUVs[col]
							tuv.V0, tuv.V1 = tuv.V1, tuv.V0
							if bodyEndY <= splitY {
								nInst = pushInst(nInst, cxCol, splitY, cw, capH, tuv, tint, tint, tint, 1.0)
								nInst = pushInst(nInst, cxCol, bodyEndY, cw, splitY-bodyEndY, bodyUVs[col], tint, tint, tint, 1.0)
							} else {
								visH := bodyStartY - bodyEndY
								tuv.V0 = tuv.V1 - (tuv.V1-tuv.V0)*(visH/capH)
								nInst = pushInst(nInst, cxCol, bodyEndY, cw, visH, tuv, tint, tint, tint, 1.0)
							}
						}
						nInst = pushInst(nInst, cxCol, headTop, cw, hh, headUVs[col], tint, tint, tint, 1.0)
					} else {
						bodyTop := yHead + hh*0.5
						bodyBot := yTail + th*0.5
						if isHoldingClamped && bodyTop < clipY {
							bodyTop = clipY
						}
						maxH := hh
						if th > maxH {
							maxH = th
						}
						if yHead > float32(height)+maxH || bodyBot < -maxH {
							continue
						}
						if bodyBot > bodyTop && yTail > yHead {
							nInst = pushInst(nInst, cxCol, bodyTop, cw, bodyBot-bodyTop, bodyUVs[col], tint, tint, tint, 1.0)
						}
						tailTop := yTail
						tailBot := yTail + th
						tuv := tailUVs[col]
						tuv.V0, tuv.V1 = tuv.V1, tuv.V0 // flip back for upscroll
						if isHoldingClamped {
							if tailBot > clipY {
								if tailTop < clipY {
									visH := tailBot - clipY
									frac := visH / th
									tuv.V0 = tuv.V1 - (tuv.V1-tuv.V0)*frac
									nInst = pushInst(nInst, cxCol, clipY, cw, visH, tuv, tint, tint, tint, 1.0)
								} else {
									nInst = pushInst(nInst, cxCol, tailTop, cw, th, tuv, tint, tint, tint, 1.0)
								}
							}
						} else if yTail > yHead {
							nInst = pushInst(nInst, cxCol, tailTop, cw, th, tuv, tint, tint, tint, 1.0)
						}
						nInst = pushInst(nInst, cxCol, headTop, cw, hh, headUVs[col], tint, tint, tint, 1.0)
					}
				}
			} else {
				if st.HasHitTime && !st.Missed && tMap >= st.HitTime {
					continue
				}
				yNote := hitY - float32(obj.StartScroll-curScroll)*scrollScale*scrollDir
				noteTop := yNote - nh
				if effUpsideDown {
					noteTop = yNote
				}
				if noteTop < -nh || noteTop > float32(height)+nh {
					continue
				}
				tint, alpha := float32(1.0), float32(1.0)
				if st.Missed && st.HasHitTime && tMap >= st.HitTime {
					age := tMap - st.HitTime
					if age >= 150.0 {
						continue
					}
					mt := float32(math.Min(1.0, age/60.0))
					tint = 1.0 - 0.55*mt
					alpha = float32(math.Max(0.0, 1.0-age/150.0))
				}
				nInst = pushInst(nInst, cxCol, noteTop, cw, nh, noteUVs[col], tint, tint, tint, alpha)
			}
		}

		if !layout.KeysUnderNotes {
			for col := 0; col < k; col++ {
				relAge := tMap - sim.LastReleaseBefore(col, tMap)
				visPressed := ((keyMask & (1 << col)) != 0) || (relAge >= 0 && relAge < 80.0)
				uv := keyUpUVs[col]
				kh := keyUpHeights[col]
				if visPressed {
					uv = keyDnUVs[col]
					kh = keyDnHeights[col]
				}
				ky := float32(height) - kh
				if effUpsideDown {
					ky = 0
				}
				nInst = pushInst(nInst, colXs[col], ky, colWidths[col], kh, uv, 1, 1, 1, 1)
			}
		}

		if cfg.HitLighting {
			lastColHit := make([]float64, k)
			for i := range lastColHit {
				lastColHit[i] = -1e9
			}
			for _, ev := range sim.RecentHitEvents(tMap, 140.0, 20) {
				if ev.Judgement != "0" && ev.TimeMs > lastColHit[ev.Column] {
					lastColHit[ev.Column] = ev.TimeMs
				}
			}
			for col := 0; col < k; col++ {
				age := tMap - lastColHit[col]
				if age >= 0 && age < 140.0 {
					fa := float32(1.0 - age/140.0)
					ls := colWidths[col] * 1.45
					nInst = pushInst(nInst, colXs[col]+(colWidths[col]-ls)*0.5, hitY-ls*0.5, ls, ls, lightUV, 1, 1, 1, fa*0.85)
				}
			}
		}

		// Visual Mod Overlays (osu!mania HD / FI / FL) over playfield, underneath HUD
		hasHD := (rep.Mods & replay.ModHidden) != 0
		hasFI := (rep.Mods & replay.ModFadeIn) != 0
		hasFL := (rep.Mods & replay.ModFlashlight) != 0
		if hasHD || hasFI || hasFL {
			pfCombo, _, _, _ := sim.StatsAt(tMap)
			gradFlipUV := UVRect{U0: gradVUV.U0, V0: gradVUV.V1, U1: gradVUV.U1, V1: gradVUV.V0, Aspect: gradVUV.Aspect}
			if hasHD {
				cov := math.Min(400.0, 160.0+float64(pfCombo)*0.5) / 768.0
				covH := float32(cov) * float32(height)
				gradH := float32(math.Min(float64(covH)*0.45, float64(56.0*scaleY)))
				if !effUpsideDown {
					topY := hitY - covH
					nInst = pushInst(nInst, pfX0, topY, totalPFW, gradH, gradVUV, 1, 1, 1, 1)
					if covH > gradH {
						nInst = pushInst(nInst, pfX0, topY+gradH, totalPFW, covH-gradH, whiteUV, 0, 0, 0, 1)
					}
				} else {
					if covH > gradH {
						nInst = pushInst(nInst, pfX0, hitY, totalPFW, covH-gradH, whiteUV, 0, 0, 0, 1)
					}
					nInst = pushInst(nInst, pfX0, hitY+covH-gradH, totalPFW, gradH, gradFlipUV, 1, 1, 1, 1)
				}
			}
			if hasFI {
				cov := math.Min(400.0, 160.0+float64(pfCombo)*0.5) / 768.0
				covH := float32(cov) * float32(height)
				gradH := float32(math.Min(float64(covH)*0.45, float64(56.0*scaleY)))
				if !effUpsideDown {
					if covH > gradH {
						nInst = pushInst(nInst, pfX0, 0, totalPFW, covH-gradH, whiteUV, 0, 0, 0, 1)
					}
					nInst = pushInst(nInst, pfX0, covH-gradH, totalPFW, gradH, gradFlipUV, 1, 1, 1, 1)
				} else {
					topY := float32(height) - covH
					nInst = pushInst(nInst, pfX0, topY, totalPFW, gradH, gradVUV, 1, 1, 1, 1)
					if covH > gradH {
						nInst = pushInst(nInst, pfX0, topY+gradH, totalPFW, covH-gradH, whiteUV, 0, 0, 0, 1)
					}
				}
			}
			if hasFL {
				comboScale := 1.0
				if pfCombo >= 200 {
					comboScale = 0.625
				} else if pfCombo >= 100 {
					comboScale = 0.8125
				}
				bandHalfH := float32(31.25*comboScale) * scaleY
				gradH := bandHalfH * 0.70
				midY := float32(height) * 0.5
				topClear := midY - bandHalfH
				botClear := midY + bandHalfH
				if topClear-gradH > 0 {
					nInst = pushInst(nInst, 0, 0, float32(width), topClear-gradH, whiteUV, 0, 0, 0, 1)
				}
				nInst = pushInst(nInst, 0, topClear-gradH, float32(width), gradH, gradFlipUV, 1, 1, 1, 1)
				nInst = pushInst(nInst, 0, botClear, float32(width), gradH, gradVUV, 1, 1, 1, 1)
				if botClear+gradH < float32(height) {
					nInst = pushInst(nInst, 0, botClear+gradH, float32(width), float32(height)-(botClear+gradH), whiteUV, 0, 0, 0, 1)
				}
			}
		}

		if nInst > 0 {
			gl.BindBuffer(gl.ARRAY_BUFFER, instVBO)
			gl.BufferSubData(gl.ARRAY_BUFFER, 0, nInst*floatsPerInst*4, gl.Ptr(instCPU))
			gl.DrawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, int32(nInst))
		}
	}

	renderHUDAndIntroPass := func(videoSec, tMap float64) {
		gl.BindTexture(gl.TEXTURE_2D, atlasTex)
		nInst := 0
		keyMask := sim.KeyMaskAt(tMap)
		combo, score, acc, lastEv := sim.StatsAt(tMap)
		counts, hpVal := sim.ExtendedStatsAt(tMap)

		// LegacyManiaJudgementPiece: 220ms elastic pop at ScorePosition
		if lastEv != nil {
			evAge := tMap - lastEv.TimeMs
			if evAge >= 0 && evAge < 220.0 {
				juv := atlas.Entries["judge_"+lastEv.Judgement]
				var alpha float32
				if evAge < 20.0 {
					t := evAge / 20.0
					alpha = float32(1.0 - (1.0-t)*(1.0-t))
				} else if evAge < 180.0 {
					alpha = 1.0
				} else {
					t := (evAge - 180.0) / 40.0
					alpha = float32(math.Max(0.0, 1.0-t*t))
				}
				var pop float32
				if lastEv.Judgement == "0" {
					t := math.Min(1.0, evAge/100.0)
					pop = float32(1.2 - 0.2*(1.0-(1.0-t)*(1.0-t)))
				} else if evAge < 40.0 {
					pop = float32(0.8 + 0.2*(evAge/40.0))
				} else if evAge < 80.0 {
					pop = float32(0.85 - 0.15*((evAge-40.0)/40.0))
				} else if evAge < 180.0 {
					pop = 0.70
				} else {
					t := (evAge - 180.0) / 40.0
					pop = float32(0.70 - 0.30*t*t)
				}
				jw := 168.0 * scaleY * pop
				asp := juv.Aspect
				if asp < 0.2 {
					asp = 0.2
				}
				jh := jw / asp
				scoreY := float32(layout.ScorePosition) * scaleY
				if effUpsideDown {
					scoreY = float32(height) - scoreY
				}
				nInst = pushInst(nInst, pfX0+(totalPFW-jw)*0.5, scoreY-jh*0.5, jw, jh, juv, 1, 1, 1, alpha)
			}
		}

		// LegacyManiaComboCounter: 300ms vertical stretch pop at ComboPosition
		if combo > 0 {
			lastComboT, _ := sim.ComboAnimAt(tMap)
			cAge := tMap - lastComboT
			stretchY := float32(1.0)
			if cAge >= 0 && cAge < 300.0 {
				t := cAge / 300.0
				out := 1.0 - (1.0-t)*(1.0-t)
				stretchY = float32(1.4 - 0.4*out)
			}
			cStr := strconv.Itoa(combo)
			cScale := float32(0.72) * scaleY * 0.45
			cTotal := float32(0)
			for _, ch := range cStr {
				if glp, ok := glyphAtlas.Glyphs[ch]; ok {
					cTotal += glp.Advance * cScale
				} else {
					cTotal += 24 * cScale
				}
			}
			comboY := float32(layout.ComboPosition) * scaleY
			if effUpsideDown {
				comboY = float32(height) - comboY
			}
			cx := pfX0 + (totalPFW-cTotal)*0.5
			chH := float32(glyphAtlas.LineHeight) * cScale * stretchY
			cy := comboY - chH*0.5
			for _, ch := range cStr {
				glp, ok := glyphAtlas.Glyphs[ch]
				if !ok {
					cx += 24 * cScale
					continue
				}
				guv := UVRect{
					U0: glyphUV.U0 + glp.U0*gUSpan,
					V0: glyphUV.V0,
					U1: glyphUV.U0 + glp.U1*gUSpan,
					V1: glyphUV.V1,
				}
				nInst = pushInst(nInst, cx, cy, glp.Width*cScale, chH, guv, 1, 1, 1, 0.96)
				cx += glp.Advance * cScale
			}
		}

		sRes := float32(height) / 1080.0
		progAll := float32(timedDiff.ProgressAt(tMap))

		// 0. Top-Left: Circular Progress Ring + Map Header (Design F revised, zero-box floating)
		ringSize := 82.0 * sRes
		ringX := 28.0 * sRes
		ringY := 24.0 * sRes
		ringCX := ringX + ringSize*0.5
		ringCY := ringY + ringSize*0.5
		nInst = pushInst(nInst, ringX, ringY, ringSize, ringSize, ringDiscUV, 1, 1, 1, 1)
		arcR := ringSize*0.5 - 3.5*sRes
		arcSegs := int(math.Round(float64(progAll) * 48.0))
		for si := 0; si < arcSegs; si++ {
			ang := -math.Pi*0.5 + (float64(si)/48.0)*2.0*math.Pi
			ax := ringCX + float32(math.Cos(ang))*arcR
			ay := ringCY + float32(math.Sin(ang))*arcR
			dot := 4.5 * sRes
			nInst = pushInst(nInst, ax-dot*0.5, ay-dot*0.5, dot, dot, whiteUV, 0.43, 0.91, 0.72, 0.96)
		}
		elapSec := int(math.Max(0, math.Floor((tMap-videoStartMapMs)/1000.0/rate)))
		tStr := fmt.Sprintf("%02d:%02d", elapSec/60, elapSec%60)
		tScale := 0.25 * scaleY * 0.45
		tEstW := float32(0)
		for _, ch := range tStr {
			if glp, ok := glyphAtlas.Glyphs[ch]; ok {
				tEstW += glp.Advance * tScale
			} else {
				tEstW += 16 * tScale
			}
		}
		nInst = pushText(nInst, tStr, ringCX-tEstW*0.5, ringCY-float32(glyphAtlas.LineHeight)*tScale*0.5, tScale, 1, 1, 1, 0.96, false)

		hwImg := float32(headerImg.Bounds().Dx()) * sRes
		hhImg := float32(headerImg.Bounds().Dy()) * sRes
		nInst = pushInst(nInst, ringX+ringSize+18.0*sRes, ringY-2.0*sRes, hwImg, hhImg, headerUV, 1, 1, 1, 1)

		// 1. Top-Right: Clean floating Score (with commas) + Accuracy (zero box)
		if cfg.ShowScoreAcc {
			hudScale := float32(0.50) * scaleY * 0.45
			rx := float32(width) - 34.0*sRes
			nInst = pushText(nInst, formatWithCommas(score), rx, 20.0*sRes, hudScale*1.12, 1, 1, 1, 0.98, true)
			nInst = pushText(nInst, fmt.Sprintf("%.2f%%", acc), rx, 78.0*sRes, hudScale*0.58, 0.59, 0.96, 0.82, 0.94, true)
		}

		// 2. HP Bar
		if cfg.ShowHPBar {
			hpX := pfX0 + totalPFW + 10.0*scaleY
			hpHFull := float32(height) * 0.62
			hpYBot := float32(height) * 0.82
			hpW := 8.0 * scaleY
			nInst = pushInst(nInst, hpX, hpYBot-hpHFull, hpW, hpHFull, whiteUV, 0.08, 0.10, 0.16, 0.78)
			fillH := hpHFull * float32(math.Max(0.05, math.Min(1.0, hpVal)))
			rHP, gHP, bHP := float32(0.28), float32(0.84), float32(1.0)
			if hpVal < 0.3 {
				rHP, gHP, bHP = 0.95, 0.25, 0.35
			}
			nInst = pushInst(nInst, hpX+1, hpYBot-fillH, hpW-2, fillH, whiteUV, rHP, gHP, bHP, 0.95)
		}

		// 3. UR / Hit-Error Bar (osu!stable ScoreMeter = Error design, bottom-center, compact)
		if cfg.ShowURBar {
			urScale := float32(1.25) * scaleY
			urW := 180.0 * urScale
			stripH := 3.2 * urScale
			bgH := stripH * 4.2
			urCX := pfX0 + totalPFW*0.5
			urY := float32(height) - bgH*0.5 - 12.0*scaleY
			maxErr := math.Max(1.0, hw.W50)

			// Dark translucent backdrop
			nInst = pushInst(nInst, urCX-urW*0.5-6.0*scaleY, urY-bgH*0.5, urW+12.0*scaleY, bgH, whiteUV, 0.02, 0.03, 0.06, 0.72)

			// Colored judgement windows (osu!stable HitErrorMeter palette)
			zones := []struct {
				win        float64
				r, g, b, a float32
			}{
				{hw.W50, 0.98, 0.18, 0.14, 0.78},
				{hw.W100, 0.85, 0.68, 0.27, 0.85},
				{hw.W200, 0.44, 0.98, 0.18, 0.88},
				{hw.W300, 0.20, 0.80, 1.00, 0.92},
				{hw.W300g, 0.58, 0.95, 1.00, 0.96},
			}
			for _, z := range zones {
				zw := float32(z.win/maxErr) * urW
				nInst = pushInst(nInst, urCX-zw*0.5, urY-stripH*0.5, zw, stripH, whiteUV, z.r, z.g, z.b, z.a)
			}

			// Center reference line
			nInst = pushInst(nInst, urCX-1.0*scaleY, urY-bgH*0.46, 2.0*scaleY, bgH*0.92, whiteUV, 1, 1, 1, 0.92)

			// BarHitErrorMeter: 100ms OutQuint fade-in, 5000ms fade-out, EMA (alpha=0.1) moving average
			recentHits := sim.RecentHitEvents(tMap, 5000.0, 50)
			emaErr := 0.0
			hasEMA := false
			sumSq := 0.0
			sumErr := 0.0
			urCount := 0
			for _, ev := range recentHits {
				if ev.Judgement == "0" {
					continue
				}
				age := math.Max(0, tMap-ev.TimeMs)
				var ta float32
				if age < 100.0 {
					t := age / 100.0
					ta = float32(0.75 * (1.0 - math.Pow(1.0-t, 5.0)))
				} else {
					ta = float32(math.Max(0, 1.0-(age-100.0)/4900.0) * 0.75)
				}
				norm := math.Max(-1, math.Min(1, ev.ErrorMs/maxErr))
				tx := urCX + float32(norm)*(urW*0.5)

				tr, tg, tb := float32(0.58), float32(0.95), float32(1.0)
				switch ev.Judgement {
				case "300":
					tr, tg, tb = 0.20, 0.80, 1.0
				case "200":
					tr, tg, tb = 0.44, 0.98, 0.18
				case "100":
					tr, tg, tb = 0.85, 0.68, 0.27
				case "50":
					tr, tg, tb = 0.98, 0.18, 0.14
				}
				tickW := 2.2 * scaleY
				tickH := bgH * 0.82
				nInst = pushInst(nInst, tx-tickW*0.5, urY-tickH*0.5, tickW, tickH, whiteUV, tr, tg, tb, ta)

				if !hasEMA {
					emaErr = ev.ErrorMs
					hasEMA = true
				} else {
					emaErr = emaErr*0.9 + ev.ErrorMs*0.1
				}
				sumErr += ev.ErrorMs
				sumSq += ev.ErrorMs * ev.ErrorMs
				urCount++
			}

			// Moving average indicator bar above UR meter (EMA)
			if hasEMA {
				normAvg := math.Max(-1, math.Min(1, emaErr/maxErr))
				ax := urCX + float32(normAvg)*(urW*0.5)
				nInst = pushInst(nInst, ax-3.5*scaleY, urY-bgH*0.5-5.0*scaleY, 7.0*scaleY, 4.0*scaleY, whiteUV, 0.0, 1.0, 1.0, 0.95)
			}

			// Live UR readout
			if urCount >= 2 {
				meanAll := sumErr / float64(urCount)
				variance := math.Max(0.0, sumSq/float64(urCount)-meanAll*meanAll)
				urVal := 10.0 * math.Sqrt(variance)
				urScaleTxt := float32(0.24) * scaleY * 0.45
				nInst = pushText(nInst, fmt.Sprintf("%.1fUR", urVal), urCX+urW*0.5+14.0*scaleY, urY-bgH*0.32, urScaleTxt, 0.82, 0.90, 1.0, 0.88, false)
			}
		}

		// 4. Judgement Counter (Design B borderless floating list, hugging right side of playfield)
		if cfg.ShowJudgementCounter {
			jcW := 180.0 * sRes
			jcRowH := 38.0 * sRes
			jcX := pfX0 + totalPFW + 46.0*sRes
			if jcX+jcW > float32(width)-20.0*sRes {
				jcX = float32(width) - jcW - 20.0*sRes
			}
			jcY := float32(height) * 0.352
			jLabels := [6]string{"MARV", "PF", "GRT", "GD", "BAD", "MISS"}
			jColors := [6][3]float32{
				{0.49, 0.91, 1.0},
				{1.0, 0.85, 0.31},
				{0.38, 0.91, 0.52},
				{0.38, 0.66, 1.0},
				{0.81, 0.52, 1.0},
				{1.0, 0.34, 0.38},
			}
			jScaleLbl := 0.24 * scaleY * 0.45
			jScaleVal := 0.28 * scaleY * 0.45
			for i := 0; i < 6; i++ {
				ry := jcY + float32(i)*jcRowH
				c := jColors[i]
				nInst = pushInst(nInst, jcX, ry+5.0*sRes, 4.0*sRes, 22.0*sRes, whiteUV, c[0], c[1], c[2], 0.96)
				nInst = pushText(nInst, jLabels[i], jcX+16.0*sRes, ry+4.0*sRes, jScaleLbl, c[0], c[1], c[2], 0.96, false)
				nInst = pushText(nInst, strconv.Itoa(counts[i]), jcX+jcW, ry+2.0*sRes, jScaleVal, 1.0, 1.0, 1.0, 0.98, true)
			}
			if cfg.ShowEarlyLate {
				earlyCnt, lateCnt := sim.EarlyLateAt(tMap)
				divY := jcY + 6.0*jcRowH + 4.0*sRes
				nInst = pushInst(nInst, jcX, divY, jcW, 1.0*sRes, whiteUV, 1.0, 1.0, 1.0, 0.25)
				elScale := 0.21 * scaleY * 0.45
				nInst = pushText(nInst, fmt.Sprintf("EARLY %d", earlyCnt), jcX, divY+10.0*sRes, elScale, 0.38, 0.65, 0.98, 0.96, false)
				nInst = pushText(nInst, fmt.Sprintf("LATE %d", lateCnt), jcX+jcW, divY+10.0*sRes, elScale, 0.98, 0.57, 0.24, 0.96, true)
			}
		}

		// 5. Bottom-Right: Stacked Player + Standalone PP (live / max) + Minimal Key Overlay + KPS
		rxBR := float32(width) - 34.0*sRes
		if cfg.ShowKeyOverlay {
			koBox := float32(26.0) * sRes
			maxBox := (180.0 * sRes) / float32(max(1, k))
			if maxBox < koBox {
				koBox = maxBox
			}
			koGap := 6.0 * sRes
			koTotalW := float32(k)*koBox + float32(max(0, k-1))*koGap
			kps := sim.KPSAt(tMap, rate)
			kpsScale := float32(0.24) * scaleY * 0.45
			koY := float32(height) - 82.0*sRes
			koX := rxBR - koTotalW - 102.0*sRes
			for col := 0; col < k; col++ {
				kx := koX + float32(col)*(koBox+koGap)
				if (keyMask & (1 << col)) != 0 {
					nInst = pushInst(nInst, kx, koY, koBox, koBox, whiteUV, 0.43, 0.91, 0.72, 0.95)
				} else {
					nInst = pushInst(nInst, kx, koY, koBox, koBox, whiteUV, 1.0, 1.0, 1.0, 0.16)
				}
			}
			nInst = pushText(nInst, fmt.Sprintf("%d KPS", kps), rxBR, koY+1.0*sRes, kpsScale, 0.59, 0.96, 0.82, 0.94, true)
		}

		if cfg.ShowPPCounter {
			liveSR := timedDiff.StarRatingAt(tMap)
			livePP := difficulty.CalculateManiaPPFromCounts(
				liveSR, counts[0], counts[1], counts[2], counts[3], counts[4], counts[5], rep.Mods,
			)
			ptW := float32(playerTagImg.Bounds().Dx()) * sRes
			ptH := float32(playerTagImg.Bounds().Dy()) * sRes
			nInst = pushInst(nInst, rxBR-ptW, float32(height)-160.0*sRes, ptW, ptH, playerTagUV, 1, 1, 1, 1)
			ppStr := fmt.Sprintf("%dpp / %dpp", int(math.Round(livePP)), int(math.Round(meta.PPAchieved)))
			ppTextScale := float32(0.32) * scaleY * 0.45
			nInst = pushText(nInst, ppStr, rxBR, float32(height)-122.0*sRes, ppTextScale, 0.43, 0.91, 0.72, 0.98, true)
		}

		// 5b. Bottom-Left: Clean "current / maxx" Combo (running peak player combo) + 2x Supersampled FastGraph Strain Graph
		maxObjCombo := sim.MaxComboAt(tMap)
		if combo > maxObjCombo {
			maxObjCombo = combo
		}
		cStrBL := strconv.Itoa(combo)
		cMaxBL := fmt.Sprintf("/ %dx", maxObjCombo)
		cScaleBig := 0.48 * scaleY * 0.45
		cScaleSm := 0.30 * scaleY * 0.45
		blX := 34.0 * sRes
		blY := float32(height) - 166.0*sRes
		nInst = pushText(nInst, cStrBL, blX, blY, cScaleBig, 1, 1, 1, 0.98, false)
		cBigW := float32(0)
		for _, ch := range cStrBL {
			if glp, ok := glyphAtlas.Glyphs[ch]; ok {
				cBigW += glp.Advance * cScaleBig
			} else {
				cBigW += 22 * cScaleBig
			}
		}
		nInst = pushText(nInst, cMaxBL, blX+cBigW+10.0*sRes, blY+14.0*sRes, cScaleSm, 0.80, 0.86, 0.95, 0.88, false)

		if cfg.ShowStrainGraph && len(timedDiffPre.SectionStrains) > 1 {
			sgW := 560.0 * sRes
			sgH := 88.0 * sRes
			sgX := 28.0 * sRes
			sgY := float32(height) - 108.0*sRes
			splitU := float32(math.Max(0.0, math.Min(1.0, float64(progAll))))
			if splitU > 0.001 {
				leftUV := fgPlayedUV
				leftUV.U1 = fgPlayedUV.U0 + (fgPlayedUV.U1-fgPlayedUV.U0)*splitU
				nInst = pushInst(nInst, sgX, sgY, sgW*splitU, sgH, leftUV, 1, 1, 1, 1)
			}
			if splitU < 0.999 {
				rightUV := fgUnplayedUV
				rightUV.U0 = fgUnplayedUV.U0 + (fgUnplayedUV.U1-fgUnplayedUV.U0)*splitU
				nInst = pushInst(nInst, sgX+sgW*splitU, sgY, sgW*(1.0-splitU), sgH, rightUV, 1, 1, 1, 1)
			}
			phX := sgX + splitU*sgW
			nInst = pushInst(nInst, phX-1.0*sRes, sgY+8.0*sRes, 2.0*sRes, sgH-14.0*sRes, whiteUV, 1.0, 1.0, 1.0, 0.88)
		}

		// 6. Animated Video Intro Overlay
		if cfg.IntroDuration > 0 {
			if vis, slideNorm, introAlpha := IntroAnimationState(videoSec, cfg.IntroDuration); vis && introAlpha > 0.01 {
				iw := float32(introImg.Bounds().Dx()) * (float32(height) / 1080.0)
				ih := float32(introImg.Bounds().Dy()) * (float32(height) / 1080.0)
				ix := 42.0*(float32(width)/1920.0) - float32(slideNorm)*260.0
				iy := float32(height) - ih - 42.0*(float32(height)/1080.0)
				nInst = pushInst(nInst, ix, iy, iw, ih, introUV, 1, 1, 1, float32(introAlpha))
			}
		}

		// 7. osu!lazer-style Ending Results Screen
		if cfg.EndingDuration > 0 && tMap >= bm.LastObjectTime+1000.0 {
			endingStartSec := totalVideoSec - cfg.EndingDuration
			if evis, dimA, cardA, slideY, sc := EndingAnimationState(videoSec, endingStartSec, cfg.EndingDuration); evis && cardA > 0.01 {
				nInst = pushInst(nInst, 0, 0, float32(width), float32(height), whiteUV, 0.03, 0.04, 0.07, float32(dimA))
				sRes := float32(height) / 1080.0
				ew := float32(endingImg.Bounds().Dx()) * sRes * float32(sc)
				eh := float32(endingImg.Bounds().Dy()) * sRes * float32(sc)
				ex := (float32(width) - ew) * 0.5
				ey := (float32(height)-eh)*0.5 + float32(slideY)*sRes
				nInst = pushInst(nInst, ex, ey, ew, eh, endingUV, 1, 1, 1, float32(cardA))
			}
		}

		if nInst > 0 {
			gl.BindBuffer(gl.ARRAY_BUFFER, instVBO)
			gl.BufferSubData(gl.ARRAY_BUFFER, 0, nInst*floatsPerInst*4, gl.Ptr(instCPU))
			gl.DrawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, int32(nInst))
		}
	}

	dtFrameSec := 1.0 / float64(fps)
	shutterSec := dtFrameSec * cfg.MBIntensity

	tRenderStart := time.Now()
	fmt.Printf("STAGE rendering total_frames=%d\n", totalFrames)

	for frameIdx := 0; frameIdx < totalFrames; frameIdx++ {
		videoSec := float64(frameIdx) / float64(fps)
		tMap := videoStartMapMs + videoSec*1000.0*rate

		if mbActive {
			// 1. Clear GL_RGBA16F accumulation FBO
			gl.BindFramebuffer(gl.FRAMEBUFFER, accumFBO)
			gl.ClearColor(0, 0, 0, 0)
			gl.Clear(gl.COLOR_BUFFER_BIT)

			// 2. Render N sub-frames of playfield/notes only & accumulate in 16-bit float
			for s := 0; s < cfg.MBSamples; s++ {
				frac := float64(s) / float64(cfg.MBSamples-1)
				sampleSec := videoSec - shutterSec*(1.0-frac)
				tMapSub := videoStartMapMs + sampleSec*1000.0*rate

				gl.BindFramebuffer(gl.FRAMEBUFFER, subFBO)
				gl.Enable(gl.BLEND)
				gl.BlendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA)
				renderPlayfieldPass(tMapSub)

				gl.BindFramebuffer(gl.FRAMEBUFFER, accumFBO)
				gl.BlendFunc(gl.ONE, gl.ONE)
				gl.BindTexture(gl.TEXTURE_2D, subTex)
				gl.BindBuffer(gl.ARRAY_BUFFER, instVBO)
				gl.BufferSubData(gl.ARRAY_BUFFER, 0, len(subBlitQuad)*4, gl.Ptr(subBlitQuad))
				gl.DrawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, 1)
			}

			// 3. Blit blurred playfield to outFBO
			gl.BindFramebuffer(gl.FRAMEBUFFER, outFBO)
			gl.Disable(gl.BLEND)
			gl.BindTexture(gl.TEXTURE_2D, accumTex)
			gl.BindBuffer(gl.ARRAY_BUFFER, instVBO)
			gl.BufferSubData(gl.ARRAY_BUFFER, 0, len(finalBlitQuad)*4, gl.Ptr(finalBlitQuad))
			gl.DrawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, 1)

			// 4. Composite crisp HUD + Intro Card on top
			gl.Enable(gl.BLEND)
			gl.BlendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA)
			renderHUDAndIntroPass(videoSec, tMap)
		} else {
			gl.BindFramebuffer(gl.FRAMEBUFFER, outFBO)
			gl.Enable(gl.BLEND)
			gl.BlendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA)
			renderPlayfieldPass(tMap)
			renderHUDAndIntroPass(videoSec, tMap)
		}

		// Strictly 1x async PBO ReadPixels per output frame from outFBO
		if len(freePBOs) == 0 {
			drainPBOs(true, false)
		}
		pbo := <-freePBOs
		gl.BindBuffer(gl.PIXEL_PACK_BUFFER, pbo.handle)
		gl.PixelStorei(gl.PACK_ALIGNMENT, 1)
		gl.ReadPixels(0, 0, int32(width), int32(height), gl.RGBA, gl.UNSIGNED_BYTE, nil)
		gl.BindBuffer(gl.PIXEL_PACK_BUFFER, 0)
		pbo.sync = gl.FenceSync(gl.SYNC_GPU_COMMANDS_COMPLETE, 0)
		gl.Flush()
		pendingQueue = append(pendingQueue, pbo)
		drainPBOs(false, false)

		doneFrames := frameIdx + 1
		if doneFrames%15 == 0 || doneFrames == totalFrames {
			el := time.Since(tRenderStart).Seconds()
			if el < 1e-6 {
				el = 1e-6
			}
			curFPS := float64(doneFrames) / el
			eta := float64(totalFrames-doneFrames) / math.Max(1e-6, curFPS)
			if eta < 0 {
				eta = 0
			}
			fmt.Printf("PROGRESS frame=%d/%d fps=%.2f elapsed=%.2f eta=%.2f\n", doneFrames, totalFrames, curFPS, el, eta)
		}
	}

	drainPBOs(true, true)
	close(writeChan)
	wg.Wait()
	_ = ffStdin.Close()

	if err := cmd.Wait(); err != nil {
		return RenderStats{}, fmt.Errorf("ffmpeg failed: %w: %s", err, ffStderr.String())
	}
	if writeErr != nil {
		return RenderStats{}, fmt.Errorf("pipe write error: %w", writeErr)
	}

	elapsed := time.Since(tRenderStart).Seconds()
	if elapsed < 1e-6 {
		elapsed = 1e-6
	}
	return RenderStats{
		TotalFrames:   totalFrames,
		RenderTimeSec: elapsed,
		AvgFPS:        float64(totalFrames) / elapsed,
	}, nil
}
