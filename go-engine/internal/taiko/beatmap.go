package taiko

import (
	"math"
	"sort"

	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/replay"
)

const (
	VelocityMultiplier = 1.4
	BasePlayfieldH     = 200.0
	DefaultNoteSize    = 0.475
	StrongNoteScale    = 1.0 / 0.65
)

type ObjectKind int

const (
	KindDon ObjectKind = iota
	KindKat
	KindDrumRoll
	KindSwell
)

type HitObject struct {
	Index            int
	Kind             ObjectKind
	StartTime        float64
	EndTime          float64
	IsStrong         bool
	ScrollMultiplier float64
	TickSpacing      float64
	Ticks            []float64
	RequiredHits     int
	Hitsound         int
	SampleSet        int
	Volume           float64
}

type Barline struct {
	Time             float64
	Major            bool
	ScrollMultiplier float64
}

type Beatmap struct {
	Source          *beatmap.Beatmap
	Objects         []HitObject
	Barlines        []Barline
	OD              float64
	HP              float64
	SliderMult      float64
	FirstObjectTime float64
	LastObjectTime  float64
}

func DifficultyRange(difficulty, min, mid, max float64) float64 {
	if difficulty > 5 {
		return mid + (max-mid)*(difficulty-5)/5
	}
	if difficulty < 5 {
		return mid - (mid-min)*(5-difficulty)/5
	}
	return mid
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

// TimeRange matches osu!lazer TaikoPlayfieldAdjustmentContainer / OverlappingScrollAlgorithm.
func TimeRange(aspect float64) float64 {
	a := clamp(aspect, 5.0/4.0, 16.0/9.0)
	return (a*480.0 - 160.0) * 10.0 / VelocityMultiplier
}

func Convert(bm *beatmap.Beatmap, mods replay.Mods) *Beatmap {
	od := bm.OverallDifficulty
	hp := bm.HPDrain
	sm := bm.SliderMultiplier
	if sm <= 0 {
		sm = 1.4
	}
	if (mods & replay.ModEasy) != 0 {
		od *= 0.5
		hp *= 0.5
		sm *= 0.8
	} else if (mods & replay.ModHardRock) != 0 {
		od = math.Min(10.0, od*1.4)
		hp = math.Min(10.0, hp*1.4)
		sm *= 1.4 * (4.0 / 3.0)
	}

	scrollMultAt := func(t float64) float64 {
		tp := bm.TimingAt(t)
		bl := tp.BaseBeatLength
		if bl <= 0 {
			bl = 500.0
		}
		sv := clamp(tp.SVMultiplier, 0.01, 10.0)
		return sm * sv * (1000.0 / bl)
	}

	tb := &Beatmap{
		Source:     bm,
		OD:         od,
		HP:         hp,
		SliderMult: sm,
	}

	tickRate := 4.0
	if math.Abs(bm.SliderTickRate-3.0) < 1e-3 {
		tickRate = 3.0
	}

	isNative := bm.Mode == 1
	for _, o := range bm.HitObjects {
		tp := bm.TimingAt(o.StartTime)
		bl := tp.BaseBeatLength
		if bl <= 0 {
			bl = 500.0
		}
		sv := clamp(tp.SVMultiplier, 0.01, 10.0)
		vol := o.Volume
		if vol <= 0 {
			vol = tp.Volume
		}
		if vol <= 0 {
			vol = 1.0
		}
		sset := o.SampleSet
		if sset == 0 {
			sset = tp.SampleSet
		}
		if sset == 0 {
			sset = 1
		}
		sMult := scrollMultAt(o.StartTime)

		if (o.Type & 8) != 0 { // Spinner -> Swell
			dur := math.Max(1.0, o.EndTime-o.StartTime)
			req := int(math.Floor((dur / 1000.0) * DifficultyRange(od, 3.0, 5.0, 7.5) * 1.65))
			if req < 1 {
				req = 1
			}
			tb.Objects = append(tb.Objects, HitObject{
				Kind:             KindSwell,
				StartTime:        o.StartTime,
				EndTime:          o.EndTime,
				ScrollMultiplier: sMult,
				RequiredHits:     req,
				Hitsound:         o.Hitsound,
				SampleSet:        sset,
				Volume:           vol,
			})
			continue
		}

		if (o.Type & 2) != 0 { // Slider -> DrumRoll (or converted hits)
			slides := o.Slides
			if slides < 1 {
				slides = 1
			}
			baseSM := bm.SliderMultiplier
			if baseSM <= 0 {
				baseSM = 1.4
			}
			distance := o.PixelLength * VelocityMultiplier * float64(slides)
			taikoVel := 100.0 * (baseSM * VelocityMultiplier) * sv
			if taikoVel <= 1e-3 {
				taikoVel = 140.0
			}
			dur := (distance / taikoVel) * bl
			endT := o.StartTime + dur
			tickSpacing := bl / tickRate
			if tickSpacing < 10.0 {
				tickSpacing = 10.0
			}

			if isNative || dur >= 2.0*bl {
				var ticks []float64
				for tt := o.StartTime; tt <= endT+tickSpacing*0.5+1e-3; tt += tickSpacing {
					ticks = append(ticks, tt)
				}
				tb.Objects = append(tb.Objects, HitObject{
					Kind:             KindDrumRoll,
					StartTime:        o.StartTime,
					EndTime:          endT,
					IsStrong:         (o.Hitsound & 4) != 0,
					ScrollMultiplier: sMult,
					TickSpacing:      tickSpacing,
					Ticks:            ticks,
					Hitsound:         o.Hitsound,
					SampleSet:        sset,
					Volume:           vol,
				})
			} else {
				// Converted short slider -> stream of Hits
				step := tickSpacing
				idx := 0
				for tt := o.StartTime; tt <= endT+step*0.125; tt += step {
					hs := o.Hitsound
					if idx < len(o.EdgeSounds) {
						hs = o.EdgeSounds[idx]
					}
					kind := KindDon
					if (hs & (2 | 8)) != 0 {
						kind = KindKat
					}
					tb.Objects = append(tb.Objects, HitObject{
						Kind:             kind,
						StartTime:        tt,
						EndTime:          tt,
						IsStrong:         (hs & 4) != 0,
						ScrollMultiplier: scrollMultAt(tt),
						Hitsound:         hs,
						SampleSet:        sset,
						Volume:           vol,
					})
					idx++
				}
			}
			continue
		}

		// Standard Circle -> Don or Kat
		kind := KindDon
		if (o.Hitsound & (2 | 8)) != 0 {
			kind = KindKat
		}
		tb.Objects = append(tb.Objects, HitObject{
			Kind:             kind,
			StartTime:        o.StartTime,
			EndTime:          o.StartTime,
			IsStrong:         (o.Hitsound & 4) != 0,
			ScrollMultiplier: sMult,
			Hitsound:         o.Hitsound,
			SampleSet:        sset,
			Volume:           vol,
		})
	}

	sort.SliceStable(tb.Objects, func(i, j int) bool {
		return tb.Objects[i].StartTime < tb.Objects[j].StartTime
	})
	for i := range tb.Objects {
		tb.Objects[i].Index = i
		if tb.Objects[i].EndTime > tb.LastObjectTime {
			tb.LastObjectTime = tb.Objects[i].EndTime
		}
	}
	if len(tb.Objects) > 0 {
		tb.FirstObjectTime = tb.Objects[0].StartTime
	}

	// Barlines from beatmap uninherited timing points
	for i, bt := range bm.BarlineTimes {
		tb.Barlines = append(tb.Barlines, Barline{
			Time:             bt,
			Major:            i%4 == 0,
			ScrollMultiplier: scrollMultAt(bt),
		})
	}
	return tb
}
