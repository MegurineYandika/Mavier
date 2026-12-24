package simulation

import (
	"math"
	"sort"
	"strings"

	"mavier/go-engine/internal/beatmap"
	"mavier/go-engine/internal/replay"
)

type HitEvent struct {
	TimeMs    float64
	Column    int
	Judgement string // "300g", "300", "200", "100", "50", "0"
	ErrorMs   float64
	IsHoldEnd bool
}

type HitWindows struct {
	W300g float64
	W300  float64
	W200  float64
	W100  float64
	W50   float64
	WMiss float64
}

func difficultyRange(od, minVal, midVal, maxVal float64) float64 {
	if od > 5.0 {
		return midVal + (maxVal-midVal)*(od-5.0)/5.0
	}
	if od < 5.0 {
		return midVal + (midVal-minVal)*(od-5.0)/5.0
	}
	return midVal
}

func ComputeHitWindows(od float64, mods replay.Mods, rate float64, lazerWindows bool) HitWindows {
	diffMult := 1.0
	if (mods & replay.ModEasy) != 0 {
		diffMult = 1.0 / 1.4
	} else if (mods & replay.ModHardRock) != 0 {
		diffMult = 1.4
	}
	if rate <= 0 {
		rate = 1.0
	}
	totalMult := rate / diffMult
	w := func(base float64) float64 {
		return math.Floor(base*totalMult) + 0.5
	}
	if lazerWindows {
		return HitWindows{
			W300g: w(difficultyRange(od, 22.4, 19.4, 13.9)),
			W300:  w(64.0 - 3.0*od),
			W200:  w(97.0 - 3.0*od),
			W100:  w(127.0 - 3.0*od),
			W50:   w(151.0 - 3.0*od),
			WMiss: w(188.0 - 3.0*od),
		}
	}
	invOD := math.Max(0.0, math.Min(10.0, 10.0-od))
	return HitWindows{
		W300g: w(16.0),
		W300:  w(34.0 + 3.0*invOD),
		W200:  w(67.0 + 3.0*invOD),
		W100:  w(97.0 + 3.0*invOD),
		W50:   w(121.0 + 3.0*invOD),
		WMiss: w(158.0 + 3.0*invOD),
	}
}

func judgeError(absErr float64, hw HitWindows) string {
	switch {
	case absErr <= hw.W300g:
		return "300g"
	case absErr <= hw.W300:
		return "300"
	case absErr <= hw.W200:
		return "200"
	case absErr <= hw.W100:
		return "100"
	case absErr <= hw.W50:
		return "50"
	default:
		return "0"
	}
}

type ObjectState struct {
	HasHitTime     bool
	HitTime        float64
	HasPressTime   bool
	PressTime      float64
	HasReleaseTime bool
	ReleaseTime    float64
	Judged           bool
	Missed           bool
	HeadMissed       bool
	Holding          bool
	Dropped          bool
	HasMissingTime   bool
	MissingStartTime float64
	HeadError        float64
}

type KeyPressAudioEvent struct {
	TimeMs      float64
	Column      int
	Hitsound    int
	SampleSet   int
	AdditionSet int
	CustomIndex int
	Volume      float64
	SampleFile  string
}

type SimTimeline struct {
	FrameTimes      []float64
	FrameMasks      []int
	ObjectStates    []ObjectState
	HitEvents       []HitEvent
	HitEventTimes   []float64
	AudioEvents     []KeyPressAudioEvent
	AudioEventTimes []float64
	CumCombo        []int
	CumMaxCombo     []int
	CumScore        []int
	CumAcc          []float64
	CumCounts       [][6]int
	CumHP           []float64
	CumEarly         []int
	CumLate          []int
	CumLastComboTime []float64
	CumLastBreakTime []float64
	ColReleaseTimes  [][]float64
	HitWindows       HitWindows
	ScoreMode        string // "v1", "v2", "lazer"
	FinalScore       int
	FinalAcc         float64
}

func (s *SimTimeline) LastReleaseBefore(col int, timeMs float64) float64 {
	if col < 0 || col >= len(s.ColReleaseTimes) {
		return -1e9
	}
	rts := s.ColReleaseTimes[col]
	if len(rts) == 0 {
		return -1e9
	}
	idx := sort.SearchFloat64s(rts, timeMs)
	for idx < len(rts) && rts[idx] <= timeMs {
		idx++
	}
	idx--
	if idx < 0 {
		return -1e9
	}
	return rts[idx]
}

func (s *SimTimeline) ComboAnimAt(timeMs float64) (float64, float64) {
	if len(s.HitEventTimes) == 0 {
		return -1e9, -1e9
	}
	idx := sort.SearchFloat64s(s.HitEventTimes, timeMs)
	for idx < len(s.HitEventTimes) && s.HitEventTimes[idx] <= timeMs {
		idx++
	}
	idx--
	if idx < 0 {
		return -1e9, -1e9
	}
	return s.CumLastComboTime[idx], s.CumLastBreakTime[idx]
}

func (s *SimTimeline) MaxComboAt(timeMs float64) int {
	if len(s.HitEventTimes) == 0 {
		return 0
	}
	idx := sort.SearchFloat64s(s.HitEventTimes, timeMs)
	for idx < len(s.HitEventTimes) && s.HitEventTimes[idx] <= timeMs {
		idx++
	}
	idx--
	if idx < 0 {
		return 0
	}
	return s.CumMaxCombo[idx]
}

func (s *SimTimeline) EarlyLateAt(timeMs float64) (int, int) {
	if len(s.HitEventTimes) == 0 {
		return 0, 0
	}
	idx := sort.SearchFloat64s(s.HitEventTimes, timeMs)
	for idx < len(s.HitEventTimes) && s.HitEventTimes[idx] <= timeMs {
		idx++
	}
	idx--
	if idx < 0 {
		return 0, 0
	}
	return s.CumEarly[idx], s.CumLate[idx]
}

func (s *SimTimeline) ExtendedStatsAt(timeMs float64) ([6]int, float64) {
	if len(s.HitEventTimes) == 0 {
		return [6]int{}, 1.0
	}
	idx := sort.SearchFloat64s(s.HitEventTimes, timeMs)
	for idx < len(s.HitEventTimes) && s.HitEventTimes[idx] <= timeMs {
		idx++
	}
	idx--
	if idx < 0 {
		return [6]int{}, 1.0
	}
	return s.CumCounts[idx], s.CumHP[idx]
}

func (s *SimTimeline) KPSAt(timeMs float64, rate float64) int {
	if len(s.AudioEventTimes) == 0 {
		return 0
	}
	winMs := 1000.0 * rate
	hi := sort.SearchFloat64s(s.AudioEventTimes, timeMs)
	for hi < len(s.AudioEventTimes) && s.AudioEventTimes[hi] <= timeMs {
		hi++
	}
	lo := sort.SearchFloat64s(s.AudioEventTimes, timeMs-winMs)
	if hi <= lo {
		return 0
	}
	return hi - lo
}

func (s *SimTimeline) RecentHitEvents(timeMs float64, windowMs float64, maxItems int) []HitEvent {
	if len(s.HitEventTimes) == 0 {
		return nil
	}
	hi := sort.SearchFloat64s(s.HitEventTimes, timeMs)
	for hi < len(s.HitEventTimes) && s.HitEventTimes[hi] <= timeMs {
		hi++
	}
	lo := sort.SearchFloat64s(s.HitEventTimes, timeMs-windowMs)
	if hi-lo > maxItems {
		lo = hi - maxItems
	}
	if lo >= hi {
		return nil
	}
	return s.HitEvents[lo:hi]
}

func (s *SimTimeline) KeyMaskAt(timeMs float64) int {
	if len(s.FrameTimes) == 0 {
		return 0
	}
	idx := sort.SearchFloat64s(s.FrameTimes, timeMs)
	for idx < len(s.FrameTimes) && s.FrameTimes[idx] <= timeMs {
		idx++
	}
	idx--
	if idx < 0 {
		return 0
	}
	return s.FrameMasks[idx]
}

func (s *SimTimeline) StatsAt(timeMs float64) (int, int, float64, *HitEvent) {
	if len(s.HitEventTimes) == 0 {
		return 0, 0, 100.0, nil
	}
	idx := sort.SearchFloat64s(s.HitEventTimes, timeMs)
	for idx < len(s.HitEventTimes) && s.HitEventTimes[idx] <= timeMs {
		idx++
	}
	idx--
	if idx < 0 {
		return 0, 0, 100.0, nil
	}
	ev := s.HitEvents[idx]
	return s.CumCombo[idx], s.CumScore[idx], s.CumAcc[idx], &ev
}

func ResolveScoreMode(mods replay.Mods, lazerWindows bool, scoreMode string) string {
	sm := strings.ToLower(strings.TrimSpace(scoreMode))
	if sm == "v1" || sm == "v2" || sm == "lazer" {
		return sm
	}
	if lazerWindows {
		return "lazer"
	}
	if (mods & replay.ModScoreV2) != 0 {
		return "v2"
	}
	return "v1"
}

func SimulateReplay(bm *beatmap.Beatmap, rep *replay.Replay, lazerWindows bool) *SimTimeline {
	return SimulateReplayWithMode(bm, rep, lazerWindows, "auto")
}

func SimulateReplayWithMode(bm *beatmap.Beatmap, rep *replay.Replay, lazerWindows bool, scoreMode string) *SimTimeline {
	mode := ResolveScoreMode(rep.Mods, lazerWindows, scoreMode)
	isSplitLN := mode == "v2" || mode == "lazer"
	rate := rep.Mods.RateMultiplier()
	// ManiaHitWindows.cs: ScoreV2 uses OD-dependent 300g window (same as Lazer); Classic fixed 16.5ms is V1-only
	hw := ComputeHitWindows(bm.OverallDifficulty, rep.Mods, rate, lazerWindows || isSplitLN)
	k := bm.KeyCount
	objs := bm.HitObjects
	n := len(objs)

	states := make([]ObjectState, n)
	colQueues := make([][]int, k)
	colReleaseTimes := make([][]float64, k)
	for i, o := range objs {
		colQueues[o.Column] = append(colQueues[o.Column], i)
	}
	colPtr := make([]int, k)
	activeHold := make([]int, k)
	for i := range activeHold {
		activeHold[i] = -1
	}

	frameTimes := make([]float64, len(rep.Frames))
	frameMasks := make([]int, len(rep.Frames))
	for i, f := range rep.Frames {
		frameTimes[i] = f.TimeMs
		frameMasks[i] = f.KeyMask
	}

	var hitEvents []HitEvent
	var audioEvents []KeyPressAudioEvent

	advanceMisses := func(col int, upToTime float64) {
		q := colQueues[col]
		for colPtr[col] < len(q) {
			idx := q[colPtr[col]]
			obj := objs[idx]
			if obj.StartTime+hw.WMiss < upToTime {
				st := &states[idx]
				if !st.Judged {
					st.Judged = true
					st.Missed = true
					st.Dropped = true
					st.HasHitTime = true
					st.HitTime = obj.StartTime + hw.WMiss
					st.HasMissingTime = true
					st.MissingStartTime = st.HitTime
					hitEvents = append(hitEvents, HitEvent{
						TimeMs:    st.HitTime,
						Column:    col,
						Judgement: "0",
						ErrorMs:   hw.WMiss,
					})
					if isSplitLN && obj.IsHold {
						hitEvents = append(hitEvents, HitEvent{
							TimeMs:    math.Max(st.HitTime, obj.EndTime),
							Column:    col,
							Judgement: "0",
							ErrorMs:   hw.WMiss,
							IsHoldEnd: true,
						})
					}
				}
				colPtr[col]++
			} else {
				break
			}
		}
	}

	finishHeldLN := func(col int, tNow float64, released bool) {
		idx := activeHold[col]
		if idx < 0 {
			return
		}
		obj := objs[idx]
		st := &states[idx]
		if released {
			if tNow >= obj.EndTime-hw.WMiss*1.5 {
				tailErr := math.Abs(tNow - obj.EndTime)
				var j string
				if isSplitLN {
					// TailNote.RELEASE_WINDOW_LENIENCE = 1.5 (DrawableHoldNoteTail.cs:58-60)
					j = judgeError(tailErr/1.5, hw)
					if (st.Dropped || st.HeadMissed) && j != "0" && j != "50" {
						j = "50"
					}
				} else {
					// osu!stable ScoreV1 averages raw |headErr| and |tailErr| without /1.5 (verified N=150)
					combined := (math.Abs(st.HeadError) + tailErr) * 0.5
					j = judgeError(combined, hw)
				}
				st.Judged = true
				if j == "0" {
					st.Missed = true
				}
				st.Holding = false
				st.HasHitTime = true
				st.HitTime = tNow
				st.HasReleaseTime = true
				st.ReleaseTime = tNow
				hitEvents = append(hitEvents, HitEvent{
					TimeMs:    tNow,
					Column:    col,
					Judgement: j,
					ErrorMs:   tNow - obj.EndTime,
					IsHoldEnd: true,
				})
			} else {
				st.Dropped = true
				st.Holding = false
				st.HasReleaseTime = true
				st.ReleaseTime = tNow
				st.HasMissingTime = true
				st.MissingStartTime = tNow
				st.Judged = true
				if !isSplitLN && tNow >= obj.EndTime-hw.WMiss*2.0 {
					hitEvents = append(hitEvents, HitEvent{
						TimeMs:    tNow,
						Column:    col,
						Judgement: "50",
						ErrorMs:   tNow - obj.EndTime,
						IsHoldEnd: true,
					})
				} else {
					st.Missed = true
					hitEvents = append(hitEvents, HitEvent{
						TimeMs:    tNow,
						Column:    col,
						Judgement: "0",
						ErrorMs:   tNow - obj.EndTime,
						IsHoldEnd: true,
					})
				}
			}
			activeHold[col] = -1
		} else {
			overLim := hw.WMiss * 1.5
			if isSplitLN {
				overLim = hw.W50 * 1.5
			}
			if tNow > obj.EndTime+overLim {
				st.Judged = true
				st.Holding = false
				st.HasHitTime = true
				st.HitTime = obj.EndTime + overLim
				st.HasReleaseTime = true
				st.ReleaseTime = st.HitTime
				oj := "50"
				if isSplitLN {
					oj = "0"
					st.Missed = true
				}
				hitEvents = append(hitEvents, HitEvent{
					TimeMs:    st.HitTime,
					Column:    col,
					Judgement: oj,
					ErrorMs:   overLim,
					IsHoldEnd: true,
				})
				activeHold[col] = -1
			}
		}
	}

	timingAt := func(t float64) *beatmap.TimingPoint {
		if len(bm.TimingPoints) == 0 {
			return nil
		}
		idx := sort.SearchFloat64s(bm.TimingTimes, t)
		for idx < len(bm.TimingTimes) && bm.TimingTimes[idx] <= t {
			idx++
		}
		idx--
		if idx < 0 {
			idx = 0
		}
		return &bm.TimingPoints[idx]
	}

	prevMask := 0
	for _, f := range rep.Frames {
		t := f.TimeMs
		mask := f.KeyMask
		for col := 0; col < k; col++ {
			bit := 1 << col
			wasDown := (prevMask & bit) != 0
			isDown := (mask & bit) != 0

			if !isDown && wasDown {
				colReleaseTimes[col] = append(colReleaseTimes[col], t)
			}
			if activeHold[col] >= 0 {
				finishHeldLN(col, t, !isDown && wasDown)
			}
			advanceMisses(col, t)

			if isDown && !wasDown {
				tp := timingAt(t)
				defSset := bm.SampleSet
				defSidx := 0
				defVol := 1.0
				if tp != nil {
					defSset = tp.SampleSet
					defSidx = tp.SampleIndex
					defVol = tp.Volume
				}

				q := colQueues[col]
				// OrderedHitPolicy: a note is not hittable once t >= nextObject.StartTime
				for colPtr[col]+1 < len(q) {
					i1 := q[colPtr[col]]
					i2 := q[colPtr[col]+1]
					if t >= objs[i2].StartTime {
						st1 := &states[i1]
						if !st1.Judged {
							st1.Judged = true
							st1.Missed = true
							st1.Dropped = true
							st1.HasHitTime = true
							st1.HitTime = t
							st1.HasMissingTime = true
							st1.MissingStartTime = t
							hitEvents = append(hitEvents, HitEvent{
								TimeMs:    t,
								Column:    col,
								Judgement: "0",
								ErrorMs:   t - objs[i1].StartTime,
							})
							if isSplitLN && objs[i1].IsHold {
								hitEvents = append(hitEvents, HitEvent{
									TimeMs:    math.Max(t, objs[i1].EndTime),
									Column:    col,
									Judgement: "0",
									ErrorMs:   t - objs[i1].EndTime,
									IsHoldEnd: true,
								})
							}
						}
						colPtr[col]++
					} else {
						break
					}
				}
				if colPtr[col] < len(q) {
					idx := q[colPtr[col]]
					obj := objs[idx]
					dt := t - obj.StartTime
					if math.Abs(dt) <= hw.WMiss {
						st := &states[idx]
						sset := obj.SampleSet
						if sset == 0 {
							sset = defSset
						}
						aset := obj.AdditionSet
						if aset == 0 {
							aset = sset
						}
						cidx := obj.CustomIndex
						if cidx == 0 {
							cidx = defSidx
						}
						vol := obj.Volume
						if vol <= 0 {
							vol = defVol
						}
						audioEvents = append(audioEvents, KeyPressAudioEvent{
							TimeMs:      t,
							Column:      col,
							Hitsound:    obj.Hitsound,
							SampleSet:   sset,
							AdditionSet: aset,
							CustomIndex: cidx,
							Volume:      vol,
							SampleFile:  obj.SampleFile,
						})
						if obj.IsHold {
							st.Holding = true
							st.HeadError = dt
							st.HasHitTime = true
							st.HitTime = t
							st.HasPressTime = true
							st.PressTime = t
							if isSplitLN {
								hj := judgeError(math.Abs(dt), hw)
								if hj == "0" {
									st.HeadMissed = true
								}
								hitEvents = append(hitEvents, HitEvent{
									TimeMs:    t,
									Column:    col,
									Judgement: hj,
									ErrorMs:   dt,
								})
							}
							activeHold[col] = idx
							colPtr[col]++
						} else {
							j := judgeError(math.Abs(dt), hw)
							st.Judged = true
							st.HasHitTime = true
							st.HitTime = t
							if j == "0" {
								st.Missed = true
							}
							hitEvents = append(hitEvents, HitEvent{
								TimeMs:    t,
								Column:    col,
								Judgement: j,
								ErrorMs:   dt,
							})
							colPtr[col]++
						}
					} else {
						audioEvents = append(audioEvents, KeyPressAudioEvent{
							TimeMs:      t,
							Column:      col,
							SampleSet:   defSset,
							AdditionSet: defSset,
							CustomIndex: defSidx,
							Volume:      defVol * 0.6,
						})
					}
				} else {
					audioEvents = append(audioEvents, KeyPressAudioEvent{
						TimeMs:      t,
						Column:      col,
						SampleSet:   defSset,
						AdditionSet: defSset,
						CustomIndex: defSidx,
						Volume:      defVol * 0.6,
					})
				}
			}
		}
		prevMask = mask
	}

	endT := bm.LastObjectTime + 1000.0
	for col := 0; col < k; col++ {
		finishHeldLN(col, endT, false)
		advanceMisses(col, endT)
	}

	sort.SliceStable(hitEvents, func(i, j int) bool {
		return hitEvents[i].TimeMs < hitEvents[j].TimeMs
	})

	hitEventTimes := make([]float64, len(hitEvents))
	cumCombo := make([]int, len(hitEvents))
	cumMaxCombo := make([]int, len(hitEvents))
	cumScore := make([]int, len(hitEvents))
	cumAcc := make([]float64, len(hitEvents))
	cumCounts := make([][6]int, len(hitEvents))
	cumHP := make([]float64, len(hitEvents))
	cumEarly := make([]int, len(hitEvents))
	cumLate := make([]int, len(hitEvents))
	cumLastComboTime := make([]float64, len(hitEvents))
	cumLastBreakTime := make([]float64, len(hitEvents))
	lastComboT := -1e9
	lastBreakT := -1e9

	combo := 0
	maxCombo := 0
	hp := 1.0
	var c300g, c300, c200, c100, c50, c0 int
	earlyCnt, lateCnt := 0, 0
	totalNotes := 0
	for _, o := range objs {
		if isSplitLN && o.IsHold {
			totalNotes += 2
		} else {
			totalNotes++
		}
	}
	if totalNotes < 1 {
		totalNotes = 1
	}
	modMult := 1.0
	if (rep.Mods & replay.ModEasy) != 0 {
		modMult *= 0.5
	}
	if (rep.Mods & replay.ModNoFail) != 0 {
		modMult *= 0.5
	}
	if (rep.Mods & (replay.ModHalfTime | replay.ModDaycore)) != 0 {
		modMult *= 0.5
	}
	bonus := 100.0
	scoreF := 0.0
	log4Max := math.Log(400.0) / math.Log(4.0)
	maxComboScoreTotal := 0.0
	for idxN := 1; idxN <= totalNotes; idxN++ {
		lv := math.Log(float64(idxN)) / math.Log(4.0)
		if lv < 0.5 {
			lv = 0.5
		} else if lv > log4Max {
			lv = log4Max
		}
		maxComboScoreTotal += 300.0 * lv
	}
	if maxComboScoreTotal <= 0 {
		maxComboScoreTotal = 1.0
	}
	cumComboScoreV2 := 0.0
	finalScore := 0
	finalAcc := 100.0

	for i, ev := range hitEvents {
		hitEventTimes[i] = ev.TimeMs
		var hv, hbv, hb, hpun float64
		if ev.Judgement == "0" {
			if combo > 0 {
				lastBreakT = ev.TimeMs
			}
			combo = 0
			c0++
			hp -= 0.085
			hv, hbv, hb, hpun = 0.0, 0.0, 0.0, 100.0
		} else {
			combo++
			lastComboT = ev.TimeMs
			switch ev.Judgement {
			case "300g":
				c300g++
				hv, hbv, hb, hpun = 320.0, 32.0, 2.0, 0.0
				hp += 0.015
			case "300":
				c300++
				hv, hbv, hb, hpun = 300.0, 32.0, 1.0, 0.0
				hp += 0.010
			case "200":
				c200++
				hv, hbv, hb, hpun = 200.0, 16.0, 0.0, 8.0
				hp += 0.004
			case "100":
				c100++
				hv, hbv, hb, hpun = 100.0, 8.0, 0.0, 24.0
				hp -= 0.012
			case "50":
				c50++
				hv, hbv, hb, hpun = 50.0, 4.0, 0.0, 44.0
				hp -= 0.035
			}
		}
		if ev.Judgement == "100" || ev.Judgement == "50" {
			if ev.ErrorMs < 0 {
				earlyCnt++
			} else if ev.ErrorMs > 0 {
				lateCnt++
			}
		}
		done := c300g + c300 + c200 + c100 + c50 + c0
		if done < 1 {
			done = 1
		}
		var liveScore int
		var acc float64
		if isSplitLN {
			// osu!stable ScoreV2 uses 200k combo + 800k acc; Lazer uses 150k + 850k
			accNum := 305.0*float64(c300g) + 300.0*float64(c300) + 200.0*float64(c200) + 100.0*float64(c100) + 50.0*float64(c50)
			accNorm := accNum / (305.0 * float64(done))
			acc = accNorm * 100.0
			baseCombo := 0.0
			if ev.Judgement != "0" {
				baseCombo = math.Min(300.0, hv)
				lv := math.Log(math.Max(1.0, float64(combo))) / math.Log(4.0)
				if lv < 0.5 {
					lv = 0.5
				} else if lv > log4Max {
					lv = log4Max
				}
				cumComboScoreV2 += baseCombo * lv
			}
			comboProg := cumComboScoreV2 / maxComboScoreTotal
			accProg := float64(done) / float64(totalNotes)
			wCombo, wAcc := 200000.0, 800000.0
			if mode == "lazer" {
				wCombo, wAcc = 150000.0, 850000.0
			}
			rawScore := wCombo*comboProg + wAcc*math.Pow(accNorm, 2.0+2.0*accNorm)*accProg
			liveScore = int(math.Round(rawScore * modMult))
		} else {
			if combo > 0 && combo%384 == 0 {
				bonus = 100.0
			}
			bonus = math.Max(0.0, math.Min(100.0, bonus+hb-hpun))
			scoreF += (500000.0*modMult/float64(totalNotes))*(hv/320.0) +
				(500000.0*modMult/float64(totalNotes))*(hbv*math.Sqrt(bonus)/320.0)
			liveScore = int(math.Round(scoreF))
			acc = (300.0*float64(c300g+c300) + 200.0*float64(c200) + 100.0*float64(c100) + 50.0*float64(c50)) /
				(300.0 * float64(done)) * 100.0
		}
		finalScore = liveScore
		finalAcc = acc

		if combo > maxCombo {
			maxCombo = combo
		}
		cumCombo[i] = combo
		cumMaxCombo[i] = maxCombo
		cumScore[i] = liveScore
		cumAcc[i] = acc
		cumCounts[i] = [6]int{c300g, c300, c200, c100, c50, c0}
		cumHP[i] = hp
		cumEarly[i] = earlyCnt
		cumLate[i] = lateCnt
		cumLastComboTime[i] = lastComboT
		cumLastBreakTime[i] = lastBreakT
	}

	sort.SliceStable(audioEvents, func(i, j int) bool {
		return audioEvents[i].TimeMs < audioEvents[j].TimeMs
	})
	audioEventTimes := make([]float64, len(audioEvents))
	for i, ae := range audioEvents {
		audioEventTimes[i] = ae.TimeMs
	}

	return &SimTimeline{
		FrameTimes:      frameTimes,
		FrameMasks:      frameMasks,
		ObjectStates:    states,
		HitEvents:       hitEvents,
		HitEventTimes:   hitEventTimes,
		AudioEvents:     audioEvents,
		AudioEventTimes: audioEventTimes,
		CumCombo:        cumCombo,
		CumMaxCombo:     cumMaxCombo,
		CumScore:        cumScore,
		CumAcc:          cumAcc,
		CumCounts:       cumCounts,
		CumHP:           cumHP,
		CumEarly:         cumEarly,
		CumLate:          cumLate,
		CumLastComboTime: cumLastComboTime,
		CumLastBreakTime: cumLastBreakTime,
		ColReleaseTimes:  colReleaseTimes,
		HitWindows:       hw,
		ScoreMode:        mode,
		FinalScore:       finalScore,
		FinalAcc:         finalAcc,
	}
}
