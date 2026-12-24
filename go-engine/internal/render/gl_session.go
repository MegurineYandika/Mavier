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
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/go-gl/gl/v3.3-core/gl"
	"github.com/go-gl/glfw/v3.3/glfw"
	xdraw "golang.org/x/image/draw"

	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/config"
)

const modeMaxInstances = 16384
const modeFloatsPerInst = 12

type modeGLSession struct {
	width, height, fps int
	cfg                config.RenderConfig
	window             *glfw.Window
	prog               uint32
	uResLoc            int32
	uAtlasLoc          int32
	vao, quadVBO, instVBO uint32
	atlasTex           uint32
	bgTex              uint32
	fbo, fboTex        uint32
	accumFBO, accumTex uint32
	mbEnabled          bool
	mbSamples          int
	mbIntensity        float64
	instCPU            []float32
	nInst              int
	atlas              *TextureAtlas
	glyphAtlas         *GlyphAtlas
	glyphUV            UVRect
	whiteUV            UVRect

	// FFmpeg + PBO ring
	cmd           *exec.Cmd
	ffStdin       interface{ Write([]byte) (int, error); Close() error }
	ffStderr      strings.Builder
	tempAudioPath string
	freePBOs      chan *pboBuffer
	writeChan     chan *pboBuffer
	pendingQueue  []*pboBuffer
	writeErr      error
	wg            sync.WaitGroup
}

func newModeGLSession(
	bm *beatmap.Beatmap,
	atlas *TextureAtlas,
	glyphAtlas *GlyphAtlas,
	glyphUV, whiteUV UVRect,
	mixedPCMBytes []byte,
	outPath string,
	cfg config.RenderConfig,
	noAudio bool,
) (*modeGLSession, error) {
	runtime.LockOSThread()

	absOut, err := filepath.Abs(outPath)
	if err != nil {
		return nil, err
	}
	if err := os.MkdirAll(filepath.Dir(absOut), 0o755); err != nil {
		return nil, err
	}

	if err := glfw.Init(); err != nil {
		return nil, fmt.Errorf("glfw init: %w", err)
	}
	glfw.WindowHint(glfw.Visible, glfw.False)
	glfw.WindowHint(glfw.ContextVersionMajor, 3)
	glfw.WindowHint(glfw.ContextVersionMinor, 3)
	glfw.WindowHint(glfw.OpenGLProfile, glfw.OpenGLCoreProfile)
	glfw.WindowHint(glfw.OpenGLForwardCompatible, glfw.True)

	win, err := glfw.CreateWindow(16, 16, "MavierMode", nil, nil)
	if err != nil {
		glfw.Terminate()
		return nil, fmt.Errorf("glfw create window: %w", err)
	}
	win.MakeContextCurrent()
	if err := gl.Init(); err != nil {
		win.Destroy()
		glfw.Terminate()
		return nil, fmt.Errorf("gl init: %w", err)
	}

	prog, err := createProgram(vertexShaderSrc, fragmentShaderSrc)
	if err != nil {
		win.Destroy()
		glfw.Terminate()
		return nil, err
	}
	gl.UseProgram(prog)
	uResLoc := gl.GetUniformLocation(prog, gl.Str("u_resolution\x00"))
	uAtlasLoc := gl.GetUniformLocation(prog, gl.Str("u_atlas\x00"))
	gl.Uniform2f(uResLoc, float32(cfg.Width), float32(cfg.Height))
	gl.Uniform1i(uAtlasLoc, 0)

	fbo, fboTex, err := createFBO(cfg.Width, cfg.Height, gl.RGBA8, gl.UNSIGNED_BYTE, gl.LINEAR)
	if err != nil {
		win.Destroy()
		glfw.Terminate()
		return nil, err
	}
	var accumFBO, accumTex uint32
	if cfg.MBEnabled {
		accumFBO, accumTex, err = createFBO(cfg.Width, cfg.Height, gl.RGBA16F, gl.HALF_FLOAT, gl.LINEAR)
		if err != nil {
			win.Destroy()
			glfw.Terminate()
			return nil, err
		}
	}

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
	if bgImg := loadBackground(bm, cfg.Width, cfg.Height, cfg.BGDim); bgImg != nil {
		gl.GenTextures(1, &bgTex)
		gl.BindTexture(gl.TEXTURE_2D, bgTex)
		gl.TexImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, int32(cfg.Width), int32(cfg.Height), 0, gl.RGBA, gl.UNSIGNED_BYTE, gl.Ptr(bgImg.Pix))
		gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR)
		gl.TexParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR)
		gl.BindTexture(gl.TEXTURE_2D, atlasTex)
	}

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
	gl.BufferData(gl.ARRAY_BUFFER, modeMaxInstances*modeFloatsPerInst*4, nil, gl.DYNAMIC_DRAW)
	stride := int32(modeFloatsPerInst * 4)
	gl.EnableVertexAttribArray(1)
	gl.VertexAttribPointerWithOffset(1, 4, gl.FLOAT, false, stride, 0)
	gl.VertexAttribDivisor(1, 1)
	gl.EnableVertexAttribArray(2)
	gl.VertexAttribPointerWithOffset(2, 4, gl.FLOAT, false, stride, 16)
	gl.VertexAttribDivisor(2, 1)
	gl.EnableVertexAttribArray(3)
	gl.VertexAttribPointerWithOffset(3, 4, gl.FLOAT, false, stride, 32)
	gl.VertexAttribDivisor(3, 1)

	s := &modeGLSession{
		width:       cfg.Width,
		height:      cfg.Height,
		fps:         cfg.FPS,
		cfg:         cfg,
		window:      win,
		prog:        prog,
		uResLoc:     uResLoc,
		uAtlasLoc:   uAtlasLoc,
		vao:         vao,
		quadVBO:     quadVBO,
		instVBO:     instVBO,
		atlasTex:    atlasTex,
		bgTex:       bgTex,
		fbo:         fbo,
		fboTex:      fboTex,
		accumFBO:    accumFBO,
		accumTex:    accumTex,
		mbEnabled:   cfg.MBEnabled,
		mbSamples:   cfg.MBSamples,
		mbIntensity: cfg.MBIntensity,
		instCPU:     make([]float32, modeMaxInstances*modeFloatsPerInst),
		atlas:       atlas,
		glyphAtlas:  glyphAtlas,
		glyphUV:     glyphUV,
		whiteUV:     whiteUV,
	}

	// Build FFmpeg NVENC pipeline
	ffArgs := []string{
		"-y", "-v", "error",
		"-f", "rawvideo", "-pix_fmt", "rgba",
		"-s", fmt.Sprintf("%dx%d", cfg.Width, cfg.Height),
		"-r", strconv.Itoa(cfg.FPS),
		"-i", "pipe:0",
	}
	if !noAudio && len(mixedPCMBytes) > 0 {
		tf, err := os.CreateTemp("", "mavier_mode_audio_*.f32")
		if err != nil {
			s.cleanupGL()
			return nil, err
		}
		s.tempAudioPath = tf.Name()
		_, _ = tf.Write(mixedPCMBytes)
		_ = tf.Close()
		ffArgs = append(ffArgs, "-f", "f32le", "-ar", "48000", "-ac", "2", "-i", s.tempAudioPath)
	}
	ffArgs = append(ffArgs, "-c:v", cfg.Codec, "-preset", "p4")
	if cfg.RC == "cqp" {
		ffArgs = append(ffArgs, "-rc", "constqp", "-qp", strconv.Itoa(cfg.CQ))
	} else {
		ffArgs = append(ffArgs, "-rc", "vbr", "-cq", strconv.Itoa(cfg.CQ), "-b:v", cfg.Bitrate, "-maxrate", cfg.Maxrate)
	}
	ffArgs = append(ffArgs, "-pix_fmt", "yuv420p", "-movflags", "+faststart")
	if s.tempAudioPath != "" {
		ffArgs = append(ffArgs, "-c:a", "aac", "-b:a", cfg.AudioBitrate, "-shortest")
	} else {
		ffArgs = append(ffArgs, "-an")
	}
	ffArgs = append(ffArgs, absOut)

	s.cmd = exec.Command("ffmpeg", ffArgs...)
	ffStdin, err := s.cmd.StdinPipe()
	if err != nil {
		s.cleanupGL()
		return nil, err
	}
	s.ffStdin = ffStdin
	s.cmd.Stderr = &s.ffStderr
	if err := s.cmd.Start(); err != nil {
		s.cleanupGL()
		return nil, fmt.Errorf("ffmpeg start: %w", err)
	}

	const pboCount = 6
	frameBytes := cfg.Width * cfg.Height * 4
	s.freePBOs = make(chan *pboBuffer, pboCount)
	for i := 0; i < pboCount; i++ {
		s.freePBOs <- createPBO(frameBytes)
	}
	s.writeChan = make(chan *pboBuffer, pboCount)
	s.wg.Add(1)
	go func() {
		defer s.wg.Done()
		for pbo := range s.writeChan {
			if s.writeErr == nil {
				if _, err := s.ffStdin.Write(pbo.data); err != nil {
					s.writeErr = err
				}
			}
			s.freePBOs <- pbo
		}
	}()

	gl.Viewport(0, 0, int32(cfg.Width), int32(cfg.Height))
	gl.Enable(gl.BLEND)
	gl.BlendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA)
	return s, nil
}

func (s *modeGLSession) push(x, y, w, h float32, uv UVRect, r, g, b, a float32) {
	if s.nInst >= modeMaxInstances || a <= 0.001 || w <= 0 || h <= 0 {
		return
	}
	off := s.nInst * modeFloatsPerInst
	s.instCPU[off+0] = x
	s.instCPU[off+1] = y
	s.instCPU[off+2] = w
	s.instCPU[off+3] = h
	s.instCPU[off+4] = uv.U0
	s.instCPU[off+5] = uv.V0
	s.instCPU[off+6] = uv.U1
	s.instCPU[off+7] = uv.V1
	s.instCPU[off+8] = r
	s.instCPU[off+9] = g
	s.instCPU[off+10] = b
	s.instCPU[off+11] = a
	s.nInst++
}

func (s *modeGLSession) pushFlipped(x, y, w, h float32, uv UVRect, flipX, flipY bool, r, g, b, a float32) {
	if flipX {
		uv.U0, uv.U1 = uv.U1, uv.U0
	}
	if flipY {
		uv.V0, uv.V1 = uv.V1, uv.V0
	}
	s.push(x, y, w, h, uv, r, g, b, a)
}

func (s *modeGLSession) pushRect(x, y, w, h float32, r, g, b, a float32) {
	s.push(x, y, w, h, s.whiteUV, r, g, b, a)
}

func (s *modeGLSession) measureText(txt string, scale float32) float32 {
	if s.glyphAtlas == nil {
		return 0
	}
	w := float32(0)
	for _, ch := range txt {
		if glp, ok := s.glyphAtlas.Glyphs[ch]; ok {
			w += float32(glp.Advance) * scale
		}
	}
	return w
}

func (s *modeGLSession) pushText(txt string, x, y, scale float32, alignRight bool, r, g, b, a float32) {
	if s.glyphAtlas == nil || txt == "" || a <= 0.001 {
		return
	}
	if alignRight {
		x -= s.measureText(txt, scale)
	}
	gh := float32(s.glyphAtlas.LineHeight) * scale
	aw := float32(s.glyphAtlas.Image.Bounds().Dx())
	cx := x
	for _, ch := range txt {
		glp, ok := s.glyphAtlas.Glyphs[ch]
		if !ok {
			continue
		}
		if glp.U1 > glp.U0 {
			gw := (glp.U1 - glp.U0) * aw * scale
			uv := UVRect{
				U0: s.glyphUV.U0 + glp.U0*(s.glyphUV.U1-s.glyphUV.U0),
				V0: s.glyphUV.V0 + glp.V0*(s.glyphUV.V1-s.glyphUV.V0),
				U1: s.glyphUV.U0 + glp.U1*(s.glyphUV.U1-s.glyphUV.U0),
				V1: s.glyphUV.V0 + glp.V1*(s.glyphUV.V1-s.glyphUV.V0),
			}
			s.push(cx, y, gw, gh, uv, r, g, b, a)
		}
		cx += float32(glp.Advance) * scale
	}
}

func (s *modeGLSession) flush(tex uint32) {
	if s.nInst == 0 {
		return
	}
	gl.BindTexture(gl.TEXTURE_2D, tex)
	gl.BindBuffer(gl.ARRAY_BUFFER, s.instVBO)
	gl.BufferSubData(gl.ARRAY_BUFFER, 0, s.nInst*modeFloatsPerInst*4, gl.Ptr(s.instCPU))
	gl.DrawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, int32(s.nInst))
	s.nInst = 0
}

func (s *modeGLSession) drawBackgroundFull() {
	if s.bgTex == 0 {
		return
	}
	s.nInst = 0
	s.push(0, 0, float32(s.width), float32(s.height), UVRect{0, 0, 1, 1, 1}, 1, 1, 1, 1)
	s.flush(s.bgTex)
	gl.BindTexture(gl.TEXTURE_2D, s.atlasTex)
}

func (s *modeGLSession) drainPBOs(waitFirst, waitAll bool) {
	for i := 0; len(s.pendingQueue) > 0; i++ {
		pbo := s.pendingQueue[0]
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
		s.pendingQueue = s.pendingQueue[1:]
		s.writeChan <- pbo
	}
}

func (s *modeGLSession) submitFrame() {
	s.drainPBOs(false, false)
	var pbo *pboBuffer
	select {
	case pbo = <-s.freePBOs:
	default:
		s.drainPBOs(true, false)
		pbo = <-s.freePBOs
	}
	gl.BindFramebuffer(gl.FRAMEBUFFER, s.fbo)
	gl.BindBuffer(gl.PIXEL_PACK_BUFFER, pbo.handle)
	gl.ReadPixels(0, 0, int32(s.width), int32(s.height), gl.RGBA, gl.UNSIGNED_BYTE, nil)
	pbo.sync = gl.FenceSync(gl.SYNC_GPU_COMMANDS_COMPLETE, 0)
	gl.Flush()
	gl.BindBuffer(gl.PIXEL_PACK_BUFFER, 0)
	s.pendingQueue = append(s.pendingQueue, pbo)
}

func (s *modeGLSession) renderFrameWithOptionalMB(
	frameIdx int,
	videoStartMapMs, rate float64,
	drawPlayfield func(mapTimeMs float64),
	drawHUD func(mapTimeMs float64, videoTimeSec float64),
) {
	videoTimeSec := float64(frameIdx) / float64(s.fps)
	mapTimeMs := videoStartMapMs + videoTimeSec*1000.0*rate

	if s.mbEnabled && s.mbSamples > 1 {
		gl.BindFramebuffer(gl.FRAMEBUFFER, s.accumFBO)
		gl.ClearColor(0, 0, 0, 0)
		gl.Clear(gl.COLOR_BUFFER_BIT)
		frameStepMs := (1000.0 / float64(s.fps)) * rate
		shutterMs := frameStepMs * s.mbIntensity
		weight := float32(1.0 / float64(s.mbSamples))

		for sub := 0; sub < s.mbSamples; sub++ {
			frac := (float64(sub) + 0.5) / float64(s.mbSamples)
			subMapT := mapTimeMs - shutterMs*0.5 + frac*shutterMs

			gl.BindFramebuffer(gl.FRAMEBUFFER, s.fbo)
			gl.BlendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA)
			gl.ClearColor(0.05, 0.06, 0.08, 1.0)
			gl.Clear(gl.COLOR_BUFFER_BIT)
			s.drawBackgroundFull()
			drawPlayfield(subMapT)
			s.flush(s.atlasTex)

			gl.BindFramebuffer(gl.FRAMEBUFFER, s.accumFBO)
			gl.BlendFunc(gl.ONE, gl.ONE)
			s.push(0, 0, float32(s.width), float32(s.height), UVRect{0, 0, 1, 1, 1}, weight, weight, weight, weight)
			s.flush(s.fboTex)
		}

		gl.BindFramebuffer(gl.FRAMEBUFFER, s.fbo)
		gl.BlendFunc(gl.ONE, gl.ZERO)
		s.push(0, 0, float32(s.width), float32(s.height), UVRect{0, 0, 1, 1, 1}, 1, 1, 1, 1)
		s.flush(s.accumTex)
		gl.BlendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA)
	} else {
		gl.BindFramebuffer(gl.FRAMEBUFFER, s.fbo)
		gl.BlendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA)
		gl.ClearColor(0.05, 0.06, 0.08, 1.0)
		gl.Clear(gl.COLOR_BUFFER_BIT)
		s.drawBackgroundFull()
		drawPlayfield(mapTimeMs)
		s.flush(s.atlasTex)
	}

	drawHUD(mapTimeMs, videoTimeSec)
	s.flush(s.atlasTex)
	s.submitFrame()
}

func (s *modeGLSession) finish(totalFrames int, tStart time.Time) (RenderStats, error) {
	s.drainPBOs(true, true)
	close(s.writeChan)
	s.wg.Wait()
	_ = s.ffStdin.Close()
	waitErr := s.cmd.Wait()
	s.cleanupGL()

	if s.writeErr != nil {
		return RenderStats{}, fmt.Errorf("ffmpeg pipe write error: %w (%s)", s.writeErr, s.ffStderr.String())
	}
	if waitErr != nil {
		return RenderStats{}, fmt.Errorf("ffmpeg failed: %w (%s)", waitErr, s.ffStderr.String())
	}
	dt := time.Since(tStart).Seconds()
	avgFPS := float64(totalFrames) / math.Max(1e-6, dt)
	return RenderStats{
		TotalFrames:   totalFrames,
		RenderTimeSec: dt,
		AvgFPS:        avgFPS,
	}, nil
}

func (s *modeGLSession) cleanupGL() {
	if s.tempAudioPath != "" {
		_ = os.Remove(s.tempAudioPath)
	}
	if s.window != nil {
		s.window.Destroy()
		s.window = nil
	}
	glfw.Terminate()
	runtime.UnlockOSThread()
}

// --- Procedural crisp anti-aliased sprite builders ---

func makeDiscRGBA(size int, fill, rim color.RGBA, rimFrac float64) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	cx := float64(size-1) * 0.5
	cy := float64(size-1) * 0.5
	rMax := float64(size)*0.5 - 1.5
	rInner := rMax * (1.0 - rimFrac)
	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			d := math.Hypot(float64(x)-cx, float64(y)-cy)
			if d > rMax+1.0 {
				continue
			}
			alpha := 1.0
			if d > rMax-1.0 {
				alpha = math.Max(0, math.Min(1, (rMax+1.0-d)*0.5))
			}
			c := fill
			if rimFrac > 0 && d >= rInner {
				t := math.Min(1, math.Max(0, (d-rInner)/1.5))
				c = color.RGBA{
					R: uint8(float64(fill.R)*(1-t) + float64(rim.R)*t),
					G: uint8(float64(fill.G)*(1-t) + float64(rim.G)*t),
					B: uint8(float64(fill.B)*(1-t) + float64(rim.B)*t),
					A: uint8(float64(fill.A)*(1-t) + float64(rim.A)*t),
				}
			}
			// Subtle top-left specular highlight
			nx := (float64(x) - cx) / math.Max(1, rMax)
			ny := (float64(y) - cy) / math.Max(1, rMax)
			spec := math.Max(0, 1.0-math.Hypot(nx+0.28, ny+0.28)*1.6)
			r := math.Min(255, float64(c.R)+spec*42)
			g := math.Min(255, float64(c.G)+spec*42)
			b := math.Min(255, float64(c.B)+spec*42)
			a := uint8(math.Round(float64(c.A) * alpha))
			img.SetRGBA(x, y, color.RGBA{uint8(r), uint8(g), uint8(b), a})
		}
	}
	return img
}

func makeRingRGBA(size int, stroke color.RGBA, thicknessFrac float64) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	cx := float64(size-1) * 0.5
	cy := float64(size-1) * 0.5
	rOuter := float64(size)*0.5 - 1.5
	rInner := rOuter * (1.0 - thicknessFrac)
	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			d := math.Hypot(float64(x)-cx, float64(y)-cy)
			if d > rOuter+1.0 || d < rInner-1.0 {
				continue
			}
			aOut := math.Max(0, math.Min(1, (rOuter+1.0-d)*0.5))
			aIn := math.Max(0, math.Min(1, (d-(rInner-1.0))*0.5))
			a := uint8(math.Round(float64(stroke.A) * aOut * aIn))
			img.SetRGBA(x, y, color.RGBA{stroke.R, stroke.G, stroke.B, a})
		}
	}
	return img
}

func makeSoftGlowRGBA(size int, col color.RGBA) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	cx := float64(size-1) * 0.5
	cy := float64(size-1) * 0.5
	rMax := float64(size) * 0.5
	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			d := math.Hypot(float64(x)-cx, float64(y)-cy) / rMax
			if d >= 1.0 {
				continue
			}
			a := math.Pow(1.0-d, 1.8)
			img.SetRGBA(x, y, color.RGBA{col.R, col.G, col.B, uint8(math.Round(float64(col.A) * a))})
		}
	}
	return img
}

func makeCatcherPlateRGBA(w, h int) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	// Clean modern catcher silhouette: top flat plate + tapered body
	for y := 0; y < h; y++ {
		fy := float64(y) / float64(h-1)
		for x := 0; x < w; x++ {
			fx := (float64(x) / float64(w-1))*2.0 - 1.0
			if fy < 0.24 {
				// Top rim plate (full width with rounded corners)
				edge := 1.0 - math.Abs(fx)
				if edge < 0 {
					continue
				}
				a := uint8(255)
				if edge < 0.04 {
					a = uint8(edge / 0.04 * 255)
				}
				// Metallic white/silver top plate
				shade := uint8(230 + 25*(1.0-fy/0.24))
				img.SetRGBA(x, y, color.RGBA{shade, shade, 255, a})
			} else if fy < 0.34 {
				// Accent neon bar under plate
				if math.Abs(fx) <= 0.92 {
					img.SetRGBA(x, y, color.RGBA{110, 231, 183, 240})
				}
			} else {
				// Tapered body silhouette
				halfBody := 0.36 * (1.0 - (fy-0.34)*0.45)
				if math.Abs(fx) <= halfBody {
					img.SetRGBA(x, y, color.RGBA{215, 224, 240, 210})
				}
			}
		}
	}
	return img
}

// --- SDF math & Lazer-style procedural Catch fruits + Taiko overlays ---

func clamp01(v float64) float64 {
	if v < 0 {
		return 0
	}
	if v > 1 {
		return 1
	}
	return v
}

func smoothMin(a, b, k float64) float64 {
	h := math.Max(k-math.Abs(a-b), 0.0) / k
	return math.Min(a, b) - h*h*k*0.25
}

func sdSegment(px, py, ax, ay, bx, by float64) float64 {
	pax, pay := px-ax, py-ay
	bax, bay := bx-ax, by-ay
	denom := bax*bax + bay*bay
	h := 0.0
	if denom > 1e-9 {
		h = clamp01((pax*bax + pay*bay) / denom)
	}
	return math.Hypot(pax-bax*h, pay-bay*h)
}

func sdTiltedEllipse(px, py, cx, cy, angle, rx, ry float64) float64 {
	dx, dy := px-cx, py-cy
	c, s := math.Cos(angle), math.Sin(angle)
	ex := dx*c - dy*s
	ey := dx*s + dy*c
	return (math.Hypot(ex/rx, ey/ry) - 1.0) * math.Min(rx, ry)
}

func blendRGBAOver(dst, src color.RGBA) color.RGBA {
	sa := float64(src.A) / 255.0
	if sa <= 0 {
		return dst
	}
	if sa >= 1 {
		return src
	}
	da := float64(dst.A) / 255.0
	outA := sa + da*(1.0-sa)
	if outA <= 1e-6 {
		return color.RGBA{}
	}
	r := (float64(src.R)*sa + float64(dst.R)*da*(1.0-sa)) / outA
	g := (float64(src.G)*sa + float64(dst.G)*da*(1.0-sa)) / outA
	b := (float64(src.B)*sa + float64(dst.B)*da*(1.0-sa)) / outA
	return color.RGBA{
		R: uint8(math.Round(math.Min(255, r))),
		G: uint8(math.Round(math.Min(255, g))),
		B: uint8(math.Round(math.Min(255, b))),
		A: uint8(math.Round(math.Min(255, outA*255.0))),
	}
}

func renderSDFFruit(
	size int,
	fill color.RGBA,
	rimWidth float64,
	sdf func(nx, ny float64) float64,
	extra func(nx, ny, pxScale float64, base color.RGBA) color.RGBA,
) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	pxScale := 2.0 / float64(size)
	aa := 1.4 * pxScale

	for y := 0; y < size; y++ {
		ny := (float64(y)+0.5)/float64(size)*2.0 - 1.0
		for x := 0; x < size; x++ {
			nx := (float64(x)+0.5)/float64(size)*2.0 - 1.0
			d := sdf(nx, ny)
			var out color.RGBA
			if d < aa {
				alpha := clamp01((0.5*aa - d) / aa)
				// Smooth top-left specular + subtle bottom-right shading
				spec := math.Max(0, 1.0-math.Hypot(nx+0.25, ny+0.24)*1.65)
				spec = spec * spec
				shade := clamp01((nx*0.35 + ny*0.45) * 0.24)
				fr := clamp01((float64(fill.R)*(1.0-shade) + spec*85.0) / 255.0)
				fg := clamp01((float64(fill.G)*(1.0-shade) + spec*85.0) / 255.0)
				fb := clamp01((float64(fill.B)*(1.0-shade) + spec*85.0) / 255.0)

				// Crisp white outer rim
				rimT := clamp01((d + rimWidth) / (1.8 * pxScale))
				r := fr*(1.0-rimT) + rimT
				g := fg*(1.0-rimT) + rimT
				b := fb*(1.0-rimT) + rimT

				out = color.RGBA{
					R: uint8(math.Round(r * 255.0)),
					G: uint8(math.Round(g * 255.0)),
					B: uint8(math.Round(b * 255.0)),
					A: uint8(math.Round(float64(fill.A) * alpha)),
				}
			}
			if extra != nil {
				out = extra(nx, ny, pxScale, out)
			}
			if out.A > 0 {
				img.SetRGBA(x, y, out)
			}
		}
	}
	return img
}

func makePearRGBA(size int, fill color.RGBA) *image.RGBA {
	return renderSDFFruit(size, fill, 0.085,
		func(nx, ny float64) float64 {
			dBottom := math.Hypot(nx, ny-0.24) - 0.50
			dTop := math.Hypot(nx, ny+0.22) - 0.28
			return smoothMin(dBottom, dTop, 0.28)
		},
		func(nx, ny, pxScale float64, base color.RGBA) color.RGBA {
			aa := 1.4 * pxScale
			// Curved stem at top
			dStem := sdSegment(nx, ny, 0.0, -0.48, 0.08, -0.82) - 0.042
			if dStem < aa {
				a := uint8(math.Round(clamp01((0.5*aa-dStem)/aa) * 255.0))
				base = blendRGBAOver(base, color.RGBA{118, 78, 44, a})
			}
			// Small leaf beside stem
			dLeaf := sdTiltedEllipse(nx, ny, 0.20, -0.66, -0.55, 0.16, 0.075)
			if dLeaf < aa {
				a := uint8(math.Round(clamp01((0.5*aa-dLeaf)/aa) * 255.0))
				base = blendRGBAOver(base, color.RGBA{92, 206, 78, a})
			}
			return base
		},
	)
}

func makeGrapesRGBA(size int, fill color.RGBA) *image.RGBA {
	berries := [][3]float64{
		{-0.30, -0.20, 0.25}, {0.0, -0.22, 0.26}, {0.30, -0.20, 0.25},
		{-0.18, 0.14, 0.25}, {0.18, 0.14, 0.25},
		{0.0, 0.46, 0.25},
	}
	return renderSDFFruit(size, fill, 0.075,
		func(nx, ny float64) float64 {
			d := 1e9
			for _, b := range berries {
				db := math.Hypot(nx-b[0], ny-b[1]) - b[2]
				if db < d {
					d = db
				}
			}
			return d
		},
		func(nx, ny, pxScale float64, base color.RGBA) color.RGBA {
			aa := 1.4 * pxScale
			// Subtle individual berry specular dots
			if base.A > 180 {
				for _, b := range berries {
					hd := math.Hypot(nx-(b[0]-0.06), ny-(b[1]-0.06))
					if hd < 0.095 {
						t := clamp01(1.0 - hd/0.095)
						base = blendRGBAOver(base, color.RGBA{255, 255, 255, uint8(math.Round(t * t * 90.0))})
					}
				}
			}
			// Stem + small leaf at top
			dStem := sdSegment(nx, ny, 0.0, -0.46, 0.04, -0.80) - 0.042
			if dStem < aa {
				a := uint8(math.Round(clamp01((0.5*aa-dStem)/aa) * 255.0))
				base = blendRGBAOver(base, color.RGBA{112, 74, 42, a})
			}
			dLeaf := sdTiltedEllipse(nx, ny, 0.18, -0.64, -0.45, 0.16, 0.075)
			if dLeaf < aa {
				a := uint8(math.Round(clamp01((0.5*aa-dLeaf)/aa) * 255.0))
				base = blendRGBAOver(base, color.RGBA{96, 210, 82, a})
			}
			return base
		},
	)
}

func makeAppleRGBA(size int, fill color.RGBA) *image.RGBA {
	return renderSDFFruit(size, fill, 0.085,
		func(nx, ny float64) float64 {
			// Taper slightly narrower toward bottom
			taper := 1.0 + 0.14*(ny-0.08)
			ax := nx * taper
			dL := math.Hypot(ax+0.19, (ny-0.08)*0.96) - 0.48
			dR := math.Hypot(ax-0.19, (ny-0.08)*0.96) - 0.48
			return smoothMin(dL, dR, 0.09)
		},
		func(nx, ny, pxScale float64, base color.RGBA) color.RGBA {
			aa := 1.4 * pxScale
			dStem := sdSegment(nx, ny, 0.0, -0.34, 0.07, -0.78) - 0.042
			if dStem < aa {
				a := uint8(math.Round(clamp01((0.5*aa-dStem)/aa) * 255.0))
				base = blendRGBAOver(base, color.RGBA{115, 74, 40, a})
			}
			dLeaf := sdTiltedEllipse(nx, ny, 0.22, -0.60, -0.50, 0.19, 0.085)
			if dLeaf < aa {
				a := uint8(math.Round(clamp01((0.5*aa-dLeaf)/aa) * 255.0))
				base = blendRGBAOver(base, color.RGBA{92, 212, 80, a})
			}
			return base
		},
	)
}

func makeOrangeRGBA(size int, fill color.RGBA) *image.RGBA {
	return renderSDFFruit(size, fill, 0.085,
		func(nx, ny float64) float64 {
			return math.Hypot(nx*0.97, (ny-0.06)*1.02) - 0.64
		},
		func(nx, ny, pxScale float64, base color.RGBA) color.RGBA {
			aa := 1.4 * pxScale
			// Small green calyx + twin leaves at top
			dLeaf1 := sdTiltedEllipse(nx, ny, 0.16, -0.64, -0.40, 0.18, 0.075)
			if dLeaf1 < aa {
				a := uint8(math.Round(clamp01((0.5*aa-dLeaf1)/aa) * 255.0))
				base = blendRGBAOver(base, color.RGBA{88, 206, 78, a})
			}
			dLeaf2 := sdTiltedEllipse(nx, ny, -0.12, -0.64, 0.45, 0.13, 0.06)
			if dLeaf2 < aa {
				a := uint8(math.Round(clamp01((0.5*aa-dLeaf2)/aa) * 255.0))
				base = blendRGBAOver(base, color.RGBA{72, 184, 68, a})
			}
			dCap := math.Hypot(nx, ny+0.58) - 0.065
			if dCap < aa {
				a := uint8(math.Round(clamp01((0.5*aa-dCap)/aa) * 255.0))
				base = blendRGBAOver(base, color.RGBA{64, 150, 56, a})
			}
			return base
		},
	)
}

func makeDropletRGBA(size int, fill color.RGBA) *image.RGBA {
	return renderSDFFruit(size, fill, 0.095,
		func(nx, ny float64) float64 {
			// Smooth teardrop along vertical axis from apex (0, -0.68) to bulb (0, 0.22)
			h := clamp01((ny + 0.68) / 0.90)
			cy := -0.68 + h*0.90
			r := 0.04 + 0.48*math.Pow(h, 0.85)
			return math.Hypot(nx, ny-cy) - r
		},
		nil,
	)
}

func makeBananaRGBA(size int, fill color.RGBA) *image.RGBA {
	const ang = -0.45
	cosA, sinA := math.Cos(ang), math.Sin(ang)
	return renderSDFFruit(size, fill, 0.08,
		func(nx, ny float64) float64 {
			rx := nx*cosA - ny*sinA
			ry := nx*sinA + ny*cosA
			dOuter := math.Hypot(rx+0.04, ry) - 0.72
			dInner := math.Hypot(rx-0.30, ry+0.08) - 0.60
			return math.Max(dOuter, -dInner)
		},
		func(nx, ny, pxScale float64, base color.RGBA) color.RGBA {
			aa := 1.4 * pxScale
			// Small brown stem tip at top of crescent
			rx := nx*cosA - ny*sinA
			ry := nx*sinA + ny*cosA
			dTip := sdSegment(rx, ry, -0.10, -0.68, -0.02, -0.82) - 0.045
			if dTip < aa {
				a := uint8(math.Round(clamp01((0.5*aa-dTip)/aa) * 255.0))
				base = blendRGBAOver(base, color.RGBA{118, 82, 42, a})
			}
			return base
		},
	)
}

// makeTaikoOverlayRGBA builds a crisp osu!lazer-style Taiko hit-circle overlay
// with a bright white outer rim, subtle inner bevel, crisp inner white ring, and top specular sheen.
func makeTaikoOverlayRGBA(size int) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	cx := float64(size-1) * 0.5
	cy := float64(size-1) * 0.5
	rOuter := float64(size)*0.5 - 1.5
	rOuterIn := rOuter * 0.89
	rInnerOut := rOuter * 0.82
	rInnerIn := rOuter * 0.76

	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			dx := float64(x) - cx
			dy := float64(y) - cy
			d := math.Hypot(dx, dy)
			if d > rOuter+1.2 {
				continue
			}

			var out color.RGBA
			// Outer crisp white rim
			if d >= rOuterIn-1.2 {
				aOut := clamp01((rOuter + 1.0 - d) * 0.5)
				aIn := clamp01((d - (rOuterIn - 1.0)) * 0.5)
				a := uint8(math.Round(250.0 * aOut * aIn))
				out = blendRGBAOver(out, color.RGBA{252, 252, 255, a})
			}
			// Subtle dark separator groove between outer rim and inner ring
			if d < rOuterIn+0.8 && d > rInnerOut-0.8 {
				aOut := clamp01((rOuterIn + 0.8 - d) * 0.6)
				aIn := clamp01((d - (rInnerOut - 0.8)) * 0.6)
				a := uint8(math.Round(70.0 * aOut * aIn))
				out = blendRGBAOver(out, color.RGBA{12, 14, 18, a})
			}
			// Crisp white inner ring
			if d <= rInnerOut+1.0 && d >= rInnerIn-1.0 {
				aOut := clamp01((rInnerOut + 1.0 - d) * 0.5)
				aIn := clamp01((d - (rInnerIn - 1.0)) * 0.5)
				a := uint8(math.Round(220.0 * aOut * aIn))
				out = blendRGBAOver(out, color.RGBA{255, 255, 255, a})
			}
			// Subtle top glossy highlight inside inner ring
			if d < rInnerIn && dy < 0 {
				ny := -dy / rInnerIn
				radial := clamp01(1.0 - d/rInnerIn)
				gloss := clamp01(ny*1.2) * (0.35 + 0.65*radial)
				a := uint8(math.Round(gloss * 52.0))
				out = blendRGBAOver(out, color.RGBA{255, 255, 255, a})
			}
			if out.A > 0 {
				img.SetRGBA(x, y, out)
			}
		}
	}
	return img
}

// makeSemiCircleRGBA builds a left or right inner semi-circle for the Taiko Input Drum Don indicator.
func makeSemiCircleRGBA(size int, left bool, fill color.RGBA) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	cx := float64(size-1) * 0.5
	cy := float64(size-1) * 0.5
	rMax := float64(size)*0.5 - 1.5
	gap := math.Max(1.5, float64(size)*0.025)
	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			dx := float64(x) - cx
			dy := float64(y) - cy
			d := math.Hypot(dx, dy)
			if d > rMax+1.0 {
				continue
			}
			var sideDist float64
			if left {
				sideDist = -(dx + gap)
			} else {
				sideDist = dx - gap
			}
			if sideDist < -1.0 {
				continue
			}
			aRad := clamp01((rMax + 1.0 - d) * 0.5)
			aSide := clamp01((sideDist + 1.0) * 0.5)
			a := uint8(math.Round(float64(fill.A) * aRad * aSide))
			if a > 0 {
				img.SetRGBA(x, y, color.RGBA{fill.R, fill.G, fill.B, a})
			}
		}
	}
	return img
}

// makeHalfRingRGBA builds a left or right outer ring half for the Taiko Input Drum Kat indicator.
func makeHalfRingRGBA(size int, left bool, stroke color.RGBA, thicknessFrac float64) *image.RGBA {
	img := image.NewRGBA(image.Rect(0, 0, size, size))
	cx := float64(size-1) * 0.5
	cy := float64(size-1) * 0.5
	rOuter := float64(size)*0.5 - 1.5
	rInner := rOuter * (1.0 - thicknessFrac)
	gap := math.Max(1.5, float64(size)*0.025)
	for y := 0; y < size; y++ {
		for x := 0; x < size; x++ {
			dx := float64(x) - cx
			dy := float64(y) - cy
			d := math.Hypot(dx, dy)
			if d > rOuter+1.0 || d < rInner-1.0 {
				continue
			}
			var sideDist float64
			if left {
				sideDist = -(dx + gap)
			} else {
				sideDist = dx - gap
			}
			if sideDist < -1.0 {
				continue
			}
			aOut := clamp01((rOuter + 1.0 - d) * 0.5)
			aIn := clamp01((d - (rInner - 1.0)) * 0.5)
			aSide := clamp01((sideDist + 1.0) * 0.5)
			a := uint8(math.Round(float64(stroke.A) * aOut * aIn * aSide))
			if a > 0 {
				img.SetRGBA(x, y, color.RGBA{stroke.R, stroke.G, stroke.B, a})
			}
		}
	}
	return img
}

func loadOptionalSkinSprite(skinPath string, names []string, maxDim int) *image.RGBA {
	if skinPath == "" {
		return nil
	}
	info, err := os.Stat(skinPath)
	if err != nil || !info.IsDir() {
		return nil
	}
	for _, n := range names {
		for _, suffix := range []string{"@2x.png", ".png"} {
			p := filepath.Join(skinPath, n+suffix)
			f, err := os.Open(p)
			if err != nil {
				continue
			}
			src, _, err := image.Decode(f)
			_ = f.Close()
			if err != nil {
				continue
			}
			b := src.Bounds()
			iw, ih := b.Dx(), b.Dy()
			if iw <= 0 || ih <= 0 {
				continue
			}
			scale := 1.0
			if iw > maxDim || ih > maxDim {
				scale = float64(maxDim) / float64(max(iw, ih))
			}
			nw := max(1, int(math.Round(float64(iw)*scale)))
			nh := max(1, int(math.Round(float64(ih)*scale)))
			out := image.NewRGBA(image.Rect(0, 0, nw, nh))
			xdraw.BiLinear.Scale(out, out.Bounds(), src, b, xdraw.Src, nil)
			return out
		}
	}
	return nil
}
