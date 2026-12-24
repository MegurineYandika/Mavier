package audio

import (
	"encoding/binary"
	"fmt"
	"math"
	"os"
	"os/exec"
	"path/filepath"

	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/simulation"
)

const (
	SampleRate = 48000
	Channels   = 2
)

func DecodeAudioToF32(path string, rate float64, preservePitch bool) []float32 {
	if _, err := os.Stat(path); err != nil {
		return nil
	}
	args := []string{"-v", "error", "-i", path}
	if math.Abs(rate-1.0) > 1e-4 {
		if preservePitch {
			args = append(args, "-af", fmt.Sprintf("atempo=%.6f", rate))
		} else {
			args = append(args, "-af", fmt.Sprintf("asetrate=%d,aresample=48000", int(48000.0*rate)))
		}
	}
	args = append(args,
		"-f", "f32le",
		"-acodec", "pcm_f32le",
		"-ar", "48000",
		"-ac", "2",
		"pipe:1",
	)
	cmd := exec.Command("ffmpeg", args...)
	out, err := cmd.Output()
	if err != nil || len(out) < 8 {
		return nil
	}
	nFloats := (len(out) / 8) * 2
	pcm := make([]float32, nFloats)
	for i := 0; i < nFloats; i++ {
		bits := binary.LittleEndian.Uint32(out[i*4 : i*4+4])
		pcm[i] = math.Float32frombits(bits)
	}
	return pcm
}

func synthesizeDefaultHitsound() []float32 {
	durSamples := int(SampleRate * 0.045)
	out := make([]float32, durSamples*Channels)
	for i := 0; i < durSamples; i++ {
		t := float64(i) / float64(SampleRate)
		env := math.Exp(-t * 110.0)
		s := float32((math.Sin(2.0*math.Pi*1200.0*t)*0.55 + math.Sin(2.0*math.Pi*2400.0*t)*0.25) * env * 0.35)
		out[i*2] = s
		out[i*2+1] = s
	}
	return out
}

func loadHitsoundBank(bm *beatmap.Beatmap, skinDir string) map[string][]float32 {
	bank := make(map[string][]float32)
	dirs := []string{bm.Directory}
	if skinDir != "" {
		if info, err := os.Stat(skinDir); err == nil && info.IsDir() {
			dirs = append(dirs, skinDir)
		}
	}
	names := []string{
		"normal-hitnormal", "normal-hitwhistle", "normal-hitfinish", "normal-hitclap",
		"soft-hitnormal", "soft-hitwhistle", "soft-hitfinish", "soft-hitclap",
		"drum-hitnormal", "drum-hitwhistle", "drum-hitfinish", "drum-hitclap",
		"taiko-normal-hitnormal", "taiko-normal-hitwhistle", "taiko-normal-hitfinish", "taiko-normal-hitclap",
		"taiko-soft-hitnormal", "taiko-soft-hitwhistle", "taiko-soft-hitfinish", "taiko-soft-hitclap",
		"taiko-drum-hitnormal", "taiko-drum-hitwhistle", "taiko-drum-hitfinish", "taiko-drum-hitclap",
	}
	exts := []string{".wav", ".ogg", ".mp3"}
	for _, d := range dirs {
		for _, base := range names {
			if _, ok := bank[base]; ok {
				continue
			}
			for _, ext := range exts {
				cand := filepath.Join(d, base+ext)
				if _, err := os.Stat(cand); err == nil {
					if pcm := DecodeAudioToF32(cand, 1.0, true); len(pcm) > 0 {
						bank[base] = pcm
					}
					break
				}
			}
		}
	}
	if _, ok := bank["normal-hitnormal"]; !ok {
		bank["normal-hitnormal"] = synthesizeDefaultHitsound()
	}
	return bank
}

func BuildMixedPCM(
	bm *beatmap.Beatmap,
	audioEvents []simulation.KeyPressAudioEvent,
	videoStartMapMs float64,
	totalVideoSec float64,
	rate float64,
	preservePitch bool,
	skinPath string,
) []float32 {
	totalFrames := int(math.Round(totalVideoSec * float64(SampleRate)))
	if totalFrames < SampleRate {
		totalFrames = SampleRate
	}
	mix := make([]float32, totalFrames*Channels)

	if bm.AudioFile != "" {
		songPath := filepath.Join(bm.Directory, bm.AudioFile)
		if songPCM := DecodeAudioToF32(songPath, rate, preservePitch); len(songPCM) > 0 {
			songFrames := len(songPCM) / Channels
			offsetSec := (-videoStartMapMs / rate) / 1000.0
			startFrame := int(math.Round(offsetSec * float64(SampleRate)))
			srcStart := 0
			dstStart := startFrame
			if startFrame < 0 {
				srcStart = -startFrame
				dstStart = 0
			}
			copyFrames := songFrames - srcStart
			if rem := totalFrames - dstStart; rem < copyFrames {
				copyFrames = rem
			}
			for i := 0; i < copyFrames; i++ {
				sIdx := (srcStart + i) * 2
				dIdx := (dstStart + i) * 2
				mix[dIdx] += songPCM[sIdx] * 0.82
				mix[dIdx+1] += songPCM[sIdx+1] * 0.82
			}
		}
	}

	bank := loadHitsoundBank(bm, skinPath)
	customCache := make(map[string][]float32)
	setNames := map[int]string{1: "normal", 2: "soft", 3: "drum"}

	addSample := func(sample []float32, dstFrame int, gain float32) {
		sFrames := len(sample) / Channels
		copyFrames := sFrames
		if rem := totalFrames - dstFrame; rem < copyFrames {
			copyFrames = rem
		}
		for i := 0; i < copyFrames; i++ {
			dIdx := (dstFrame + i) * 2
			sIdx := i * 2
			mix[dIdx] += sample[sIdx] * gain
			mix[dIdx+1] += sample[sIdx+1] * gain
		}
	}

	isTaiko := bm.Mode == 1
	resolveSample := func(setName, suffix string) []float32 {
		if isTaiko {
			for _, key := range []string{
				"taiko-" + setName + "-" + suffix,
				"taiko-drum-" + suffix,
				"taiko-normal-" + suffix,
				setName + "-" + suffix,
				"drum-" + suffix,
				"normal-" + suffix,
			} {
				if s := bank[key]; len(s) > 0 {
					return s
				}
			}
			return nil
		}
		if s := bank[setName+"-"+suffix]; len(s) > 0 {
			return s
		}
		return bank["normal-"+suffix]
	}

	for _, ev := range audioEvents {
		vSec := ((ev.TimeMs - videoStartMapMs) / rate) / 1000.0
		frameIdx := int(math.Round(vSec * float64(SampleRate)))
		if frameIdx < 0 || frameIdx >= totalFrames {
			continue
		}

		sname := setNames[ev.SampleSet]
		if sname == "" {
			sname = "normal"
		}

		var sample []float32
		if ev.SampleFile != "" {
			if cached, ok := customCache[ev.SampleFile]; ok {
				sample = cached
			} else {
				sample = DecodeAudioToF32(filepath.Join(bm.Directory, ev.SampleFile), 1.0, true)
				customCache[ev.SampleFile] = sample
			}
		}
		if len(sample) == 0 {
			sample = resolveSample(sname, "hitnormal")
			if len(sample) == 0 {
				sample = bank["drum-hitnormal"]
			}
			if len(sample) == 0 {
				sample = bank["normal-hitnormal"]
			}
		}

		vol := ev.Volume
		if vol < 0.08 {
			vol = 0.08
		} else if vol > 1.0 {
			vol = 1.0
		}
		gain := float32(vol * 0.45)

		aname := setNames[ev.AdditionSet]
		if aname == "" {
			if isTaiko {
				aname = sname
			} else {
				aname = "normal"
			}
		}
		additions := []struct {
			bit    int
			suffix string
			weight float32
		}{
			{2, "hitwhistle", 0.85},
			{4, "hitfinish", 1.0},
			{8, "hitclap", 0.85},
		}
		playedKat := false
		for _, ad := range additions {
			if (ev.Hitsound & ad.bit) != 0 {
				ap := resolveSample(aname, ad.suffix)
				if len(ap) > 0 {
					addSample(ap, frameIdx, gain*ad.weight)
					if ad.bit == 2 || ad.bit == 8 {
						playedKat = true
					}
				}
			}
		}
		if !isTaiko || !playedKat {
			addSample(sample, frameIdx, gain*0.8)
		}
	}

	for i, v := range mix {
		if v > 0.99 {
			mix[i] = 0.99
		} else if v < -0.99 {
			mix[i] = -0.99
		}
	}
	return mix
}

func PCMToBytes(pcm []float32) []byte {
	out := make([]byte, len(pcm)*4)
	for i, v := range pcm {
		binary.LittleEndian.PutUint32(out[i*4:i*4+4], math.Float32bits(v))
	}
	return out
}
