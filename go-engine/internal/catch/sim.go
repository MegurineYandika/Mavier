package catch

import (
	"math"
	"sort"

	"mavier/go-engine/internal/replay"
	"mavier/go-engine/internal/simulation"
)

type ObjectResult struct {
	Judged    bool
	Caught    bool
	CatchTime float64
	PlateOffX float64 // relative X on catcher plate when caught
}

type StateSnapshot struct {
	TimeMs      float64
	Score       int
	Combo       int
	MaxCombo    int
	Accuracy    float64
	HP          float64
	Fruits      int
	Droplets    int
	TinyDrops   int
	TinyMiss    int // katu
	Miss        int
	Bananas     int
	HyperActive bool
	HyperTarget float64
}

type PlateFruit struct {
	CatchTime   float64
	ClearTime   float64 // cleared on miss or platter full
	OffX        float64
	StackY      float64
	FruitVisual int
	ComboIdx    int
	Kind        ObjectKind
}

type SimTimeline struct {
	Beatmap     *Beatmap
	Replay      *replay.Replay
	Results     []ObjectResult
	States      []StateSnapshot
	StateTimes  []float64
	PlateFruits []PlateFruit
	AudioEvents []simulation.KeyPressAudioEvent
	FinalScore  int
	FinalAcc    float64
	MaxCombo    int
	Fruits      int
	Droplets    int
	TinyDrops   int
	TinyMiss    int
	Miss        int
	Bananas     int
}

func (s *SimTimeline) CatcherStateAt(timeMs float64) (x float64, dashing bool, facing int) {
	frames := s.Replay.Frames
	if len(frames) == 0 {
		return PlayfieldW / 2.0, false, 1
	}
	idx := sort.Search(len(frames), func(i int) bool {
		return frames[i].TimeMs > timeMs
	})
	if idx == 0 {
		return clamp(frames[0].X, 0, PlayfieldW), (frames[0].Buttons & 1) != 0, 1
	}
	if idx >= len(frames) {
		f := frames[len(frames)-1]
		return clamp(f.X, 0, PlayfieldW), (f.Buttons & 1) != 0, 1
	}
	f0 := frames[idx-1]
	f1 := frames[idx]
	dt := f1.TimeMs - f0.TimeMs
	frac := 0.0
	if dt > 1e-6 {
		frac = clamp((timeMs-f0.TimeMs)/dt, 0, 1)
	}
	x = clamp(f0.X+(f1.X-f0.X)*frac, 0, PlayfieldW)
	dashing = (f0.Buttons & 1) != 0
	facing = 1
	if f1.X < f0.X-0.5 {
		facing = -1
	}
	return x, dashing, facing
}

func (s *SimTimeline) StateAt(timeMs float64) StateSnapshot {
	if len(s.States) == 0 {
		return StateSnapshot{Accuracy: 100.0, HP: 1.0}
	}
	idx := sort.SearchFloat64s(s.StateTimes, timeMs)
	for idx < len(s.StateTimes) && s.StateTimes[idx] <= timeMs {
		idx++
	}
	idx--
	if idx < 0 {
		return s.States[0]
	}
	return s.States[idx]
}

// Simulate runs osu!lazer Catch hit detection, HyperDash state, platter stacking, and Lazer standardized scoring.
func Simulate(cb *Beatmap, rep *replay.Replay) *SimTimeline {
	st := &SimTimeline{
		Beatmap: cb,
		Replay:  rep,
		Results: make([]ObjectResult, len(cb.Objects)),
	}

	totalAccObjs := 0
	for _, o := range cb.Objects {
		if o.Kind != KindBanana {
			totalAccObjs++
		}
	}
	if totalAccObjs < 1 {
		totalAccObjs = 1
	}

	halfW := cb.CatchWidth * 0.5
	fruits, droplets, tinyDrops, tinyMiss, miss, bananas := 0, 0, 0, 0, 0, 0
	combo, maxCombo := 0, 0
	hp := 1.0
	hyperActive := false
	hyperTarget := 0.0

	maxComboScoreSum := 0.0
	for i := 1; i <= totalAccObjs; i++ {
		maxComboScoreSum += math.Pow(float64(i), 0.5)
	}
	if maxComboScoreSum < 1 {
		maxComboScoreSum = 1
	}
	comboScoreSum := 0.0

	// Active indices of plate fruits so we can mark ClearTime on miss
	var activePlate []int

	computeScore := func() (int, float64) {
		caught := fruits + droplets + tinyDrops
		total := caught + tinyMiss + miss
		acc := 100.0
		if total > 0 {
			acc = float64(caught) / float64(total) * 100.0
		}
		accPortion := float64(caught) / float64(totalAccObjs)
		comboPortion := comboScoreSum / maxComboScoreSum
		score := int(math.Round(600000.0*accPortion + 400000.0*comboPortion + float64(bananas)*1100.0))
		return score, acc
	}

	pushSnap := func(t float64) {
		sc, acc := computeScore()
		st.States = append(st.States, StateSnapshot{
			TimeMs:      t,
			Score:       sc,
			Combo:       combo,
			MaxCombo:    maxCombo,
			Accuracy:    acc,
			HP:          hp,
			Fruits:      fruits,
			Droplets:    droplets,
			TinyDrops:   tinyDrops,
			TinyMiss:    tinyMiss,
			Miss:        miss,
			Bananas:     bananas,
			HyperActive: hyperActive,
			HyperTarget: hyperTarget,
		})
		st.StateTimes = append(st.StateTimes, t)
	}
	pushSnap(-1e9)

	for i, o := range cb.Objects {
		cx, _, _ := st.CatcherStateAt(o.StartTime)
		dx := o.EffectiveX - cx
		caught := math.Abs(dx) <= halfW

		// Clear hyperdash once we've reached/passed target time
		if hyperActive && math.Abs(cx-hyperTarget) <= halfW {
			hyperActive = false
		}

		st.Results[i] = ObjectResult{
			Judged:    true,
			Caught:    caught,
			CatchTime: o.StartTime,
			PlateOffX: dx,
		}

		if caught {
			switch o.Kind {
			case KindFruit:
				fruits++
				combo++
				if combo > maxCombo {
					maxCombo = combo
				}
				comboScoreSum += math.Pow(float64(combo), 0.5)
				hp = clamp(hp+0.04, 0, 1)
				if o.HyperDash {
					hyperActive = true
					hyperTarget = o.HyperTargetX
				}
				// Stack onto catcher plate (cap visible stack height cleanly)
				stackY := float64(len(activePlate)%10) * 8.0
				pIdx := len(st.PlateFruits)
				st.PlateFruits = append(st.PlateFruits, PlateFruit{
					CatchTime:   o.StartTime,
					ClearTime:   1e18,
					OffX:        clamp(dx, -halfW*0.85, halfW*0.85),
					StackY:      stackY,
					FruitVisual: o.FruitVisual,
					ComboIdx:    o.ComboIdx,
					Kind:        o.Kind,
				})
				activePlate = append(activePlate, pIdx)
				if len(activePlate) > 18 {
					st.PlateFruits[activePlate[0]].ClearTime = o.StartTime
					activePlate = activePlate[1:]
				}
				st.AudioEvents = append(st.AudioEvents, simulation.KeyPressAudioEvent{
					TimeMs:    o.StartTime,
					Hitsound:  o.Hitsound,
					SampleSet: o.SampleSet,
					Volume:    o.Volume * 0.7,
				})
			case KindDroplet:
				droplets++
				combo++
				if combo > maxCombo {
					maxCombo = combo
				}
				comboScoreSum += math.Pow(float64(combo), 0.5)
				hp = clamp(hp+0.02, 0, 1)
				if o.HyperDash {
					hyperActive = true
					hyperTarget = o.HyperTargetX
				}
				st.AudioEvents = append(st.AudioEvents, simulation.KeyPressAudioEvent{
					TimeMs:    o.StartTime,
					Hitsound:  0,
					SampleSet: o.SampleSet,
					Volume:    o.Volume * 0.45,
				})
			case KindTinyDroplet:
				tinyDrops++
				hp = clamp(hp+0.005, 0, 1)
			case KindBanana:
				bananas++
				st.AudioEvents = append(st.AudioEvents, simulation.KeyPressAudioEvent{
					TimeMs:    o.StartTime,
					Hitsound:  2, // whistle-like tick
					SampleSet: o.SampleSet,
					Volume:    o.Volume * 0.35,
				})
			}
		} else {
			switch o.Kind {
			case KindFruit, KindDroplet:
				miss++
				combo = 0
				hyperActive = false
				hp = clamp(hp-0.08, 0, 1)
				// Clear platter on miss
				for _, pi := range activePlate {
					st.PlateFruits[pi].ClearTime = o.StartTime
				}
				activePlate = activePlate[:0]
			case KindTinyDroplet:
				// TinyDroplet miss -> Katu (0 HP drain, no combo break!)
				tinyMiss++
			case KindBanana:
				// Banana miss has no penalty
			}
		}

		pushSnap(o.StartTime)
	}

	sc, acc := computeScore()
	st.FinalScore = sc
	st.FinalAcc = acc
	st.MaxCombo = maxCombo
	st.Fruits = fruits
	st.Droplets = droplets
	st.TinyDrops = tinyDrops
	st.TinyMiss = tinyMiss
	st.Miss = miss
	st.Bananas = bananas
	return st
}
