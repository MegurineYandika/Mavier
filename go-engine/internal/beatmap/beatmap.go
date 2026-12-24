package beatmap

import (
	"crypto/md5"
	"encoding/hex"
	"math"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
)

type TimingPoint struct {
	Time              float64
	BeatLength        float64
	Uninherited       bool
	Meter             int
	SampleSet         int
	SampleIndex       int
	Volume            float64
	Kiai              bool
	OmitFirstBarLine  bool
	BaseBeatLength    float64
	SVMultiplier      float64
	BPM               float64
	Velocity          float64
	CumScroll         float64
}

type HitObject struct {
	Index       int
	Column      int
	RawX        float64
	RawY        float64
	Type        int
	NewCombo    bool
	StartTime   float64
	EndTime     float64
	IsHold      bool
	Hitsound    int
	SampleSet   int
	AdditionSet int
	CustomIndex int
	Volume      float64
	SampleFile  string
	// Slider / Catch / Taiko raw fields
	CurveType   byte
	CurvePoints [][2]float64
	Slides      int
	PixelLength float64
	EdgeSounds  []int
	// Mania precomputed scroll
	StartScroll float64
	EndScroll   float64
}

type Beatmap struct {
	Path          string
	Directory     string
	MD5Hash       string
	FormatVersion int
	Mode          int
	AudioFile string
	Preview   int
	SampleSet int

	Title         string
	TitleUnicode  string
	Artist        string
	ArtistUnicode string
	Creator       string
	Version       string
	Source        string
	Tags          string
	BeatmapID     int64
	BeatmapSetID  int64

	HPDrain           float64
	CircleSize        float64
	OverallDifficulty float64
	ApproachRate      float64
	ApproachRateSet   bool
	SliderMultiplier  float64
	SliderTickRate    float64

	KeyCount       int
	BackgroundFile string
	TimingPoints   []TimingPoint
	HitObjects     []HitObject

	StartTimes          []float64
	PrefixMaxEnd        []float64
	StartScrolls        []float64
	PrefixMaxEndScroll  []float64
	TimingTimes         []float64
	BarlineTimes        []float64
	BarlineScrolls      []float64

	ReferenceBPM      float64
	MinBPM            float64
	MaxBPM            float64
	FirstObjectTime   float64
	LastObjectTime    float64
	ScrollPxPerMsBase float64
}

func (b *Beatmap) DisplayTitle() string {
	if b.TitleUnicode != "" {
		return b.TitleUnicode
	}
	if b.Title != "" {
		return b.Title
	}
	return strings.TrimSuffix(filepath.Base(b.Path), filepath.Ext(b.Path))
}

func (b *Beatmap) DisplayArtist() string {
	if b.ArtistUnicode != "" {
		return b.ArtistUnicode
	}
	if b.Artist != "" {
		return b.Artist
	}
	return "Unknown Artist"
}

func (b *Beatmap) ScrollAt(timeMs float64) float64 {
	if len(b.TimingPoints) == 0 {
		return timeMs * b.ScrollPxPerMsBase
	}
	idx := sort.SearchFloat64s(b.TimingTimes, timeMs)
	// Upper bound: find first element > timeMs, then step back 1
	for idx < len(b.TimingTimes) && b.TimingTimes[idx] <= timeMs {
		idx++
	}
	idx--
	if idx < 0 {
		tp := b.TimingPoints[0]
		return tp.CumScroll + (timeMs-tp.Time)*tp.Velocity
	}
	tp := b.TimingPoints[idx]
	return tp.CumScroll + (timeMs-tp.Time)*tp.Velocity
}

func (b *Beatmap) VisibleScrollRange(minScroll, maxScroll float64) (int, int) {
	n := len(b.HitObjects)
	if n == 0 {
		return 0, 0
	}
	lo := sort.Search(n, func(i int) bool {
		return b.PrefixMaxEndScroll[i] >= minScroll
	})
	hi := sort.Search(n, func(i int) bool {
		return b.StartScrolls[i] > maxScroll
	})
	if lo > hi {
		return 0, 0
	}
	return lo, hi
}

func clamp(v, lo, hi float64) float64 {
	if v < lo {
		return lo
	}
	if v > hi {
		return hi
	}
	return v
}

func sampleSetFromStr(s string) int {
	switch strings.ToLower(strings.TrimSpace(s)) {
	case "soft", "none":
		return 2
	case "drum":
		return 3
	default:
		return 1
	}
}

func ParseOsu(osuPath string, scrollSpeed float64) (*Beatmap, error) {
	scrollSpeed = clamp(scrollSpeed, 1.0, 40.0)
	absPath, err := filepath.Abs(osuPath)
	if err != nil {
		return nil, err
	}
	rawBytes, err := os.ReadFile(absPath)
	if err != nil {
		return nil, err
	}

	sum := md5.Sum(rawBytes)
	bm := &Beatmap{
		Path:              absPath,
		Directory:         filepath.Dir(absPath),
		MD5Hash:           hex.EncodeToString(sum[:]),
		FormatVersion:     14,
		Mode:              3,
		SampleSet:         1,
		HPDrain:           5,
		CircleSize:        4,
		OverallDifficulty: 8,
		ApproachRate:      5,
		SliderMultiplier:  1.4,
		SliderTickRate:    1,
		KeyCount:          4,
		ReferenceBPM:      120,
		MinBPM:            120,
		MaxBPM:            120,
	}

	text := strings.TrimPrefix(string(rawBytes), "\xef\xbb\xbf")
	lines := strings.Split(text, "\n")

	var rawPoints []TimingPoint
	var rawObjects []HitObject
	section := ""

	for _, rawLine := range lines {
		line := strings.TrimSpace(rawLine)
		if line == "" || strings.HasPrefix(line, "//") {
			continue
		}
		if strings.HasPrefix(line, "osu file format v") {
			if v, err := strconv.Atoi(strings.TrimSpace(strings.TrimPrefix(line, "osu file format v"))); err == nil {
				bm.FormatVersion = v
			}
			continue
		}
		if strings.HasPrefix(line, "[") && strings.HasSuffix(line, "]") {
			section = strings.TrimSpace(line[1 : len(line)-1])
			continue
		}

		switch section {
		case "General", "Metadata", "Difficulty":
			idx := strings.IndexByte(line, ':')
			if idx < 0 {
				continue
			}
			key := strings.TrimSpace(line[:idx])
			val := strings.TrimSpace(line[idx+1:])
			switch section {
			case "General":
				switch key {
				case "AudioFilename":
					bm.AudioFile = val
				case "PreviewTime":
					f, _ := strconv.ParseFloat(val, 64)
					bm.Preview = int(f)
				case "Mode":
					f, _ := strconv.ParseFloat(val, 64)
					bm.Mode = int(f)
				case "SampleSet":
					bm.SampleSet = sampleSetFromStr(val)
				}
			case "Metadata":
				switch key {
				case "Title":
					bm.Title = val
				case "TitleUnicode":
					bm.TitleUnicode = val
				case "Artist":
					bm.Artist = val
				case "ArtistUnicode":
					bm.ArtistUnicode = val
				case "Creator":
					bm.Creator = val
				case "Version":
					bm.Version = val
				case "Source":
					bm.Source = val
				case "Tags":
					bm.Tags = val
				case "BeatmapID":
					bm.BeatmapID, _ = strconv.ParseInt(val, 10, 64)
				case "BeatmapSetID":
					bm.BeatmapSetID, _ = strconv.ParseInt(val, 10, 64)
				}
			case "Difficulty":
				fv, _ := strconv.ParseFloat(val, 64)
				switch key {
				case "HPDrainRate":
					bm.HPDrain = clamp(fv, 0, 10)
				case "CircleSize":
					bm.CircleSize = clamp(fv, 0, 18)
				case "OverallDifficulty":
					bm.OverallDifficulty = clamp(fv, 0, 10)
				case "ApproachRate":
					bm.ApproachRate = clamp(fv, 0, 10)
					bm.ApproachRateSet = true
				case "SliderMultiplier":
					bm.SliderMultiplier = fv
				case "SliderTickRate":
					bm.SliderTickRate = fv
				}
			}

		case "Events":
			parts := strings.Split(line, ",")
			if len(parts) >= 3 {
				kind := strings.TrimSpace(parts[0])
				if kind == "0" || kind == "Background" {
					bm.BackgroundFile = strings.Trim(strings.TrimSpace(parts[2]), "\"")
				}
			}

		case "TimingPoints":
			parts := strings.Split(line, ",")
			if len(parts) < 2 {
				continue
			}
			t, _ := strconv.ParseFloat(strings.TrimSpace(parts[0]), 64)
			bl, _ := strconv.ParseFloat(strings.TrimSpace(parts[1]), 64)
			if math.IsNaN(bl) || math.IsInf(bl, 0) || bl > math.MaxInt32 || bl == 0 {
				continue
			}
			meter := 4
			if len(parts) > 2 && strings.TrimSpace(parts[2]) != "" {
				if m, e := strconv.Atoi(strings.TrimSpace(parts[2])); e == nil && m > 0 {
					meter = m
				}
			}
			sset := bm.SampleSet
			if len(parts) > 3 && strings.TrimSpace(parts[3]) != "" {
				sset, _ = strconv.Atoi(strings.TrimSpace(parts[3]))
			}
			sidx := 0
			if len(parts) > 4 && strings.TrimSpace(parts[4]) != "" {
				sidx, _ = strconv.Atoi(strings.TrimSpace(parts[4]))
			}
			vol := 1.0
			if len(parts) > 5 && strings.TrimSpace(parts[5]) != "" {
				v, _ := strconv.Atoi(strings.TrimSpace(parts[5]))
				vol = float64(v) / 100.0
			}
			uninh := bl > 0
			if len(parts) > 6 && strings.TrimSpace(parts[6]) != "" {
				u, _ := strconv.Atoi(strings.TrimSpace(parts[6]))
				uninh = u != 0
			}
			if bl < 0 {
				uninh = false
			}
			eff := 0
			if len(parts) > 7 && strings.TrimSpace(parts[7]) != "" {
				eff, _ = strconv.Atoi(strings.TrimSpace(parts[7]))
			}
			rawPoints = append(rawPoints, TimingPoint{
				Time:             t,
				BeatLength:       bl,
				Uninherited:      uninh,
				Meter:            meter,
				SampleSet:        sset,
				SampleIndex:      sidx,
				Volume:           vol,
				Kiai:             (eff & 1) != 0,
				OmitFirstBarLine: (eff & 8) != 0,
			})

		case "HitObjects":
			parts := strings.Split(line, ",")
			if len(parts) < 5 {
				continue
			}
			rawObjects = append(rawObjects, parseHitObjectRaw(parts))
		}
	}

	if !bm.ApproachRateSet {
		bm.ApproachRate = bm.OverallDifficulty
	}

	kc := int(math.Round(bm.CircleSize))
	if kc < 1 {
		kc = 4
	}
	if kc > 10 {
		kc = 10
	}
	bm.KeyCount = kc

	for i := range rawObjects {
		rawX := float64(rawObjects[i].Column)
		col := int(math.Floor(rawX * float64(bm.KeyCount) / 512.0))
		if col < 0 {
			col = 0
		} else if col >= bm.KeyCount {
			col = bm.KeyCount - 1
		}
		rawObjects[i].Column = col
	}

	sort.SliceStable(rawObjects, func(i, j int) bool {
		if rawObjects[i].StartTime != rawObjects[j].StartTime {
			return rawObjects[i].StartTime < rawObjects[j].StartTime
		}
		return rawObjects[i].Column < rawObjects[j].Column
	})

	for i := range rawObjects {
		rawObjects[i].Index = i
		if rawObjects[i].EndTime > bm.LastObjectTime {
			bm.LastObjectTime = rawObjects[i].EndTime
		}
	}
	if len(rawObjects) > 0 {
		bm.FirstObjectTime = rawObjects[0].StartTime
	}
	bm.HitObjects = rawObjects

	finalizeTimingsAndScroll(bm, rawPoints, scrollSpeed)
	precomputeCullingAndBarlines(bm)
	return bm, nil
}

func parseHitObjectRaw(parts []string) HitObject {
	x, _ := strconv.ParseFloat(strings.TrimSpace(parts[0]), 64)
	y, _ := strconv.ParseFloat(strings.TrimSpace(parts[1]), 64)
	t, _ := strconv.ParseFloat(strings.TrimSpace(parts[2]), 64)
	objType, _ := strconv.Atoi(strings.TrimSpace(parts[3]))
	hs, _ := strconv.Atoi(strings.TrimSpace(parts[4]))
	isSlider := (objType & 2) != 0
	isSpinner := (objType & 8) != 0
	isHold := (objType & 128) != 0

	endTime := t
	extrasStr := ""
	var curveType byte
	var curvePoints [][2]float64
	slides := 1
	pixelLength := 0.0
	var edgeSounds []int

	if isHold && len(parts) > 5 {
		hf := strings.TrimSpace(parts[5])
		if ci := strings.IndexByte(hf, ':'); ci >= 0 {
			endTime, _ = strconv.ParseFloat(hf[:ci], 64)
			extrasStr = hf[ci+1:]
		} else {
			endTime, _ = strconv.ParseFloat(hf, 64)
		}
	} else if isSpinner && len(parts) > 5 {
		endTime, _ = strconv.ParseFloat(strings.TrimSpace(parts[5]), 64)
		if len(parts) > 6 {
			extrasStr = strings.TrimSpace(parts[6])
		}
	} else if isSlider && len(parts) >= 8 {
		curveTokens := strings.Split(strings.TrimSpace(parts[5]), "|")
		if len(curveTokens) > 0 && len(curveTokens[0]) > 0 {
			curveType = curveTokens[0][0]
		}
		for _, cp := range curveTokens[1:] {
			xy := strings.Split(cp, ":")
			if len(xy) >= 2 {
				cx, _ := strconv.ParseFloat(strings.TrimSpace(xy[0]), 64)
				cy, _ := strconv.ParseFloat(strings.TrimSpace(xy[1]), 64)
				curvePoints = append(curvePoints, [2]float64{cx, cy})
			}
		}
		if sl, err := strconv.Atoi(strings.TrimSpace(parts[6])); err == nil && sl >= 1 {
			slides = sl
		}
		pixelLength, _ = strconv.ParseFloat(strings.TrimSpace(parts[7]), 64)
		if len(parts) > 8 && strings.TrimSpace(parts[8]) != "" {
			for _, es := range strings.Split(strings.TrimSpace(parts[8]), "|") {
				v, _ := strconv.Atoi(strings.TrimSpace(es))
				edgeSounds = append(edgeSounds, v)
			}
		}
		if len(parts) > 10 {
			extrasStr = strings.TrimSpace(parts[10])
		}
	} else if len(parts) > 5 {
		extrasStr = strings.TrimSpace(parts[5])
	}
	if endTime < t {
		endTime = t
	}

	var sset, aset, cidx int
	var vol float64
	var sfile string
	if extrasStr != "" {
		ex := strings.Split(extrasStr, ":")
		if len(ex) > 0 && ex[0] != "" {
			sset, _ = strconv.Atoi(ex[0])
		}
		if len(ex) > 1 && ex[1] != "" {
			aset, _ = strconv.Atoi(ex[1])
		}
		if len(ex) > 2 && ex[2] != "" {
			cidx, _ = strconv.Atoi(ex[2])
		}
		if len(ex) > 3 && ex[3] != "" {
			iv, _ := strconv.Atoi(ex[3])
			vol = float64(iv) / 100.0
		}
		if len(ex) > 4 && ex[4] != "" {
			sfile = strings.TrimSpace(ex[4])
		}
	}

	return HitObject{
		Column:      int(x),
		RawX:        x,
		RawY:        y,
		Type:        objType,
		NewCombo:    (objType & 4) != 0,
		StartTime:   t,
		EndTime:     endTime,
		IsHold:      isHold,
		Hitsound:    hs,
		SampleSet:   sset,
		AdditionSet: aset,
		CustomIndex: cidx,
		Volume:      vol,
		SampleFile:  sfile,
		CurveType:   curveType,
		CurvePoints: curvePoints,
		Slides:      slides,
		PixelLength: pixelLength,
		EdgeSounds:  edgeSounds,
	}
}

// TimingAt returns the active timing point at timeMs (or a default 120 BPM point).
func (b *Beatmap) TimingAt(timeMs float64) TimingPoint {
	if len(b.TimingPoints) == 0 {
		return TimingPoint{
			Time:           0,
			BeatLength:     500,
			BaseBeatLength: 500,
			SVMultiplier:   1.0,
			BPM:            120,
			Uninherited:    true,
			Meter:          4,
			SampleSet:      1,
			Volume:         1.0,
		}
	}
	idx := sort.SearchFloat64s(b.TimingTimes, timeMs)
	for idx < len(b.TimingTimes) && b.TimingTimes[idx] <= timeMs {
		idx++
	}
	idx--
	if idx < 0 {
		return b.TimingPoints[0]
	}
	return b.TimingPoints[idx]
}

func finalizeTimingsAndScroll(bm *Beatmap, rawPoints []TimingPoint, scrollSpeed float64) {
	if len(rawPoints) == 0 {
		rawPoints = []TimingPoint{{Time: 0, BeatLength: 500, Uninherited: true, Meter: 4, SampleSet: 1, Volume: 1}}
	}

	sort.SliceStable(rawPoints, func(i, j int) bool {
		if rawPoints[i].Time != rawPoints[j].Time {
			return rawPoints[i].Time < rawPoints[j].Time
		}
		return rawPoints[i].Uninherited && !rawPoints[j].Uninherited
	})

	var uninherited []TimingPoint
	for _, p := range rawPoints {
		if p.Uninherited && p.BeatLength > 0 {
			uninherited = append(uninherited, p)
		}
	}
	if len(uninherited) == 0 {
		uninherited = []TimingPoint{{Time: 0, BeatLength: 500, Uninherited: true, Meter: 4, SampleSet: 1, Volume: 1}}
	}

	bpmDurations := make(map[float64]float64)
	lastT := math.Max(bm.LastObjectTime, uninherited[len(uninherited)-1].Time+1000.0)
	minBPM := math.Inf(1)
	maxBPM := 0.0
	for i, p := range uninherited {
		bpm := 60000.0 / p.BeatLength
		if bpm < minBPM {
			minBPM = bpm
		}
		if bpm > maxBPM {
			maxBPM = bpm
		}
		nxt := lastT
		if i+1 < len(uninherited) {
			nxt = uninherited[i+1].Time
		}
		dur := math.Max(0, nxt-p.Time)
		key := math.Round(bpm*1000.0) / 1000.0
		bpmDurations[key] += dur
	}

	bestBPM := 120.0
	bestDur := -1.0
	for k, d := range bpmDurations {
		if d > bestDur {
			bestDur = d
			bestBPM = k
		}
	}
	if bestBPM <= 0 {
		bestBPM = 120.0
	}
	bm.MinBPM = minBPM
	bm.MaxBPM = maxBPM
	bm.ReferenceBPM = bestBPM

	// Official osu!lazer formula: ComputeScrollTime(S) = 11485 / S ms over 402 osu!px (768 - 124.8 = 643.2 in 768p space)
	travelTimeMs := 11485.0 / math.Max(1.0, scrollSpeed)
	bm.ScrollPxPerMsBase = 402.0 / travelTimeMs

	curBaseBL := uninherited[0].BeatLength
	curSV := 1.0
	prevTime := rawPoints[0].Time
	cumScroll := 0.0

	for i := range rawPoints {
		p := &rawPoints[i]
		if p.Uninherited && p.BeatLength > 0 {
			curBaseBL = p.BeatLength
			curSV = 1.0
		} else if p.BeatLength < 0 {
			curSV = clamp(100.0/(-p.BeatLength), 0.01, 10.0)
		} else {
			curSV = 1.0
		}
		p.BaseBeatLength = curBaseBL
		p.BPM = 60000.0 / curBaseBL
		p.SVMultiplier = curSV
		if i > 0 {
			cumScroll += (p.Time - prevTime) * rawPoints[i-1].Velocity
		}
		p.CumScroll = cumScroll
		p.Velocity = bm.ScrollPxPerMsBase * (p.BPM / bm.ReferenceBPM) * curSV
		prevTime = p.Time
	}

	bm.TimingPoints = rawPoints
	bm.TimingTimes = make([]float64, len(rawPoints))
	for i, p := range rawPoints {
		bm.TimingTimes[i] = p.Time
	}

	for i := range bm.HitObjects {
		bm.HitObjects[i].StartScroll = bm.ScrollAt(bm.HitObjects[i].StartTime)
		if bm.HitObjects[i].IsHold {
			bm.HitObjects[i].EndScroll = bm.ScrollAt(bm.HitObjects[i].EndTime)
		} else {
			bm.HitObjects[i].EndScroll = bm.HitObjects[i].StartScroll
		}
	}
}

func precomputeCullingAndBarlines(bm *Beatmap) {
	n := len(bm.HitObjects)
	bm.StartTimes = make([]float64, n)
	bm.PrefixMaxEnd = make([]float64, n)
	bm.StartScrolls = make([]float64, n)
	bm.PrefixMaxEndScroll = make([]float64, n)

	curMax := -1e18
	curMaxScroll := -1e18
	for i, o := range bm.HitObjects {
		if o.EndTime > curMax {
			curMax = o.EndTime
		}
		if o.EndScroll > curMaxScroll {
			curMaxScroll = o.EndScroll
		}
		bm.StartTimes[i] = o.StartTime
		bm.PrefixMaxEnd[i] = curMax
		bm.StartScrolls[i] = o.StartScroll
		bm.PrefixMaxEndScroll[i] = curMaxScroll
	}

	var uninherited []TimingPoint
	for _, p := range bm.TimingPoints {
		if p.Uninherited && p.BeatLength > 0 {
			uninherited = append(uninherited, p)
		}
	}
	endLimit := bm.LastObjectTime + 2000.0
	for i, tp := range uninherited {
		nextT := endLimit
		if i+1 < len(uninherited) {
			nextT = uninherited[i+1].Time
		}
		m := tp.Meter
		if m < 1 {
			m = 1
		}
		measureLen := tp.BeatLength * float64(m)
		if measureLen <= 1.0 {
			continue
		}
		t := tp.Time
		if tp.OmitFirstBarLine {
			t += measureLen
		}
		for t < nextT-1.0 {
			bm.BarlineTimes = append(bm.BarlineTimes, t)
			bm.BarlineScrolls = append(bm.BarlineScrolls, bm.ScrollAt(t))
			t += measureLen
		}
	}
}
