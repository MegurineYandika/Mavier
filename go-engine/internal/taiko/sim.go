package taiko

import (
	"math"
	"sort"

	"mavier/go-engine/internal/replay"
	"mavier/go-engine/internal/simulation"
)

type Judgement int

const (
	JudgeNone Judgement = iota
	JudgeGreat
	JudgeOk
	JudgeMiss
)

type HitWindows struct {
	Great float64
	Ok    float64
	Miss  float64
}

// ComputeHitWindows matches osu!lazer TaikoHitWindows.cs (identical for Classic & Lazer).
func ComputeHitWindows(od float64) HitWindows {
	return HitWindows{
		Great: math.Floor(DifficultyRange(od, 50.0, 35.0, 20.0)) - 0.5,
		Ok:    math.Floor(DifficultyRange(od, 120.0, 80.0, 50.0)) - 0.5,
		Miss:  math.Floor(DifficultyRange(od, 135.0, 95.0, 70.0)) - 0.5,
	}
}

type KeyFlash struct {
	TimeMs float64
	KeyBit int // 1=LDon, 2=LKat, 4=RDon, 8=RKat
}

type JudgeEvent struct {
	TimeMs   float64
	Judge    Judgement
	IsStrong bool
	IsBonus  bool
	ErrorMs  float64
}

type ObjectState struct {
	Judged      bool
	JudgeTime   float64
	Judge       Judgement
	StrongBonus bool
	RollHits    int
	SwellHits   int
	SwellDone   bool
}

type StateSnapshot struct {
	TimeMs    float64
	Score     int
	Combo     int
	MaxCombo  int
	Accuracy  float64
	HP        float64
	Great     int
	Ok        int
	Miss      int
	BonusHits int
	UR        float64
}

type HitErrorEvent struct {
	TimeMs  float64
	ErrorMs float64
	Judge   Judgement
}

type SimTimeline struct {
	Beatmap     *Beatmap
	Windows     HitWindows
	Objects     []ObjectState
	States      []StateSnapshot
	StateTimes  []float64
	KeyFlashes  []KeyFlash
	JudgeEvents []JudgeEvent
	HitErrors   []HitErrorEvent
	AudioEvents []simulation.KeyPressAudioEvent
	FinalScore  int
	FinalAcc    float64
	MaxCombo    int
	FinalHP     float64
	Great       int
	Ok          int
	Miss        int
}

func (s *SimTimeline) StateAt(timeMs float64) StateSnapshot {
	if len(s.States) == 0 {
		return StateSnapshot{Accuracy: 100.0}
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

// Simulate runs osu!lazer Taiko judgement, scoring (Lazer standardized 1,000,000), and audio simulation.
func Simulate(tb *Beatmap, rep *replay.Replay) *SimTimeline {
	win := ComputeHitWindows(tb.OD)
	st := &SimTimeline{
		Beatmap: tb,
		Windows: win,
		Objects: make([]ObjectState, len(tb.Objects)),
	}

	totalHits := 0
	for _, o := range tb.Objects {
		if o.Kind == KindDon || o.Kind == KindKat {
			totalHits++
		}
	}
	if totalHits < 1 {
		totalHits = 1
	}

	// Build rising-edge key press events from replay frames
	type pressEv struct {
		t      float64
		bit    int
		isKat  bool
		mask   int
	}
	var presses []pressEv
	prevButtons := 0
	for _, f := range rep.Frames {
		btn := f.Buttons & 0x0F
		rising := btn & ^prevButtons
		if rising != 0 {
			for _, bit := range []int{1, 2, 4, 8} {
				if (rising & bit) != 0 {
					isKat := (bit == 2) || (bit == 8)
					presses = append(presses, pressEv{t: f.TimeMs, bit: bit, isKat: isKat, mask: btn})
					st.KeyFlashes = append(st.KeyFlashes, KeyFlash{TimeMs: f.TimeMs, KeyBit: bit})
				}
			}
		}
		prevButtons = btn
	}

	// Running score/state
	great, okCnt, miss, bonusHits := 0, 0, 0, 0
	combo, maxCombo := 0, 0
	hp := 0.0
	var errSum, errSqSum float64
	errCount := 0
	accSum := 0.0
	comboScoreSum := 0.0
	maxComboScoreSum := 0.0
	for i := 1; i <= totalHits; i++ {
		maxComboScoreSum += math.Pow(float64(i), 0.5)
	}
	if maxComboScoreSum < 1 {
		maxComboScoreSum = 1
	}

	computeScore := func() (int, float64, float64) {
		judged := great + okCnt + miss
		acc := 100.0
		if judged > 0 {
			acc = (float64(great) + 0.5*float64(okCnt)) / float64(judged) * 100.0
		}
		accPortion := accSum / float64(totalHits)
		comboPortion := comboScoreSum / maxComboScoreSum
		score := int(math.Round(500000.0*accPortion + 500000.0*comboPortion + float64(bonusHits)*100.0))
		ur := 0.0
		if errCount >= 2 {
			mean := errSum / float64(errCount)
			variance := math.Max(0, errSqSum/float64(errCount)-mean*mean)
			ur = math.Sqrt(variance) * 10.0
		}
		return score, acc, ur
	}

	pushSnap := func(t float64) {
		sc, acc, ur := computeScore()
		st.States = append(st.States, StateSnapshot{
			TimeMs:    t,
			Score:     sc,
			Combo:     combo,
			MaxCombo:  maxCombo,
			Accuracy:  acc,
			HP:        hp,
			Great:     great,
			Ok:        okCnt,
			Miss:      miss,
			BonusHits: bonusHits,
			UR:        ur,
		})
		st.StateTimes = append(st.StateTimes, t)
	}
	pushSnap(-1e9)

	// Track last strong hit for 30ms double-hit bonus
	lastStrongIdx := -1
	lastStrongTime := -1e9
	lastStrongKat := false
	lastSwellKat := false
	hasLastSwell := false

	// Track drumroll tick usage
	rollTickUsed := make(map[int][]bool)
	for i, o := range tb.Objects {
		if o.Kind == KindDrumRoll {
			rollTickUsed[i] = make([]bool, len(o.Ticks))
		}
	}

	nextObj := 0
	autoMissBefore := func(t float64) {
		for nextObj < len(tb.Objects) {
			o := tb.Objects[nextObj]
			if o.Kind == KindDon || o.Kind == KindKat {
				if st.Objects[nextObj].Judged {
					nextObj++
					continue
				}
				if o.StartTime+win.Miss < t {
					st.Objects[nextObj].Judged = true
					st.Objects[nextObj].Judge = JudgeMiss
					st.Objects[nextObj].JudgeTime = o.StartTime + win.Miss
					miss++
					combo = 0
					hp = clamp(hp-0.025, 0, 1)
					st.JudgeEvents = append(st.JudgeEvents, JudgeEvent{
						TimeMs: o.StartTime + win.Miss,
						Judge:  JudgeMiss,
					})
					pushSnap(o.StartTime + win.Miss)
					nextObj++
					continue
				}
				break
			} else if o.EndTime < t {
				st.Objects[nextObj].Judged = true
				nextObj++
				continue
			}
			break
		}
	}

	for _, p := range presses {
		autoMissBefore(p.t)

		// Emit audio hitsound for keypress
		hs := 0
		if p.isKat {
			hs = 8 // clap -> kat
		}
		st.AudioEvents = append(st.AudioEvents, simulation.KeyPressAudioEvent{
			TimeMs:    p.t,
			Hitsound:  hs,
			SampleSet: 3, // drum
			Volume:    0.75,
		})

		// Check 30ms Strong double-hit bonus on just-hit note
		if lastStrongIdx >= 0 && !st.Objects[lastStrongIdx].StrongBonus &&
			p.isKat == lastStrongKat && (p.t-lastStrongTime) <= 30.0 {
			st.Objects[lastStrongIdx].StrongBonus = true
			bonusHits += 3
			st.AudioEvents = append(st.AudioEvents, simulation.KeyPressAudioEvent{
				TimeMs:    p.t,
				Hitsound:  hs | 4, // finish
				SampleSet: 3,
				Volume:    0.85,
			})
			pushSnap(p.t)
			continue
		}

		// 1. Check active Swell or DrumRoll covering p.t
		handledSpecial := false
		for i := nextObj; i < len(tb.Objects); i++ {
			o := tb.Objects[i]
			if o.StartTime-win.Miss > p.t {
				break
			}
			if o.Kind == KindSwell && p.t >= o.StartTime && p.t <= o.EndTime && !st.Objects[i].SwellDone {
				if !hasLastSwell || p.isKat != lastSwellKat {
					hasLastSwell = true
					lastSwellKat = p.isKat
					st.Objects[i].SwellHits++
					bonusHits++
					if st.Objects[i].SwellHits >= o.RequiredHits {
						st.Objects[i].SwellDone = true
						st.Objects[i].Judged = true
						st.Objects[i].Judge = JudgeGreat
						st.Objects[i].JudgeTime = p.t
						bonusHits += 5
						hp = clamp(hp+0.04, 0, 1)
						st.JudgeEvents = append(st.JudgeEvents, JudgeEvent{
							TimeMs: p.t, Judge: JudgeGreat, IsBonus: true,
						})
					}
					pushSnap(p.t)
				}
				handledSpecial = true
				break
			}
			if o.Kind == KindDrumRoll && p.t >= o.StartTime-o.TickSpacing*0.5 && p.t <= o.EndTime+o.TickSpacing*0.5 {
				used := rollTickUsed[i]
				bestTick := -1
				bestDist := o.TickSpacing * 0.5
				for ti, tt := range o.Ticks {
					if used[ti] {
						continue
					}
					d := math.Abs(p.t - tt)
					if d <= bestDist {
						bestDist = d
						bestTick = ti
					}
				}
				if bestTick >= 0 {
					used[bestTick] = true
					st.Objects[i].RollHits++
					bonusHits++
					if o.IsStrong {
						bonusHits++
					}
					hp = clamp(hp+0.005, 0, 1)
					pushSnap(p.t)
				}
				handledSpecial = true
				break
			}
		}
		if handledSpecial {
			continue
		}

		// 2. Check nearest unjudged Don/Kat Hit within ±Miss window
		targetIdx := -1
		for i := nextObj; i < len(tb.Objects); i++ {
			o := tb.Objects[i]
			if o.StartTime-win.Miss > p.t {
				break
			}
			if st.Objects[i].Judged {
				continue
			}
			if o.Kind != KindDon && o.Kind != KindKat {
				continue
			}
			if math.Abs(p.t-o.StartTime) <= win.Miss {
				targetIdx = i
				break
			}
		}
		if targetIdx < 0 {
			continue
		}

		o := tb.Objects[targetIdx]
		dt := p.t - o.StartTime
		absDt := math.Abs(dt)
		wantKat := o.Kind == KindKat

		var j Judgement
		if p.isKat != wantKat {
			j = JudgeMiss
		} else if absDt <= win.Great {
			j = JudgeGreat
		} else if absDt <= win.Ok {
			j = JudgeOk
		} else {
			j = JudgeMiss
		}

		st.Objects[targetIdx].Judged = true
		st.Objects[targetIdx].Judge = j
		st.Objects[targetIdx].JudgeTime = p.t

		switch j {
		case JudgeGreat:
			great++
			combo++
			if combo > maxCombo {
				maxCombo = combo
			}
			accSum += 1.0
			comboScoreSum += math.Pow(float64(combo), 0.5)
			hp = clamp(hp+0.015, 0, 1)
			errSum += dt
			errSqSum += dt * dt
			errCount++
			st.HitErrors = append(st.HitErrors, HitErrorEvent{
				TimeMs:  p.t,
				ErrorMs: dt,
				Judge:   JudgeGreat,
			})
			if o.IsStrong {
				lastStrongIdx = targetIdx
				lastStrongTime = p.t
				lastStrongKat = wantKat
			}
		case JudgeOk:
			okCnt++
			combo++
			if combo > maxCombo {
				maxCombo = combo
			}
			accSum += 0.5
			comboScoreSum += math.Pow(float64(combo), 0.5) * 0.5
			hp = clamp(hp+0.006, 0, 1)
			errSum += dt
			errSqSum += dt * dt
			errCount++
			st.HitErrors = append(st.HitErrors, HitErrorEvent{
				TimeMs:  p.t,
				ErrorMs: dt,
				Judge:   JudgeOk,
			})
		case JudgeMiss:
			miss++
			combo = 0
			hp = clamp(hp-0.025, 0, 1)
		}

		st.JudgeEvents = append(st.JudgeEvents, JudgeEvent{
			TimeMs:   p.t,
			Judge:    j,
			IsStrong: o.IsStrong,
			ErrorMs:  dt,
		})
		pushSnap(p.t)
	}

	autoMissBefore(1e18)
	sc, acc, _ := computeScore()
	st.FinalScore = sc
	st.FinalAcc = acc
	st.MaxCombo = maxCombo
	st.FinalHP = hp
	st.Great = great
	st.Ok = okCnt
	st.Miss = miss
	return st
}
