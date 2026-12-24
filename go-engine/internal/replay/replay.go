package replay

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"io"
	"math"
	"os"
	"strconv"
	"strings"
	"time"

	"github.com/itchio/lzma"
)

type Mods uint32

const (
	ModNone        Mods = 0
	ModNoFail      Mods = 1 << 0
	ModEasy        Mods = 1 << 1
	ModTouchDevice Mods = 1 << 2
	ModHidden      Mods = 1 << 3
	ModHardRock    Mods = 1 << 4
	ModSuddenDeath Mods = 1 << 5
	ModDoubleTime  Mods = 1 << 6
	ModRelax       Mods = 1 << 7
	ModHalfTime    Mods = 1 << 8
	ModNightcore   Mods = 1 << 9
	ModFlashlight  Mods = 1 << 10
	ModAutoplay    Mods = 1 << 11
	ModSpunOut     Mods = 1 << 12
	ModAutopilot   Mods = 1 << 13
	ModPerfect     Mods = 1 << 14
	ModFadeIn      Mods = 1 << 20
	ModRandom      Mods = 1 << 21
	ModScoreV2     Mods = 1 << 29
	ModMirror      Mods = 1 << 30
	ModDaycore     Mods = 1 << 31
)

func (m Mods) RateMultiplier() float64 {
	if (m&ModDoubleTime) != 0 || (m&ModNightcore) != 0 {
		return 1.5
	}
	if (m&ModHalfTime) != 0 || (m&ModDaycore) != 0 {
		return 0.75
	}
	return 1.0
}

func (m Mods) Badges() []string {
	ordered := []struct {
		flag  Mods
		label string
	}{
		{ModEasy, "EZ"},
		{ModNoFail, "NF"},
		{ModDaycore, "DC"},
		{ModHalfTime, "HT"},
		{ModHardRock, "HR"},
		{ModSuddenDeath, "SD"},
		{ModPerfect, "PF"},
		{ModNightcore, "NC"},
		{ModDoubleTime, "DT"},
		{ModHidden, "HD"},
		{ModFadeIn, "FI"},
		{ModFlashlight, "FL"},
		{ModRandom, "RD"},
		{ModMirror, "MR"},
		{ModAutoplay, "AT"},
		{ModScoreV2, "V2"},
	}
	hasNC := (m & ModNightcore) != 0
	hasDC := (m & ModDaycore) != 0
	hasPF := (m & ModPerfect) != 0
	var out []string
	for _, it := range ordered {
		if it.flag == ModDoubleTime && hasNC {
			continue
		}
		if it.flag == ModHalfTime && hasDC {
			continue
		}
		if it.flag == ModSuddenDeath && hasPF {
			continue
		}
		if (m & it.flag) != 0 {
			out = append(out, it.label)
		}
	}
	return out
}

type ReplayFrame struct {
	TimeMs  float64
	X       float64
	Y       float64
	Buttons int
	KeyMask int
}

// ModeName returns the human-readable osu! ruleset name for a mode byte.
func ModeName(mode int) string {
	switch mode {
	case 0:
		return "osu!standard"
	case 1:
		return "osu!taiko"
	case 2:
		return "osu!catch"
	case 3:
		return "osu!mania"
	default:
		return fmt.Sprintf("mode-%d", mode)
	}
}

// RulesetSlug returns the osu!api v2 ruleset identifier.
func RulesetSlug(mode int) string {
	switch mode {
	case 1:
		return "taiko"
	case 2:
		return "fruits"
	case 3:
		return "mania"
	default:
		return "osu"
	}
}

type Replay struct {
	Path           string
	Mode           uint8
	Version        uint32
	BeatmapMD5     string
	PlayerName     string
	ReplayMD5      string
	Count300       uint16
	Count100       uint16
	Count50        uint16
	CountGeki      uint16 // 300g / MAX
	CountKatu      uint16 // 200
	CountMiss      uint16
	TotalScore     uint32
	MaxCombo       uint16
	Perfect        bool
	ModsRaw        uint32
	Mods           Mods
	LifeBar        string
	TimestampTicks uint64
	Frames         []ReplayFrame
	RNGSeed        int
}

// DateString converts .NET UTC ticks (since 0001-01-01) to "30 Oct 2026".
func (r *Replay) DateString() string {
	const dotnetUnixDiffTicks = int64(621355968000000000)
	if r.TimestampTicks == 0 {
		return ""
	}
	unixSec := (int64(r.TimestampTicks) - dotnetUnixDiffTicks) / 10000000
	if unixSec < 0 {
		return ""
	}
	return time.Unix(unixSec, 0).UTC().Format("2 Jan 2006")
}

type binReader struct {
	data []byte
	pos  int
}

func (r *binReader) readByte() (byte, error) {
	if r.pos >= len(r.data) {
		return 0, io.ErrUnexpectedEOF
	}
	b := r.data[r.pos]
	r.pos++
	return b, nil
}

func (r *binReader) readU16() (uint16, error) {
	if r.pos+2 > len(r.data) {
		return 0, io.ErrUnexpectedEOF
	}
	v := binary.LittleEndian.Uint16(r.data[r.pos : r.pos+2])
	r.pos += 2
	return v, nil
}

func (r *binReader) readU32() (uint32, error) {
	if r.pos+4 > len(r.data) {
		return 0, io.ErrUnexpectedEOF
	}
	v := binary.LittleEndian.Uint32(r.data[r.pos : r.pos+4])
	r.pos += 4
	return v, nil
}

func (r *binReader) readU64() (uint64, error) {
	if r.pos+8 > len(r.data) {
		return 0, io.ErrUnexpectedEOF
	}
	v := binary.LittleEndian.Uint64(r.data[r.pos : r.pos+8])
	r.pos += 8
	return v, nil
}

func (r *binReader) readULEB128() (int, error) {
	res := 0
	shift := 0
	for {
		b, err := r.readByte()
		if err != nil {
			return 0, err
		}
		res |= int(b&0x7f) << shift
		if (b & 0x80) == 0 {
			break
		}
		shift += 7
	}
	return res, nil
}

func (r *binReader) readOsuString() (string, error) {
	marker, err := r.readByte()
	if err != nil {
		return "", err
	}
	if marker == 0x00 {
		return "", nil
	}
	if marker != 0x0b {
		return "", fmt.Errorf("invalid osu string marker 0x%02x", marker)
	}
	length, err := r.readULEB128()
	if err != nil {
		return "", err
	}
	if r.pos+length > len(r.data) {
		return "", io.ErrUnexpectedEOF
	}
	s := string(r.data[r.pos : r.pos+length])
	r.pos += length
	return s, nil
}

func ParseOsr(osrPath string, keyCount int) (*Replay, error) {
	data, err := os.ReadFile(osrPath)
	if err != nil {
		return nil, err
	}
	r := &binReader{data: data}
	rep := &Replay{Path: osrPath}

	if rep.Mode, err = r.readByte(); err != nil {
		return nil, err
	}
	if rep.Version, err = r.readU32(); err != nil {
		return nil, err
	}
	if rep.BeatmapMD5, err = r.readOsuString(); err != nil {
		return nil, err
	}
	if rep.PlayerName, err = r.readOsuString(); err != nil {
		return nil, err
	}
	if rep.ReplayMD5, err = r.readOsuString(); err != nil {
		return nil, err
	}
	if rep.Count300, err = r.readU16(); err != nil {
		return nil, err
	}
	if rep.Count100, err = r.readU16(); err != nil {
		return nil, err
	}
	if rep.Count50, err = r.readU16(); err != nil {
		return nil, err
	}
	if rep.CountGeki, err = r.readU16(); err != nil {
		return nil, err
	}
	if rep.CountKatu, err = r.readU16(); err != nil {
		return nil, err
	}
	if rep.CountMiss, err = r.readU16(); err != nil {
		return nil, err
	}
	if rep.TotalScore, err = r.readU32(); err != nil {
		return nil, err
	}
	if rep.MaxCombo, err = r.readU16(); err != nil {
		return nil, err
	}
	perf, err := r.readByte()
	if err != nil {
		return nil, err
	}
	rep.Perfect = perf != 0
	if rep.ModsRaw, err = r.readU32(); err != nil {
		return nil, err
	}
	rep.Mods = Mods(rep.ModsRaw)
	if rep.LifeBar, err = r.readOsuString(); err != nil {
		return nil, err
	}
	if rep.TimestampTicks, err = r.readU64(); err != nil {
		return nil, err
	}
	compLen, err := r.readU32()
	if err != nil {
		return nil, err
	}
	if r.pos+int(compLen) > len(r.data) {
		return nil, io.ErrUnexpectedEOF
	}
	compData := r.data[r.pos : r.pos+int(compLen)]

	if keyCount < 1 {
		keyCount = 1
	} else if keyCount > 10 {
		keyCount = 10
	}
	colMask := (1 << keyCount) - 1

	if len(compData) > 0 {
		lr := lzma.NewReader(bytes.NewReader(compData))
		decBytes, err := io.ReadAll(lr)
		_ = lr.Close()
		if err != nil {
			return nil, fmt.Errorf("lzma decompress failed: %w", err)
		}
		curTime := 0.0
		for _, tok := range strings.Split(string(decBytes), ",") {
			tok = strings.TrimSpace(tok)
			if tok == "" {
				continue
			}
			parts := strings.Split(tok, "|")
			if len(parts) < 4 {
				continue
			}
			w, _ := strconv.ParseFloat(parts[0], 64)
			x, _ := strconv.ParseFloat(parts[1], 64)
			y, _ := strconv.ParseFloat(parts[2], 64)
			zf, _ := strconv.ParseFloat(parts[3], 64)

			if int(math.Round(w)) == -12345 {
				rep.RNGSeed = int(math.Round(zf))
				continue
			}
			curTime += w
			if math.Abs(y+500.0) < 1e-3 {
				continue
			}
			keyMask := int(math.Round(x)) & colMask
			rep.Frames = append(rep.Frames, ReplayFrame{
				TimeMs:  curTime,
				X:       x,
				Y:       y,
				Buttons: int(math.Round(zf)),
				KeyMask: keyMask,
			})
		}
	}
	return rep, nil
}
