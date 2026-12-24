package catch

import (
	"math"
	"sort"

	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/replay"
)

const (
	PlayfieldW        = 512.0
	PlayfieldH        = 384.0
	CatcherY          = 340.0
	SpawnY            = -100.0
	CatcherBaseSize   = 106.75
	AllowedCatchRange = 0.8
	BaseDashSpeed     = 1.0
	BaseWalkSpeed     = 0.5
	RngSeed           = 1337
)

type ObjectKind int

const (
	KindFruit ObjectKind = iota
	KindDroplet
	KindTinyDroplet
	KindBanana
)

type HitObject struct {
	Index           int
	Kind            ObjectKind
	StartTime       float64
	OriginalX       float64
	XOffset         float64
	EffectiveX      float64
	ComboIdx        int
	FruitVisual     int // 0=pear, 1=grapes, 2=apple, 3=orange
	HyperDash       bool
	HyperTargetX    float64
	DistToHyperDash float64
	Hitsound        int
	SampleSet       int
	Volume          float64
}

type Beatmap struct {
	Source          *beatmap.Beatmap
	Objects         []HitObject
	CS              float64
	AR              float64
	HP              float64
	Scale           float64
	CatchWidth      float64
	TimePreempt     float64
	FirstObjectTime float64
	LastObjectTime  float64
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

func difficultyRangeInt(diff, min, mid, max float64) float64 {
	if diff > 5 {
		return math.Round(mid + (max-mid)*(diff-5)/5)
	}
	if diff < 5 {
		return math.Round(mid - (mid-min)*(5-diff)/5)
	}
	return mid
}

// Convert builds an osu!lazer Catch beatmap (supporting Mode=2 native and Mode=0 converts),
// applies LegacyRandom(1337) offsets, HardRock offsets, and exact HyperDash calculation.
func Convert(bm *beatmap.Beatmap, mods replay.Mods) *Beatmap {
	cs := bm.CircleSize
	ar := bm.ApproachRate
	hp := bm.HPDrain
	isHR := (mods & replay.ModHardRock) != 0
	if (mods & replay.ModEasy) != 0 {
		cs *= 0.5
		ar *= 0.5
		hp *= 0.5
	} else if isHR {
		cs = math.Min(10.0, cs*1.3)
		ar = math.Min(10.0, ar*1.4)
		hp = math.Min(10.0, hp*1.4)
	}

	scale := (1.0 - 0.7*(cs-5.0)/5.0) / 2.0
	if scale < 0.1 {
		scale = 0.1
	}
	catcherScale := scale * 2.0
	catchWidth := CatcherBaseSize * catcherScale * AllowedCatchRange
	timePreempt := difficultyRangeInt(ar, 1800.0, 1200.0, 450.0)

	cb := &Beatmap{
		Source:      bm,
		CS:          cs,
		AR:          ar,
		HP:          hp,
		Scale:       scale,
		CatchWidth:  catchWidth,
		TimePreempt: timePreempt,
	}

	rng := NewLegacyRandom(RngSeed)
	comboIdx := 0
	fruitVisual := 0

	// Step 1: Convert raw hit objects + generate nested JuiceStream & BananaShower objects
	type groupItem struct {
		obj       HitObject
		isStream  bool
		isSpinner bool
	}
	var all []HitObject

	sliderMult := bm.SliderMultiplier
	if sliderMult <= 0 {
		sliderMult = 1.4
	}
	tickRate := bm.SliderTickRate
	if tickRate <= 0 {
		tickRate = 1.0
	}

	for _, o := range bm.HitObjects {
		if o.NewCombo {
			comboIdx++
		}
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

		if (o.Type & 8) != 0 { // Spinner -> BananaShower
			dur := math.Max(1.0, o.EndTime-o.StartTime)
			spacing := dur
			for spacing > 100.0 {
				spacing /= 2.0
			}
			if spacing <= 0 {
				continue
			}
			for t := o.StartTime; t <= o.EndTime+1e-3; t += spacing {
				xOff := rng.NextDouble() * PlayfieldW
				// Exact osu!lazer LegacyRandom state preservation: 3 dummy calls per Banana
				_ = rng.Next()
				_ = rng.Next()
				_ = rng.Next()
				all = append(all, HitObject{
					Kind:        KindBanana,
					StartTime:   t,
					OriginalX:   0,
					XOffset:     xOff,
					EffectiveX:  clamp(xOff, 0, PlayfieldW),
					ComboIdx:    comboIdx,
					FruitVisual: 4,
					Hitsound:    o.Hitsound,
					SampleSet:   sset,
					Volume:      vol,
				})
			}
			continue
		}

		if (o.Type & 2) != 0 { // Slider -> JuiceStream
			slides := o.Slides
			if slides < 1 {
				slides = 1
			}
			vel := 100.0 * sliderMult * sv
			if vel <= 1e-3 {
				vel = 140.0
			}
			spanDur := (o.PixelLength / vel) * bl
			if spanDur < 1.0 {
				spanDur = 1.0
			}
			totalDur := spanDur * float64(slides)
			legacyEnd := math.Max(o.StartTime+totalDur/2.0, o.StartTime+totalDur-36.0)

			path := BuildSliderPath(o.CurveType, Vec2{o.RawX, o.RawY}, o.CurvePoints, o.PixelLength)
			posAtTime := func(t float64) float64 {
				elapsed := clamp(t-o.StartTime, 0, totalDur)
				spanIdx := int(elapsed / spanDur)
				if spanIdx >= slides {
					spanIdx = slides - 1
				}
				frac := (elapsed - float64(spanIdx)*spanDur) / spanDur
				if spanIdx%2 == 1 {
					frac = 1.0 - frac
				}
				return clamp(path.PositionAt(frac).X, 0, PlayfieldW)
			}

			// Collect major stream events (Head, Ticks, Repeats, Tail)
			type streamEv struct {
				t    float64
				kind ObjectKind
				x    float64
			}
			var evs []streamEv
			evs = append(evs, streamEv{t: o.StartTime, kind: KindFruit, x: clamp(o.RawX, 0, PlayfieldW)})

			tickDist := (100.0 * sliderMult * sv) / tickRate
			if tickDist < 1.0 {
				tickDist = 100.0
			}
			for span := 0; span < slides; span++ {
				spanStart := o.StartTime + float64(span)*spanDur
				for d := tickDist; d < o.PixelLength-10.0; d += tickDist {
					frac := d / o.PixelLength
					if span%2 == 1 {
						frac = 1.0 - frac
					}
					tt := spanStart + (d/o.PixelLength)*spanDur
					if tt < legacyEnd-10.0 {
						evs = append(evs, streamEv{t: tt, kind: KindDroplet, x: clamp(path.PositionAt(frac).X, 0, PlayfieldW)})
					}
				}
				if span < slides-1 {
					repT := o.StartTime + float64(span+1)*spanDur
					evs = append(evs, streamEv{t: repT, kind: KindFruit, x: posAtTime(repT)})
				}
			}
			evs = append(evs, streamEv{t: legacyEnd, kind: KindFruit, x: posAtTime(legacyEnd)})

			sort.SliceStable(evs, func(i, j int) bool {
				return evs[i].t < evs[j].t
			})

			// Emit events + TinyDroplets in gaps > 80ms
			for i, ev := range evs {
				if ev.kind == KindFruit {
					fv := fruitVisual % 4
					fruitVisual++
					all = append(all, HitObject{
						Kind:        KindFruit,
						StartTime:   ev.t,
						OriginalX:   ev.x,
						EffectiveX:  ev.x,
						ComboIdx:    comboIdx,
						FruitVisual: fv,
						Hitsound:    o.Hitsound,
						SampleSet:   sset,
						Volume:      vol,
					})
				} else {
					// Exact osu!lazer: 1 dummy RNG call for non-tiny Droplet
					_ = rng.Next()
					all = append(all, HitObject{
						Kind:        KindDroplet,
						StartTime:   ev.t,
						OriginalX:   ev.x,
						EffectiveX:  ev.x,
						ComboIdx:    comboIdx,
						FruitVisual: 0,
						Hitsound:    o.Hitsound,
						SampleSet:   sset,
						Volume:      vol,
					})
				}

				if i+1 < len(evs) {
					gap := evs[i+1].t - ev.t
					if gap > 80.0 {
						tinySpacing := gap
						for tinySpacing > 100.0 {
							tinySpacing /= 2.0
						}
						for tt := ev.t + tinySpacing; tt < evs[i+1].t-10.0; tt += tinySpacing {
							tx := posAtTime(tt)
							xOff := clamp(float64(rng.NextRange(-20, 20)), -tx, PlayfieldW-tx)
							all = append(all, HitObject{
								Kind:        KindTinyDroplet,
								StartTime:   tt,
								OriginalX:   tx,
								XOffset:     xOff,
								EffectiveX:  clamp(tx+xOff, 0, PlayfieldW),
								ComboIdx:    comboIdx,
								FruitVisual: 0,
								Hitsound:    0,
								SampleSet:   sset,
								Volume:      vol * 0.5,
							})
						}
					}
				}
			}
			continue
		}

		// Standard Circle -> Fruit
		ox := clamp(o.RawX, 0, PlayfieldW)
		fv := fruitVisual % 4
		fruitVisual++
		all = append(all, HitObject{
			Kind:        KindFruit,
			StartTime:   o.StartTime,
			OriginalX:   ox,
			EffectiveX:  ox,
			ComboIdx:    comboIdx,
			FruitVisual: fv,
			Hitsound:    o.Hitsound,
			SampleSet:   sset,
			Volume:      vol,
		})
	}

	// Step 2: HardRock deterministic horizontal offset (CatchBeatmapProcessor.applyHardRockOffset)
	if isHR {
		lastPos := -1.0
		lastStart := 0.0
		for i := range all {
			if all[i].Kind != KindFruit {
				continue
			}
			if lastPos < 0 {
				lastPos = all[i].OriginalX
				lastStart = all[i].StartTime
				continue
			}
			posDiff := all[i].OriginalX - lastPos
			timeDiff := int(all[i].StartTime - lastStart)
			if timeDiff > 1000 {
				lastPos = all[i].OriginalX
				lastStart = all[i].StartTime
				continue
			}
			if posDiff == 0 {
				offset := float64(rng.NextRange(-20, 20))
				all[i].XOffset += offset
				all[i].EffectiveX = clamp(all[i].OriginalX+all[i].XOffset, 0, PlayfieldW)
			}
			lastPos = all[i].EffectiveX
			lastStart = all[i].StartTime
		}
	}

	sort.SliceStable(all, func(i, j int) bool {
		return all[i].StartTime < all[j].StartTime
	})
	for i := range all {
		all[i].Index = i
		if all[i].StartTime > cb.LastObjectTime {
			cb.LastObjectTime = all[i].StartTime
		}
	}
	if len(all) > 0 {
		cb.FirstObjectTime = all[0].StartTime
	}

	// Step 3: Exact HyperDash initialization (CatchBeatmapProcessor.initialiseHyperDash)
	initialiseHyperDash(all, catchWidth)

	cb.Objects = all
	return cb
}

func initialiseHyperDash(objs []HitObject, catchWidth float64) {
	halfCatcherWidth := catchWidth / 2.0 / AllowedCatchRange
	var indices []int
	for i, o := range objs {
		if o.Kind == KindFruit || o.Kind == KindDroplet {
			indices = append(indices, i)
		}
	}
	if len(indices) < 2 {
		return
	}

	lastDir := 0
	lastExcess := halfCatcherWidth
	const graceMs = 1000.0 / 60.0 / 4.0 // 4.166667ms

	for k := 0; k < len(indices)-1; k++ {
		curr := &objs[indices[k]]
		next := &objs[indices[k+1]]

		thisDir := 0
		if next.EffectiveX > curr.EffectiveX {
			thisDir = 1
		} else if next.EffectiveX < curr.EffectiveX {
			thisDir = -1
		}

		timeToNext := float64(int(next.StartTime)-int(curr.StartTime)) - graceMs
		edge := halfCatcherWidth
		if lastDir == thisDir {
			edge = lastExcess
		}
		distToNext := math.Abs(next.EffectiveX-curr.EffectiveX) - edge
		distToHyper := timeToNext*BaseDashSpeed - distToNext

		if distToHyper < 0 {
			curr.HyperDash = true
			curr.HyperTargetX = next.EffectiveX
			curr.DistToHyperDash = 0
			lastExcess = halfCatcherWidth
		} else {
			curr.DistToHyperDash = distToHyper
			lastExcess = clamp(distToHyper, 0, halfCatcherWidth)
		}
		lastDir = thisDir
	}
}
